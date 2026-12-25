# 02 系统架构与技术方案

## 1. 总体架构

```
Host (Windows 10/11 x64)
 ├─ UI（托盘/主窗口，Win32 + Direct2D，ADR-006）：设备列表、每 Display 配置（分辨率/帧率/码率；显卡/编码器/加密收进「更多设置」）；不含统计界面
 ├─ Host Service：开机自启、无人值守、驱动管理、会话生命周期、看门狗
 ├─ VirtualDisplayBackend（抽象层）
 │    └─ 第三方 IddCx 虚拟显示驱动：连接时创建、断开时移除虚拟屏，设置分辨率（ADR-001）
 ├─ Capture：DXGI Desktop Duplication（ADR-002）
 ├─ Encoder：硬件 MFT / NVENC / QSV / AMF（用户选 GPU）；软件回退 OpenH264
 ├─ Session × N（N ≤ 2）：每路独立配置、编码、发送、统计、加密
 └─ 网络层：mDNS 发现；TCP+TLS 控制通道（配对、配置、统计反馈）；UDP 媒体通道
        │
        │  LAN / Wi-Fi（同子网，20 Mbps+）
        ▼
Display (Windows 7~11 x64 / Android 11+)
 ├─ 发现与配对界面（显示 6 位码）、被配对与令牌保存、独占策略
 ├─ 控制/统计通道
 ├─ 媒体接收：抖动缓冲、丢包隐藏、关键帧请求
 ├─ 解码（用户可选 自动/硬件/软件，见 §3.1）：Win10/11 D3D11+DXVA/MF；Win7 DXVA2/MF 或软解；Android MediaCodec
 ├─ 呈现：Win10/11 D3D11 Flip Model 全屏；Win7 D3D9Ex+EVR；Android SurfaceView 全屏
 ├─ 调试 OSD：本地叠加 延迟/抖动/带宽/帧率/丢包（不进入编码帧），仅由 Display 本地开关控制
 └─ 开机自启、防息屏、断线重连、无人值守 / Kiosk
```

核心思路：Host 通过 IddCx 虚拟显示驱动向 Windows 注册一块"真实"的虚拟显示器，分辨率、位置、窗口跨屏拖动全部由 Windows 原生完成，应用层不需要搬运窗口。

## 2. 仓库结构（Monorepo）

```
/virtual-display
  /docs                协议规范、ADR、接口契约、测试计划
  /common              C++20：协议编解码、加密(OpenSSL)、mDNS、统计、日志（平台无关，不含 Windows 头文件）
  /ui-win32            C++20：Host 与 Windows Display 共用的 Win32 + Direct2D 自绘 UI 库（Win7 SP1 兼容，见 ADR-006）
  /net-win32           C++20：Host 与 Windows Display 共用的 Winsock 封装、单调时钟、控制通道（Win7 SP1 兼容）
  /host-windows        C++20 + CMake：Service、UI、Capture、Encoder、Session
  /display-windows     C++20 + CMake：接收、解码、OSD、呈现
  /display-android     Kotlin + Gradle：MediaCodec、SurfaceView、NsdManager、前台服务、Kiosk
  /third_party         依赖与许可证清单（vcpkg manifest 为主）
  /tools               驱动安装脚本、延迟测量工具、抓包分析、回环模拟器
  /tests               单元测试、协议互操作测试
  .github/workflows    Windows 构建+单测、Android 构建、license 扫描
```

统一约定：CMake Presets + vcpkg manifest；`clang-format` / `clang-tidy`；接口先以头文件形式提交评审再实现；每个 PR 必须带测试。

## 3. 模块接口契约

### Host 端

```cpp
// 虚拟显示后端：后期可替换为自研驱动
struct IVirtualDisplayBackend;   // 见 §3.3

// 抓帧
struct IFrameSource {
  virtual void start(IFrameCallback) = 0;   // 回调：D3D11 Texture + QPC 时间戳 + frameId
  virtual void requestKeyframeHint() = 0;
};

// 编码
struct IEncoder {
  virtual void configure(const EncodeConfig&) = 0; // codec=H264, encoderKind, gpuLuid, w,h,fps,bitrate,cbr
  virtual void encode(FrameView, IEncodedCallback) = 0; // 输出 Annex-B NAL + 时间戳
  virtual void setBitrate(uint32_t kbps) = 0;
  virtual void requestIDR() = 0;
};

// 会话状态机：Idle → Connecting → Authenticating → Streaming → Reconnecting
struct ISession {
  virtual void connect(const DeviceEndpoint&) = 0;
  virtual void startStream(const StreamConfig&) = 0;
  virtual void stopStream() = 0;   // 断线时虚拟屏是否保留可配置
};
```

### Display 端

```kotlin
interface IDecoder { fun configure(codec, decoderKind, w, h, adapterLuid?); fun submit(nal, pts); fun release() }
interface IPresenter { fun present(texture, pts); fun showOsd(Stats); fun enterKioskFullscreen() }
interface IReceiver { fun start(port); fun onPacket(pkt); val stats: LinkStats }
interface ITrustStore { fun isPaired(hostId): Boolean; fun ownerHost(): HostId?; fun bind(hostId) }
```

### 3.1 编码器与解码器选择

