# 02 系统架构与技术方案

## 1. 总体架构

```
Host (Windows 10/11 x64)
 ├─ UI（托盘/主窗口）：设备列表、每 Display 配置（分辨率/帧率/码率/编码器/GPU/加密）、调试开关
 ├─ Host Service：开机自启、无人值守、驱动管理、会话生命周期、看门狗
 ├─ VirtualDisplayBackend（抽象层）
 │    └─ 第三方 IddCx 虚拟显示驱动：动态添加/移除虚拟显示器、设置分辨率、查询适配器 LUID
 ├─ Capture：IddCx SwapChain 优先 / DXGI Desktop Duplication 备选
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
 ├─ 解码：Win10/11 D3D11+DXVA/MF；Win7 DXVA2/MF 或软解；Android MediaCodec
 ├─ 呈现：Win10/11 D3D11 Flip Model 全屏；Win7 D3D9Ex+EVR；Android SurfaceView 全屏
 ├─ 调试 OSD：本地叠加 延迟/抖动/带宽/帧率/丢包（不进入编码帧）
 └─ 开机自启、防息屏、断线重连、无人值守 / Kiosk
```

核心思路：Host 通过 IddCx 虚拟显示驱动向 Windows 注册一块"真实"的虚拟显示器，分辨率、位置、窗口跨屏拖动全部由 Windows 原生完成，应用层不需要搬运窗口。

## 2. 仓库结构（Monorepo）

```
/virtual-display
  /docs                协议规范、ADR、接口契约、测试计划
  /common              C++20：协议编解码、加密(OpenSSL)、mDNS、统计、日志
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
struct IVirtualDisplayBackend {
  virtual DisplayId addDisplay(const DisplayConfig&) = 0;   // 动态插入虚拟显示器
  virtual void removeDisplay(DisplayId) = 0;
  virtual void setMode(DisplayId, Width, Height, RefreshHz) = 0;
  virtual AdapterLuid adapterOf(DisplayId) = 0;             // 虚拟屏挂在哪块 GPU
};

// 抓帧
struct IFrameSource {
  virtual void start(IFrameCallback) = 0;   // 回调：D3D11 Texture + QPC 时间戳 + frameId
  virtual void requestKeyframeHint() = 0;
};

// 编码
struct IEncoder {
  virtual void configure(const EncodeConfig&) = 0; // codec=H264, gpuLuid, w,h,fps,bitrate,cbr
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
interface IDecoder { fun configure(codec, w, h, adapterLuid?); fun submit(nal, pts); fun release() }
interface IPresenter { fun present(texture, pts); fun showOsd(Stats); fun enterKioskFullscreen() }
interface IReceiver { fun start(port); fun onPacket(pkt); val stats: LinkStats }
interface ITrustStore { fun isPaired(hostId): Boolean; fun ownerHost(): HostId?; fun bind(hostId) }
```

## 4. 关键兼容性方案

| 场景 | 方案 |
|---|---|
| Win10/11 Host 虚拟屏 | 第三方 IddCx VDD：连接时动态加屏、设置模式，断开移除（可配置保留）；驱动所挂 GPU 通过后端查询并作为默认编码 GPU |
| Win10/11 抓帧 | 优先 IddCx SwapChain 直取帧；DXGI Desktop Duplication 作为备选/回退 |
| Win10/11 Display | D3D11 + DXVA/MF 硬解，Flip Model 全屏，低延迟队列 |
| Win7 Display | Media Foundation H.264（DXVA2 硬解优先、软解兜底），D3D9Ex + EVR 呈现；内置 mDNS 与 OpenSSL；启动项/计划任务实现自启 |
| Android 11+ Display | MediaCodec H.264 低延迟模式 + SurfaceView；NsdManager mDNS；前台服务 + 开机广播 + 保持常亮；电视/盒子引导到 Kiosk/设备管理员模式（普通 APK 无法保证静默自启，需在文档中说明） |
| 多 GPU | DXGI 枚举适配器展示给用户；若编码 GPU 与虚拟屏所在 GPU 不同，使用跨适配器共享纹理拷贝并给出警告 |
| 双 Display | 每路独立 `ISession`；2×8 Mbps + 协议开销约 17~19 Mbps，落在 20 Mbps 要求内 |
| DRM 内容 | 受保护视频在虚拟屏上会黑屏，属 Windows 限制，产品说明中注明 |

## 5. 性能监控指标

- 端到端延迟（抓帧 → 呈现），分段：抓帧、编码、网络排队、解码、呈现。
- 帧率（发送 / 接收 / 渲染）、丢帧、关键帧请求次数。
- 带宽（瞬时 / 平均）、丢包率、抖动、RTT。
- 编码器 / 解码器耗时、GPU 名称与占用。
- 后台：JSONL / CSV 落盘；OSD：Display 本地叠加，调试模式下开启。

## 6. 目标指标

- 1080p30 H.264 8 Mbps，同子网有线/良好 Wi-Fi 下端到端中位延迟 < 80 ms（Win10/11），Win7 / Android < 100 ms。
- 硬件编解码时 CPU 占用 < 15%。
- 2 路 Display 并发稳定，2% 丢包下画面可用。

## 7. 开源合规

- 项目许可证：GPL-3.0-only，所有源文件带 SPDX 头注释。
- 第三方虚拟显示驱动、FFmpeg、OpenH264 等须为 GPL 兼容许可，登记在 `LICENSES/`；x264 为 GPL 可用，但需注意整体分发均为 GPL。
- 私有仓库在对外分发二进制或源码时履行 GPL 义务（提供对应源码）。