选择逻辑为平台无关的纯函数，放在 `common`（`ed/codec/codec_options.h`），两端 UI 与后续真实编解码模块共用。视频格式固定为 H.264，编码器/解码器的选择不影响协议。

**编码器（Host，每路独立）**

| 枚举 / 配置标识 | 界面文案 | 何时列出 |
|---|---|---|
| `Auto` / `auto` | 自动（推荐） | 始终，默认 |
| `Nvenc` / `nvenc` | NVIDIA 硬件编码 | 所选显卡为 NVIDIA |
| `Qsv` / `qsv` | Intel 硬件编码 | 所选显卡为 Intel |
| `Amf` / `amf` | AMD 硬件编码 | 所选显卡为 AMD |
| `SystemHardware` / `mft` | 系统硬件编码 | 所选显卡为上述任一厂商（硬件 MFT） |
| `Software` / `software` | 软件编码 | 始终（OpenH264） |

- 显卡为「自动选择」时，按本机全部显卡的并集列出；此时指定某厂商编码器，即使用该厂商的显卡。
- 自动顺序：厂商编码器（多显卡时按显卡枚举顺序）→ 系统硬件编码 → 软件编码。
- 切换显卡后，原选择若不再可用，则重置为「自动」。

**解码器（Display）**

| 枚举 / 配置标识 | 界面文案 | 何时列出 |
|---|---|---|
| `Auto` / `auto` | 自动（推荐） | 始终，默认 |
| `Hardware` / `hardware` | 硬件解码 | 本机有硬件显卡 |
| `Software` / `software` | 软件解码 | 始终 |

- 自动顺序：硬件解码 → 软件解码。

**共同规则**

- 选择「软件」时不使用显卡，「使用显卡」置灰不可点，但保留原值，改回后恢复。
- 指定项在运行时初始化失败：回退到自动顺序并记录事件，不中断连接。
- 未知的配置标识按 `auto` 处理。
- 传给选择函数的显卡列表只含**实际探测到 H.264 硬件编码器**的显卡（枚举硬件 MFT）。例如 Quadro P520 没有 NVENC，选中它时只列出「自动」和「软件编码」。
- 显卡列表去重：虚拟显示驱动（IddCx）会让 DXGI 多报一条与所挂显卡硬件标识（vendor / device / subsystem / revision）完全相同的适配器，只保留先枚举到的一条。代价是两块完全相同的物理显卡也只显示一条。

### 3.2 M0 模块与线程（Windows）

M0 目标是闭环：抓屏 → 编码 → UDP → 解码 → 呈现，外加控制通道与真实 OSD。M0 **不含配对、认证、加密和 mDNS**（M2），通过手动输入地址连接；虚拟显示驱动接入前，抓取现有显示器。

**`common`**：`ed/proto/control_messages.h`，消息结构体与 `encodeMessage / decodeMessage`（`docs/03-protocol.md` §3.2）。

**`net-win32`（`ed::net`，Win7 兼容）**

```cpp
std::uint64_t nowUs();                      // QPC 单调微秒
struct Endpoint { std::uint32_t ip; std::uint16_t port; }; // 主机字节序；parse("a.b.c.d[:port]") / toString
class UdpSocket  { bool bind(port); bool connect(Endpoint); bool send(span); int recv(span, timeoutMs, Endpoint* from); void close(); port localPort(); };
class ControlListener { bool listen(port); std::unique_ptr<ControlChannel> accept(timeoutMs); void close(); };
class ControlChannel {                      // TCP + 分帧；内部一个接收线程
  static std::unique_ptr<ControlChannel> connect(Endpoint, timeoutMs, std::string* error);
  void start(std::function<void(const proto::ControlMessage&)> onMessage, std::function<void(std::string reason)> onClosed);
  bool send(const proto::ControlMessage&);  // 线程安全
  void close(); Endpoint peer();
};
```

**`host-windows/core`（`ed_host_core`，Win10）**

```cpp
struct GpuInfo { std::wstring name; codec::GpuVendor vendor; LUID luid; bool h264Encoder; };
std::vector<GpuInfo> enumerateGpus();       // 按 §3.1 去重，并探测硬件 H.264 MFT
struct OutputInfo { std::wstring deviceName; LUID adapter; RECT rect; bool primary; };
std::vector<OutputInfo> enumerateOutputs();

struct CapturedFrame { ComPtr<ID3D11Texture2D> texture; std::uint64_t captureUs; bool changed; };  // BGRA，含鼠标指针
struct IFrameSource { virtual bool start(const OutputInfo&, std::string* err)=0; virtual std::optional<CapturedFrame> acquire(int timeoutMs)=0; virtual ID3D11Device* device()=0; };

struct EncodeConfig { codec::EncoderKind encoder; std::optional<LUID> gpu; int width, height, fps; int kbps; };
struct EncodedFrame { std::vector<std::uint8_t> annexB; bool keyframe; std::uint64_t captureUs; std::uint64_t encodedUs; };
struct IEncoder { virtual bool configure(ID3D11Device* source, const EncodeConfig&, std::string* err)=0;
                  virtual bool encode(const CapturedFrame&, const std::function<void(EncodedFrame&&)>&)=0;
                  virtual void requestIdr()=0; virtual bool setBitrate(int kbps)=0; virtual codec::EncoderKind active() const=0; };
```

**`display-windows/core`（`ed_display_core`，Win7 可加载）**

```cpp
struct DecodeConfig { codec::DecoderKind decoder; std::optional<LUID> gpu; int width, height; };
struct IDecoder  { virtual bool configure(const DecodeConfig&, std::string* err)=0; virtual bool decode(span annexB, bool keyframe, int64 tag, const DecodedSink&)=0; virtual codec::DecoderKind active() const=0; };
struct IPresenter { virtual bool attach(HWND)=0; virtual PresentResult present(const DecodedFrame&)=0; // 等比缩放留黑边
                    virtual void setOverlay(const OverlayBitmap*)=0;                                   // 预乘 BGRA，由呈现线程混合
                    virtual void setVsync(bool on)=0; };                                               // 任意线程；下一次呈现生效；默认开
```

- Host 每路两个线程：媒体线程（抓取 → 编码 → 分片发送，按目标帧率节拍；画面静止时重复上一帧，保证丢包后可恢复）与控制线程。抓取和编码在不同显卡时经系统内存拷贝，并记录一条警告。
- Display：UDP 接收线程 → 解码与呈现线程（只保留最新帧，不排队）；UI 线程每 500 ms 把 OSD 画成位图交给 `setOverlay`，开关切换时立即更新。
- 呈现与垂直同步（R13）：翻转模型交换链（3 个缓冲）开启时用 `Present(0, 0)`，由合成器按刷新同步；关闭时在系统支持时带 `DXGI_PRESENT_ALLOW_TEARING` 立即呈现。旧的 bitblt 交换链（Win7 等）开启时 SyncInterval 为 1、关闭时为 0。切换不重建交换链、不断流。
- 解码只从关键帧开始；`Reassembler::keyframeNeeded()` 为真时经控制通道请求关键帧，最多每 200 ms 一次。
- M0 编解码走 Media Foundation，见 ADR-007。
- 编码输入：D3D11 视频处理器直接读采集纹理转为 NV12（缩放、留黑边）；纹理绑定标志不合适或建输入视图失败时先复制一份。见 ADR-007。
- **发送节拍**：有新画面且距上次编码已满一个帧间隔（容差 2 ms）时立即编码；未满则等到满再取最新画面；一个帧间隔内没有新画面则重复上一帧。

**M0 阶段的界面规则**：界面不得暗示尚未实现的能力已经可用。

| 位置 | M0 真实运行时的表现 |
|---|---|
| 电脑端 · 连接 | 只有「手动输入地址」可用；「附近的屏幕」显示「自动查找还在开发中，请先手动输入地址」 |
| 电脑端 · 屏幕 | 列出连接过的屏幕（存盘）；没有时显示空状态和「添加屏幕」。已连接的卡片提示「目前显示的是主屏画面」。同时只能连 1 台 |
| 电脑端 · 视频加密、断开后保留屏幕 | 开关置灰并关闭，说明为「即将支持」 |
| 显示端 · 右侧大卡片 | 不显示配对码，改为大字显示本机地址和操作说明，并注明「配对功能还在开发中，目前同一网络里的电脑都可以连接这台屏幕」 |
| 显示端 · 开机自动启动、自动连接 | 开关置灰并关闭，说明为「即将支持」 |

`--screenshot` 与 `--demo` 仍使用模拟数据，外观与效果图一致。

**设置与日志**：目录 `%LOCALAPPDATA%\ExtendedDisplay`（环境变量 `ED_DATA_DIR` 可改）。设置为 `host.json`、`display.json`，先写临时文件再替换；损坏时改名备份并用默认值。日志为 `logs\host-*.jsonl`、`logs\display-*.jsonl`，每 500 ms 一行，各保留最近 10 个文件，不记录画面内容。

### 3.3 M1/M2 模块与规则（Windows）

本节生效后取代 §3.2 中「M0 阶段的界面规则」一表；§3.2 其余内容继续有效。

**虚拟屏（`host-windows/core`，`ed/host/virtual_display.h`，依据 ADR-001）**

```cpp
struct VirtualScreen { int slot; std::wstring deviceName; RECT rect; int width, height, refreshHz; };   // deviceName 交给 DXGI
struct IVirtualDisplayBackend {
  virtual int slots() = 0;                                       // 0 = 驱动未安装或不可用
  virtual std::optional<VirtualScreen> add(int slot, int width, int height, int refreshHz, std::string* err) = 0;
  virtual bool setMode(int slot, int width, int height, int refreshHz, std::string* err) = 0;
  virtual void remove(int slot) = 0;
  virtual void removeAll() = 0;
  virtual std::optional<VirtualScreen> find(int slot) = 0;       // 不在桌面时为空
};
```

- 帧率可选 30 / 60 / 75，默认 60。虚拟屏刷新率随之确定：选 75 时为 75 Hz，否则为 60 Hz（30 帧时桌面仍更顺滑、取帧等待更短）；连接中改帧率时用 `setMode` 切换。
- 75 Hz 模式由 0.2.2 起的组件配置提供，装好后写注册表 `Modes` = 1。`Design` = 2 但没有 `Modes` 的旧组件**照常可用**（`slots()` 仍为 2），只是最高 60 Hz；系统不接受 75 Hz 时退回 60 Hz 并记日志，不得因此失去虚拟屏。
- 存盘的旧设置：`host.json` 用 `defaults` 字段记录默认值版本。没有该字段时，仍是旧默认值（30 帧且 8000 kbps）的屏幕改为新默认值（60 帧、10000 kbps），只做一次；不在 30 / 60 / 75 之内的帧率取最接近的一档。
- 首次加入时放在主屏右侧并顶边对齐，已被占用则继续向右；之后沿用用户调整过的位置：由后端记录并交给 Host 存盘（虚拟屏在桌面中时从不写入 Windows 的显示配置数据库，否则没有 Host 时虚拟屏也会自己回来，因此不能靠 Windows 记忆）。原位置放不下时回到默认放法。
- 任何操作只改虚拟屏自己的路径，**不得改变实体屏的位置、分辨率、主屏或缩放**；`add` / `remove` 前后比较实体屏路径，不一致则恢复。
- 每个已保存的屏幕固定占用一个屏位（存盘），保证重连后窗口布局不乱。
- **动态增删**：没有连接时 Windows 里不存在任何虚拟屏。`add` 经系统服务 `ExtendedDisplayScreens` 创建设备，`remove` 移除它；Host 退出或崩溃时管道断开，服务立即移除（ADR-001）。`slots()` 为 2 表示服务和驱动已安装。
- 用户在 Windows 中改了虚拟屏分辨率：抓屏源重建后按配置的推流分辨率缩放，不断流。
- 虚拟屏被系统移出桌面（睡眠、插拔显示器、Win+P 等）时自动加回，用原位置；加回被拒绝（如锁屏）则每 2 s 重试。60 s 内第 4 次被移出就不再加回，改抓主屏并在该屏幕行内说明「扩展屏被系统关闭了，现在显示的是主屏画面」，用户重新连接时再试。用户用 Win+P 改成「复制」时不干预，继续抓取。
- 没有驱动时照常可以连接，显示主屏画面，该屏幕行内说明原因。

**会话**

- 每个屏幕一个 `HostSession`，最多 2 个同时连接；第 3 个「连接」按钮提示「最多同时连接 2 台屏幕」。
- 状态：未连接 / 正在连接 / 已连接 / **正在重新连接**。非用户主动的中断（`ConnectionLost`、`ConnectFailed`、`PeerClosed` 且原因为退出）自动重连：1、2、5、10 s，之后每 10 s，直到成功或用户点「断开连接」。`not_paired`、`not_owner`、`VersionMismatch` 不重试。
- 重连期间虚拟屏保留 30 s（窗口不会跳回主屏）；超过 30 s 或用户点「断开连接」时移除。「断开后保留屏幕」选项已取消（2026-12-22），旧存盘里的 `keep_screen` 忽略。
- 重连时先用上次地址，同时打开发现，按设备 id 更新地址。
- Host 启动后自动连接「上次退出时处于连接状态」且显示端允许自动连接（`auto`）的屏幕。
- 推流期间两端都阻止系统休眠；显示端同时保持屏幕常亮。

**显示端**

- 监听、握手、配对门控、独占、取代旧连接按 `docs/03-protocol.md` §2。解绑立即断开并换码。
- 开机自动启动：两端都写 `HKCU\…\Run`，参数 `--autostart`（最小化启动，连接到来时恢复并全屏）。登录前运行需要系统服务，不在本阶段。

**系统栏图标（两端，`ui-win32` 的 `ed::ui::TrayIcon`）**

- 有窗口的运行才有图标（含 `--demo`、`--autostart`）；命令行运行（电脑端 `--connect`、显示端 `--duration`）和 `--screenshot` 没有，关闭行为照旧。`--autostart` 仍为最小化启动。
- 用户关闭（右上角「关闭」、Alt+F4、任务栏「关闭窗口」）只隐藏窗口（任务栏里也消失），进程、连接和推流继续。本次运行第一次隐藏时气泡提示「无线扩展屏还在运行」「已隐藏到系统栏，双击图标可以重新打开；要退出请右键点图标」。图标添加不上时先重试，仍失败则改为最小化，绝不隐藏得找不回来。直接收到的 `WM_CLOSE`（taskkill、脚本）照旧真正退出。
- 资源管理器重启（`TaskbarCreated`）后重新添加图标。
- 单击或双击图标、菜单「打开主界面」、再次启动程序都能唤出窗口（还原最小化并置前）。
- 右键菜单为系统原生菜单：「打开主界面」（默认项）/「退出」（走完整退出流程：电脑端发 Bye、移除虚拟屏）。电脑端两者之间有「显示屏」子菜单。
- 电脑端「显示屏」列出已配对且在线的显示端：未连接的点一下即连接；「名称（已连接）」打勾、置灰；「名称（正在连接…）」「名称（正在重新连接…）」置灰（重新连接中的只在发现得到时列出）；没有时显示「没有在线的显示屏」。未配对、属于其他电脑、协议版本不同的不列出；从列表中删除过但仍信任的照常列出。
- 从菜单连接：当场失败或要重新输入配对码时打开主窗口（配对码对话框或行内提示所在的页）；之后才失败时气泡「没有连上“名称”」+ 原因，点气泡打开主窗口；之后才需要配对码时打开主窗口；成功不打扰。
- 后台发现：有图标的电脑端在「至少一台受信任的显示端没有处于已连接」时保持发现；全部已连接时停止，推流期间不产生多播。隐藏窗口时不再因停在「添加屏幕」页而发现。
- 显示端：画面中关闭时先离开画面再隐藏，连接保持；隐藏期间会话结束、设置变化不会让窗口弹出。从系统栏打开时若正在接收画面直接回到画面，否则为主界面。新的会话开始时窗口自动显示、置前并全屏。

**在线屏幕提示（两端电脑端主界面，2026-12-24）**

- 「在线、可以连接」指同时满足：已保存、未连接、不需要重新配对、发现得到（与系统栏「显示屏」同一判断，即 `ScreenManager::online()`），且正在使用的连接还没到上限（2 台）。视图模型给出 `ScreenInfo::ready`，界面不自行判断。只是提示：不自动连接，发现也不作为信任依据。
- 可以连接的行：青绿底色和描边、图标点亮、空心圆点，状态「在线，可以直接连接」（这一行还有上次的出错说明时只写「在线」），「连接」为实心主按钮。其他未连接的行「连接」为描边按钮，仍可点击（发现可能被防火墙挡住，按上次地址仍能连）；「配对」仍为实心主按钮。
- 排列：①可以连接 ②正在连接、正在重新连接、已连接（同一组）③其余；组内保持保存的顺序。只影响主界面显示，不改存盘和屏位。
- 鼠标停在屏幕列表（各行所占区域）上时不换位置，只原地改变样式，移开后再排；新增的行接在末尾，移除的行照常消失。窗口隐藏或刚打开时直接按新顺序。换位置时各行 0.2 s 滑到新位置（先快后慢）。
- 变为可以连接时圆点向外扩散 3 次（每次 1.6 s）后静止。Windows 关闭动画、macOS 打开「减弱动态效果」时没有滑动和扩散；窗口不可见时不播放，有对话框盖住时暂停、关闭后继续，截图为静止画面。动画停下后不保留定时器。
- 排列规则与动画的时间函数放在两端共用、不依赖平台的 `host-windows/src/screen_order.h`，单元测试在两个平台都运行。

**界面规则**

| 位置 | 表现 |
|---|---|
| 两端 · 主窗口 | 固定 896×560（逻辑像素，按 DPI 缩放；工作区放不下时缩小）：不能拖边框改大小、不能最大化（双击标题栏、贴靠、Win+方向键、系统菜单、「以最大化方式运行」都无效），可最小化和移动；标题栏只有最小化和关闭两个按钮。显示端画面的全屏照常，退出后回到固定尺寸；电脑端没有 F11 全屏 |
| 电脑端 · 添加屏幕 · 附近的屏幕 | 名称 + 状态 + 按钮：`pairing` →「可配对」/「配对」；自己已配对 →「已配对」/「连接」（已连接则显示「已连接」，无按钮）；其他 →「已被其他电脑使用」，无按钮；协议版本不同 →「版本不同，请更新软件」，无按钮。没有结果时「没有找到屏幕，请确认两台设备在同一个网络」 |
| 电脑端 · 配对码对话框 | 效果图 v7/06。标题「输入“客厅电视”上显示的 6 位数字」，六个数字格（3+3），支持粘贴、退格，满 6 位自动提交；忙碌时显示「正在配对…」；错误：「配对码不对，请再试一次」「尝试次数太多，请 1 分钟后再试」「连不上这台屏幕」等。手动输入地址遇到未配对的显示端时也弹出它；弹出时关闭已打开的设置类对话框 |
| 电脑端 · 主界面 | 效果图 v7/01～03（「星轨」）。左侧插图，下方「调整屏幕位置」；右栏顶部为本机名称、状态（「N 台屏幕已连接」/「没有连接屏幕」）和「设置」，其下「我的屏幕」、组件提示卡、每台屏幕一行（图标、名称、状态、设置按钮、断开连接 / 取消 / 配对 / 连接，出错或说明在行内下方）和「添加屏幕」。在线、可以连接的屏幕标亮并排在最上面，见上面「在线屏幕提示」和效果图 v8-online/01～04；没有已连接的屏幕而有 N 台可以连接时，顶部状态为「N 台屏幕在线，可以连接」（空心圆点）；macOS 主界面没有顶部状态，不适用。整块垂直居中，放不下时先收紧间距再滚动。没有屏幕时显示「还没有连接过屏幕」 |
| 电脑端 · 组件提示卡 | 未安装驱动时一张提示卡：「还差一步：安装扩展屏组件」「安装后，连接的屏幕才会成为独立的扩展屏；现在显示的是主屏画面」+「安装」按钮（触发管理员确认）；安装中、失败、需要重启各有文案。服务缺失或被停用、驱动包缺失时改为「扩展屏组件没有正常运行」+「修复」（重新安装）；旧设计的组件显示「扩展屏组件需要更新」「更新后，连接的屏幕才会成为独立的扩展屏；现在显示的是主屏画面」+「更新」；只缺 75 Hz 模式的组件显示同一标题，正文为「更新后可以使用 75 帧/秒；现在最高 60 帧/秒」+「更新」，扩展屏照常工作 |
| 电脑端 · 调整屏幕位置 | 效果图 v7/07。按 Windows 里的真实位置绘制（实体屏 + 虚拟屏），`WM_DISPLAYCHANGE` 时刷新；还拿不到真实位置时（及 `--demo`）说明为「示意图按当前连接情况绘制，实际位置以 Windows 显示设置为准」。「返回」或 Esc 回主界面 |
| 电脑端 · 单个屏幕的设置 | 效果图 v7/04。对话框：「画面」（分辨率、流畅度、占用网速）和「更多设置」（使用显卡、编码器、视频加密）。无改动时只有「完成」，有改动时为「取消」+「应用更改」；✕、Esc 不保存关闭；可删除的屏幕左下角有「删除这台屏幕」（立即删除）。屏幕被移除时对话框自动关闭 |
| 电脑端 · 添加屏幕 | 效果图 v7/05。雷达插图，右栏为附近的屏幕和手动输入地址，项目多时滚动；「返回」或 Esc 回主界面 |
| 电脑端 · 设置 | 效果图 v9-low-latency/01～03（没有 Intel 显卡时同 v7/08）。「启动」组的「开机自动启动」开关（默认关闭，显示系统实际接受的状态）；「画面」组的「低延迟模式」（只在有 Intel 显卡时出现，默认关闭，见 §3.5）；「关于」信息。修改后立即生效 |
| 显示端 · 主界面 | 效果图 v6/01～03（「星轨」）。左侧插图，右栏三段：顶部设备名、一行状态（已连接 / 等待连接 / 未联网 / 无法连接）和「设置」；中间内容左对齐、垂直居中；底部已配对的电脑（仅已配对时显示，未配对时中间部分占到底）。名称过长用省略号；内容放不下时缩小间距，再缩小字号。工作区放不下 896×560 时右栏保持宽度并左移，插图随之缩小 |
| 显示端 · 未配对 | 中间显示配对码（3+3 分组）、「NN 秒后更换 · 已试 N / 5 次」、「换一组数字」和本机地址；锁定时数字显示为 –，隐藏倒计时和按钮，显示「尝试次数太多，请稍候 NN 秒」 |
| 显示端 · 已配对 | 中间显示「等待“书房电脑”连接」和本机地址；收到画面前为「“书房电脑”已连接」「正在等待电脑传送画面…」；传送画面时为「电脑已连接」和「返回画面」。底部显示真实名称、「上次连接 …」/「已连接 · 地址」/「还没有连接过」和「取消配对」（先确认） |
| 显示端 · 网络异常与提示 | 没有网络：状态「未联网」，标题「没有连接到网络」；无法接收连接：状态「无法连接」，标题「暂时无法接收连接」；两种情况都不显示配对码和地址。多个地址时其余列在「连不上时再试：」后；上一次连接结束的原因用警告色显示在中间（已连接时不显示） |
| 显示端 · 设置 | 效果图 v6/04（取消配对确认框见 v6/05）。「设置」打开窗口内模态对话框，分「画面」（全屏显示、垂直同步、显示调试信息、使用显卡、解码器）和「启动与连接」（开机自动启动、自动连接、设备名称），修改后立即生效，底部为版本号和「完成」。「垂直同步」默认打开，「开机自动启动」默认关闭，「自动连接」默认打开。设备名称就地编辑：Enter 或失去焦点保存、Esc 取消、空名不保存、最多 24 字。只能用「完成」、✕、Esc 关闭（编辑名称时 Esc 只取消编辑，下拉列表打开时只关列表）；对话框打开时标题栏的最小化和关闭照常可用；新的会话开始时自动关闭 |

### 3.4 macOS 电脑端

依据 ADR-008。§3.1、§3.3 的规则同样适用，下面只列差异。

**目录与共用方式**

| 目录 | 内容 |
|---|---|
| `net-macos/` | `ed_net` 的 macOS 实现；头文件用 `net-win32/include`，`endpoint`、`base64`、`identity`、`trust_store`、`control_channel`、`udp_socket`、`mdns` 编译 `net-win32/src` 的同一份 |
| `host-macos/core/` | 虚拟屏、抓屏、编码、显示器与显卡枚举；同时编译 `host-windows/core/src` 的 `session.cpp`、`screen_manager.cpp` |
| `host-macos/app/` | AppKit 界面、菜单栏图标、命令行；同时编译 `host-windows/src/live_host_view_model.cpp` |

- 共用源码不直接包含 `windows.h`，改为包含 `ed/host/platform_types.h`：Windows 上就是原来的类型，macOS 上定义同名的 `LUID`、`POINT`、`RECT`、`LONG`。画面类型为 `FrameTexture`、`FrameDevice`：Windows 上是 `ComPtr<ID3D11Texture2D>` 和 `ID3D11Device`，macOS 上是持有 `CVPixelBufferRef` 的智能指针和不透明类型。
- 改动共用源码时，Windows 分支的语句保持原样；每次改动都要能通过 Windows 目标的语法检查，并由 Windows CI 确认。

**平台规则**

- `deviceName` 为十进制的 `CGDirectDisplayID`；坐标为全局显示坐标（点），虚拟屏不用 HiDPI，1 点 = 1 像素。
- 每个屏位的虚拟屏使用固定的厂商、产品和序列号，便于 macOS 记住布局。
- `add` / `remove` / `setMode` 之后 5 s 内监听显示器重配置，实体屏的模式、位置或主屏与操作前不同则还原；还原只持续到本次登录（`kCGConfigureForSession`），不写入永久设置。用户在这之后自己改的设置不干预。
- 退出程序时（`removeAll` 与析构）一次释放全部虚拟屏，不等待它们消失，也不再还原实体屏：此时主线程在等本线程结束，本进程看不到显示器变化；移除虚拟屏后 macOS 自行恢复实体屏原来的组合。退出时尚未完成的加屏或改模式放弃等待。运行中断开单块屏仍按上一条看护。
- 时钟统一用 `CLOCK_UPTIME_RAW`（与 ScreenCaptureKit 时间戳同一时基）。
- 编码器列表只有「自动」「系统硬件编码」（`mft`）「软件编码」；显卡只列系统默认的一块，名称取自 Metal。
- 没有「扩展屏组件」需要安装：该位置的提示卡改用于屏幕录制权限。「还差一步：允许录制屏幕」「允许后，才能把画面送到屏幕上」+「打开系统设置」；已在系统设置中允许但程序尚未重启时提示重启。私有 API 不可用时为「这个系统版本不支持扩展屏」「连接的屏幕会显示主屏画面」，没有按钮。
- 数据目录 `~/Library/Application Support/ExtendedDisplay`（0700，文件 0600），`ED_DATA_DIR` 可改。
- 开机自动启动用 `SMAppService.mainApp`。
- 推流时用 `IOPMAssertion` 阻止系统休眠。

**界面**：采用「02 星轨」（2026-12-23 用户选定），以 `docs/mockups/v4/macos-host.md` 为准，不再沿用 v3；窗口固定 896×560；字体（苹方 / SF）、下拉菜单和右键菜单用 macOS 原生样式。「系统栏」改称「菜单栏」：点关闭按钮隐藏窗口，程序继续运行；从菜单栏图标的「打开主界面」或 Dock 图标唤出，「退出」或 ⌘Q 真正退出。文案中的「Windows」按系统改为「macOS」，「显示设置」改为「系统设置 › 显示器」。「设置」与 Windows 用同样的对话框（效果图 v9-low-latency/04～07，2026-12-25）：标题栏右侧为「设置」按钮，应用菜单有「设置…」（⌘,），取代原来的「关于」页；单个屏幕的「画面设置」仍是整页。

### 3.5 低延迟模式（电脑端，2026-12-25）

依据 ADR-009。全局选项，不属于某一块屏幕，不改协议。

```cpp
// ed/host/gpu.h
// 这台电脑是否提供「低延迟模式」。Windows：有 Intel 显卡（DXGI 枚举，不含软件适配器；不要求它能编码）。
// macOS：恒为 false，Intel Mac 实测没有收益（ADR-009）。不探测编码器，可在任意线程调用。
bool lowLatencyOffered();

// ed/host/encoder.h，IEncoder 新增；默认实现什么也不做
virtual void setLowLatencyMode(bool on);       // 任意线程；下一次 encode() 起生效；不重开编码器、不产生关键帧、不会失败
virtual bool lowLatencyActive() const;         // 任意线程；最近一帧编码前确实提交了小任务

// ed/host/session.h
struct StreamSettings { /* … */ bool lowLatency = false; };       // 只改它时不发 ConfigUpdate
struct SessionStats   { /* … */ bool lowLatencyActive = false; };

// ed/host/screen_manager.h，ScreenManager 新增；所有者线程
bool lowLatency() const;
void setLowLatency(bool on);                   // 存盘，并经 session->update() 交给所有进行中的会话

// host_view_model.h，IHostViewModel 新增；界面线程
virtual bool lowLatencyAvailable() const;      // 检测完成前为 false
virtual bool lowLatency() const;
virtual void setLowLatency(bool on);

// host-windows/core/src/gpu_assist.h（内部）
class GpuAssist {
  static std::unique_ptr<GpuAssist> create(const LUID& adapter, std::string* err);
  bool submit();                               // 从不等待；false：设备已失效，丢弃本对象
};
```

**执行条件**（每次 `encode()` 判断）：选项打开，且当前打开的编码器是硬件编码、所在适配器的厂商为 Intel。判断依据是编码器实际所在的适配器，不看用户的选择，也不看采集所用的显卡。

**小任务**（Windows）

- 在编码适配器上另建 D3D11 设备和立即上下文；不得使用采集、颜色转换或编码的设备。
- 计算着色器 `[numthreads(64,1,1)]`，对 `RWStructuredBuffer<float>` 的每个元素做 256 次 `mad(x, 1.0001, 0.5)`；每帧 `Dispatch(16, 1, 1)` 加 `Flush()`，在颜色转换之前提交，不等待完成，不用线程。
- 设备在第一次需要时创建，随编码器一起释放。选项关闭后下一次 `encode()` 释放。
- 创建失败时记一条警告，在编码器重开或选项重新打开之前不再尝试；提交后发现设备失效，同样处理。两种情况都照常编码。

**存盘**：`host.json` 顶层的 `"low_latency"`，布尔值，默认 `false`；缺少或类型不对按 `false`。随 `ScreenManager` 的整体读写保存，不进入开机启动参数。没有 Intel 显卡的电脑即使读到 `true` 也不会执行，值保留不改。

**会话**：`setLowLatency()` 走现有的会话更新，由媒体线程在两帧之间取用。以取用时的值为准：两次取用之间关了又打开，等于没有变化，不会触发小任务重试。只改这一项时不重开画面源和编码器、不发 `ConfigUpdate`、不重新开始推流。之后新建、重连、换输出重开的编码器都沿用当前值。

**日志**：每 500 ms 的统计行增加布尔字段 `low_latency`，为最近一帧是否提交了小任务。

**界面**（两端相同，效果图 `docs/mockups/v9-low-latency/`，规则见 `docs/mockups/README.md`「电脑端 v9」）

- 在「设置」对话框的「画面」组。`lowLatencyAvailable()` 为假时整组不出现，对话框高 344；为真时高 424。打开对话框时取一次，打开期间不增减。
- 感叹号气泡：下列任一成立时显示，都不成立时消失：鼠标在图标上停满 0.3 s；键盘焦点在图标上；点按图标后鼠标还没离开。鼠标点按不给键盘焦点；键盘焦点在图标上时，鼠标划过再离开不影响气泡。
- Esc、窗口失活或对话框内容滚动会关掉气泡，之后要重新移入、重新点按或重新得到焦点才再出现（窗口重新激活不算）。键盘焦点已在图标上时按空格或回车，重新显示气泡；读屏软件的「按下」同时把焦点移到图标上。气泡出现时第一次 Esc 只关气泡，再按才关对话框。
- 键盘：刚打开时没有控件带焦点框，第一次 Tab 到第一个控件。Tab / Shift+Tab 在对话框内循环，顺序为「开机自动启动」→ 感叹号 →「低延迟模式」开关 → ✕ →「完成」（没有「画面」组时跳过中间两个）；空格或回车操作。键盘焦点有可见的焦点框，用鼠标点按后清除。
- macOS 上控件能否得到键盘焦点跟随系统设置「键盘导航」，与程序里其他控件一致：没有打开时焦点留在对话框本身，Esc 照常可用，VoiceOver 不受影响。这个判断可以在测试里替换，两种情况都要测。
- 读屏：开关读出名称、说明和状态；感叹号读出气泡全文。Windows 用 UI Automation，macOS 用 NSAccessibility。
- UI Automation 提供程序声明 `ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading`，在已初始化为 STA 的界面线程创建，控件只在界面线程访问。`ui-win32` 也给 Win7 显示端使用：Win8 及以后才有的 UIA 函数（如 `UiaDisconnectProvider`、`UiaRaiseNotificationEvent`）一律动态加载。UIA 事件不得在控件回调或层切换的过程中同步发出，要回到消息循环后再发：发事件时系统会派发窗口消息，可能提前销毁正在执行回调的层。

## 4. 关键兼容性方案

| 场景 | 方案 |
|---|---|
| Win10/11 Host 虚拟屏 | 第三方 IddCx VDD：连接时动态加屏、设置模式，断开移除；驱动所挂 GPU 通过后端查询并作为默认编码 GPU |
| Win10/11 抓帧 | DXGI Desktop Duplication（ADR-002） |
| Win10/11 Display | D3D11 + DXVA/MF 硬解，Flip Model 全屏，低延迟队列 |
| Win7 Display | Media Foundation H.264（DXVA2 硬解优先、软解兜底），D3D9Ex + EVR 呈现；内置 mDNS 与 OpenSSL；启动项/计划任务实现自启 |
| Android 11+ Display | MediaCodec H.264 低延迟模式 + SurfaceView；NsdManager mDNS；前台服务 + 开机广播 + 保持常亮；电视/盒子引导到 Kiosk/设备管理员模式（普通 APK 无法保证静默自启，需在文档中说明） |
| 多 GPU | DXGI 枚举适配器展示给用户；若编码 GPU 与虚拟屏所在 GPU 不同，使用跨适配器共享纹理拷贝并给出警告 |
| 双 Display | 每路独立 `ISession`；2×10 Mbps + 协议开销约 21~24 Mbps，要求网络 30 Mbps 以上 |
| DRM 内容 | 受保护视频在虚拟屏上会黑屏，属 Windows 限制，产品说明中注明 |

## 5. 性能监控指标

- 端到端延迟（抓帧 → 呈现），分段：抓帧、编码、网络排队、解码、呈现。
- 帧率（发送 / 接收 / 渲染）、丢帧、关键帧请求次数。
- 带宽（瞬时 / 平均）、丢包率、抖动、RTT。
- 编码器 / 解码器耗时、GPU 名称与占用。
- 后台：两端各自以 JSONL 落盘（`%LOCALAPPDATA%\ExtendedDisplay\logs`）；OSD：Display 本地叠加，由 Display 的「显示调试信息」开关或 F1 控制，位于画面左上角、背景半透明。Host 不显示统计数据。

## 6. 目标指标

- 1080p60 H.264 10 Mbps，同子网有线/良好 Wi-Fi 下端到端中位延迟 < 80 ms（Win10/11），Win7 / Android < 100 ms。
- 硬件编解码时 CPU 占用 < 15%。
- 2 路 Display 并发稳定，2% 丢包下画面可用。

## 7. 开源合规

- 项目许可证：GPL-3.0-only，所有源文件带 SPDX 头注释。
- 第三方虚拟显示驱动、FFmpeg、OpenH264 等须为 GPL 兼容许可，登记在 `LICENSES/`；x264 为 GPL 可用，但需注意整体分发均为 GPL。
- 私有仓库在对外分发二进制或源码时履行 GPL 义务（提供对应源码）。
