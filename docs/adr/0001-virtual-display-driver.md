# ADR-001 虚拟显示驱动选型

- 状态：**采纳 VDD（MttVDD 24.12.24）**，2026-12-22 由用户决定；下文「决策（提议）」一节的首选意见已被取代，保留供参考
- 相关：`docs/01-requirements.md` §3、`docs/02-architecture.md` §1/§3/§4、`docs/05-m0-tasks.md` 任务 3

记号：无记号 = 来源明说（附链接，源码结论为本次静态阅读）；**【推断】** = 本 ADR 推理；**未证实** = 未能确认。本次未下载可执行文件、未安装任何驱动，全部结论未经实机验证。

## 候选对比

| | SudoVDA | VDD / MttVDD | Parsec VDD | usbmmidd (Amyuni) |
|---|---|---|---|---|
| 源码许可 | README 称 [MIT / CC0 任选](https://github.com/SudoMaker/SudoVDA#license)，仓库无 LICENSE 文件 | [MIT](https://github.com/VirtualDrivers/Virtual-Display-Driver/blob/master/LICENSE) | 闭源；[parsec-vdd](https://github.com/nomi-san/parsec-vdd) 的 MIT 只覆盖其封装代码 | 闭源 |
| 二进制可否随附分发 | 【推断】可 | 【推断】可 | 未找到再分发授权，视为不可 | 条款未证实（[官方 zip](https://www.amyuni.com/downloads/usbmmidd_v2.zip) 内的许可未读取），视为不可 |
| 签名 | [自签名证书](https://github.com/ClassicOldSong/Apollo/tree/master/src_assets/windows/drivers/sudovda)（`CN=sudovda@su.mk`，2025–2030） | [SignPath Foundation 证书](https://github.com/VirtualDrivers/Virtual-Display-Driver#credits-and-license) | [已签名](https://github.com/nomi-san/parsec-vdd#-comparison-with-other-idds) | [已签名](https://github.com/VirtualDrivers/Virtual-Display-Driver#comparison-with-other-idds) |
| 动态加/删屏 | 每屏一次 [IOCTL](https://github.com/SudoMaker/SudoVDA/blob/master/Common/Include/sudovda-ioctl.h) | [命名管道改总数并重载整个适配器](https://github.com/VirtualDrivers/Virtual-Display-Driver/blob/26.12.3/Virtual%20Display%20Driver%20%28HDR%29/MttVDD/Driver.cpp)；总数最小为 1（[#538](https://github.com/VirtualDrivers/Virtual-Display-Driver/issues/538)） | [IOCTL](https://github.com/nomi-san/parsec-vdd/blob/master/core/parsec-vdd.h)，按序号删 | [命令行 enableidd 1/0](https://kaanlabs.com/create-persistent-virtual-displays-in-windows-with-usbmmidd/)，最多 4 |
| 分辨率/刷新率 | 加屏时直接给宽高刷新率；内置表含 1080p/1440p/4K @30 | XML 配置，支持小数刷新率 | [注册表最多 5 个自定义模式](https://github.com/nomi-san/parsec-vdd#2-custom-resolutions) | 注册表自定义宽高 |
| 显示器身份 | 调用方给 GUID（ContainerId、EDID 序号） | 每次 ContainerId 随机，仅靠序号区分 | 序号式 | 未证实 |
| 渲染显卡 | IOCTL（返回值见下）+ 注册表 | XML / 管道，重载生效 | [0.45 有 IOCTL](https://github.com/nomi-san/parsec-vdd/blob/master/core/parsec-vdd.h) | 未证实 |
| 控制进程死亡 | 看门狗默认 3 s 后移除全部屏 | 屏保留（源码未见看门狗） | [约 1 s 无 ping 即移除](https://github.com/nomi-san/parsec-vdd#design-notes) | 【推断】屏保留 |
| 硬件光标 | 有 | [有，可关](https://github.com/VirtualDrivers/Virtual-Display-Driver#comparison-with-other-idds) | 有 | 未证实 |
| 维护 | 公开仓库末次提交 2025-04；Apollo 末个正式版 [v0.4.6](https://github.com/ClassicOldSong/Apollo/releases)（2025-07） | 活跃，[26.12.3](https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/tag/26.12.3)（2026-12-03） | 驱动 0.45（[支持 Win10 21H2+](https://github.com/nomi-san/parsec-vdd#picking-a-driver)） | 旧（IddCx 1.2） |

其他：[ge9](https://github.com/ge9/IddSampleDriver) / [roshkins](https://github.com/roshkins/IddSampleDriver) IddSampleDriver（测试证书、改 `option.txt`，2023 后停滞）、[virtual-display-rs](https://github.com/MolotovCherry/virtual-display-rs)（末版 2023-10，自有证书）、[ZakoVDD](https://github.com/qiin2333/zako-vdd)（测试证书）、[alluno-vdd](https://github.com/alluno-io/alluno-vdd)、[vdisplay-idd](https://github.com/yahaa/vdisplay-idd)、[zerovdd](https://github.com/zerovdd/zerovdd)（均很新、用户少，签名未核实）。

## 最终决定（2026-12-22 修订）：VDD，每块屏一个临时软件设备

用户要求：没有连接时，Windows 显示设置里不应出现多余的屏幕。因此取代下一节「固定 2 个屏位」中的屏位常驻做法（驱动版本、渲染显卡、`SetDisplayConfig` 的结论仍有效）。

**做法**：驱动配置 `count` = 1，不再建根设备。每块屏用 `SwDeviceCreate`（枚举器 `ExtendedDisplay`，实例 `Screen1` / `Screen2`，硬件 ID `MttVDD`，父设备 `HTREE\ROOT\0`）创建一个软件设备；关闭句柄或持有它的进程结束，设备即消失。

**实测（19045，管理员）**：创建后 0.38～0.64 s 出现显示器，关闭后约 0.35 s 消失；持有进程被强杀后 0.28 s 消失；移除一块时另一块仍在；同名实例再次创建时显示器设备路径不变。Windows 会自动把新出现的屏加入桌面，后端随后按记住的位置和模式调整。

**实测（19045，0.2.1 正式实现，服务以 SYSTEM 运行）**：普通用户加一块屏（含布局稳定等待）0.6～0.8 s（同一天接两台实体屏时 1.5～1.7 s），移除不到 0.5 s；另一块屏正在抓取时，加屏最长断帧 0.24～0.55 s、移除 0.07～0.2 s；服务被强杀后再加屏 0.8～1.0 s 恢复（连续 8 次）；卸载无残留，重复安装不改动任何东西。用旧布局调用 `SetDisplayConfig` 时，只要其中有已消失适配器的路径就返回 87，所以每次重试前都要重新筛选要保留的路径（`display::layoutToKeep`）。

**75 Hz（0.2.2）**：配置里每个分辨率依次提供 60、75、30 Hz。注册表 `Modes` = 1 表示已装入这些模式；`Design` = 2 而没有它的组件（0.2.1）照常使用，最高 60 Hz。实测（19045）：连接中从电脑端点「更新」，扩展屏约 4 s 后自动加回并变为 75 Hz；1080p、1440p、4K 都接受 75 Hz。

**权限**：`SwDeviceCreate` 需要管理员，因此增加系统服务 `ExtendedDisplayScreens`：

| 项目 | 规定 |
|---|---|
| 程序 | `wifidisplay-screen-service.exe`，安装时复制到 `%ProgramFiles%\ExtendedDisplay\`（普通用户不可写；不得直接从解压目录运行，否则等于提权漏洞）。0.2.10 及以前叫 `ed-screen-service.exe`：已经装好的照常使用，下次安装或更新时换成新文件并删掉旧的 |
| 启动 | 按需启动；服务 ACL 允许交互用户启动和查询，不允许停止、改配置。没有客户端满 30 s 后自行停止 |
| 接口 | 命名管道 `\\.\pipe\ExtendedDisplay.Screens`，只允许交互用户、SYSTEM、管理员，拒绝远程；只有「创建屏位 0/1」「移除屏位 0/1」「查询」三种定长命令，不接受路径或字符串参数 |
| 归属 | 同时只服务一个客户端；连接断开即移除它的全部屏幕，因此不再需要 `--display-guard` 看护进程 |
| 日志 | 不写用户目录；错误写 Windows 事件日志 |

**安装 / 升级**：`wifidisplay-driver-setup install` 把驱动包放入驱动库、写配置、复制并注册服务，并删除旧版建的 `Root\MttVDD` 设备（仅限有本软件标记的）。`uninstall` 停止并删除服务、文件、残留的 `SWD\ExtendedDisplay\*` 设备、驱动包和配置。

## 已被取代：固定 2 个屏位

用户选择 VDD。驱动包 `Signed-Driver-v24.12.24-x64.zip`，SHA-256 `f93e7ce3d640c83c419b1b72d2c83b2d8e34d83e8b7ba11f3328a40d2da82fa4`（上游未公布哈希，以签名为准）；已在本机核对 `.cat` 与 `.dll` 签名有效（SignPath Foundation，GlobalSign 签发），INF 版本 11.30.4.434。

**为什么不用最新的 26.12.3**：2026-12-22 在本机（Win10 19045）实测，设备安装成功、问题代码 0，但始终没有虚拟显示器。与上游 [#486](https://github.com/VirtualDrivers/Virtual-Display-Driver/issues/486) 一致：其中的分析指出 Windows 10 的 `dxgkrnl` 会比对 INF 版本与 `IndirectKmd.sys` 版本，INF 主版本号 ≥ 21 且厂商为微软时拒绝初始化；24.12.24 的 INF 主版本号是 11，不受影响。升级驱动前必须先在 Win10 22H2 上实测能出现显示器。

**不用管道增删屏。** 阅读源码（24.12.24 与 26.12.3）：`SETDISPLAYCOUNT`/`RELOAD_DRIVER` 调用的 `ReloadDriver()` 把管道句柄当作 WDF 对象取上下文，且每次都重建整个适配器。改为：

| 操作 | 做法 | 权限 |
|---|---|---|
| 安装 | `wifidisplay-driver-setup.exe install`：写配置（`count` = 2、模式表、日志关闭）、写 `HKLM\SOFTWARE\MikeTheTech\VirtualDisplayDriver\VDDPATH`、建根设备 `Root\MttVDD`、装 INF | 管理员，一次 |
| `addDisplay` | 用 `SetDisplayConfig` 把某个屏位的路径加入桌面并设模式 | 普通用户 |
| `removeDisplay` | 用 `SetDisplayConfig` 把该路径移出桌面 | 普通用户 |
| `setMode` | `SetDisplayConfig` | 普通用户 |

两个屏位在驱动启动时就存在，增删只改变它们是否属于桌面，因此第二块屏不会重载驱动、打断第一块；EDID 与连接器号不变，Windows 能记住位置。屏位识别：`QueryDisplayConfig` 目标的 `monitorDevicePath` 含 `MTT1337`，按 `connectorInstance` / 目标 id 排序得到屏位 0、1。

代价：Host 没有运行时屏位可能被 Windows 自动扩展（首次安装、切换投影模式）。对策：安装后立即移出桌面；Host 启动时及收到 `WM_DISPLAYCHANGE` 时移出未使用的屏位；看护子进程在 Host 异常退出后移出全部屏位。

**渲染显卡必须是能编码的那块。** `friendlyname` 为 `default` 时驱动选显存最大的显卡。本机（Intel UHD + Quadro P520，后者没有 NVENC）实测 1080p、Intel 硬件编码：由 P520 渲染时跨显卡拷贝，只有 17.6 帧、抓取到编码完成中位 62 ms；改为 Intel 渲染后 30.1 帧、19 ms。因此安装时由 Host 传入 `--gpu <有 H.264 硬件编码器的第一块显卡>`，没有这样的显卡时用 `default`。驱动按 DXGI 描述名匹配（不分大小写），找不到则退回显存最大者。

**`SetDisplayConfig` 实测（19045，普通用户）**：启用屏位 0 用 0.56 s、再启用屏位 1 用 0.09 s，实体屏参数不变；旋转、缩放字段须显式填 `IDENTITY` / `PREFERRED`，目标模式索引填无效值并给出刷新率，否则返回 87。`\\.\DISPLAYn` 的编号每次重启驱动都会变，不能存盘。

本机已装 GameViewer 虚拟显示（`Root\GameViewerIddDriver`），与 VDD 无关，任何操作都不得触碰。

## 原决策（提议，已被取代）

**首选 SudoVDA，备选 VDD（MttVDD）。**

理由：只有 SudoVDA 同时满足按屏增删（加第二台不打断第一台）、由我们指定身份、加屏即指定 1080p30、进程死亡自动撤屏；接口只有 6 个 IOCTL 和一个头文件；同为 GPL-3.0 的 Apollo 已随附分发它。代价是自签名证书和维护停滞。VDD 签名与活跃度更好，但增删屏等于重载适配器，两台 Display 会互相打断；其[管道 ACL 为 Everyone 完全控制](https://github.com/VirtualDrivers/Virtual-Display-Driver/blob/26.12.3/Virtual%20Display%20Driver%20%28HDR%29/MttVDD/Driver.cpp)，改屏数不校验管理员。若用户不能接受导入自签根证书，则改用 VDD。

**合规**：驱动是独立进程（WUDFHost）内的独立程序，经 IOCTL 通信，【推断】属 GPL 的[单纯聚合](https://www.gnu.org/licenses/gpl-faq.html#MereAggregation)，不要求与 GPL 兼容链接。两个候选都派生自[微软 IndirectDisplay 示例](https://github.com/microsoft/Windows-driver-samples/tree/main/video/IndirectDisplay)，该仓库许可证为 [MS-PL](https://github.com/microsoft/Windows-driver-samples/blob/main/LICENSE)，下游改标 MIT/CC0 是否充分**未证实**；`LICENSES/` 应同时登记 MS-PL。只复制/改写接口头文件进 Host 前，应请作者补 LICENSE 文件。

## 接入 `IVirtualDisplayBackend`

| 接口 | 实现 |
|---|---|
| `addDisplay` | `IOCTL_ADD_VIRTUAL_DISPLAY`。`MonitorGuid` 按配对 Display 固定生成并持久化；返回的 `TargetId` 用于经 `QueryDisplayConfig` 找到 `\\.\DISPLAYn`，交给 DXGI Duplication |
| `removeDisplay` | `IOCTL_REMOVE_VIRTUAL_DISPLAY`（同一 GUID） |
| `setMode` | 模式已在列表：`SetDisplayConfig`；否则删后以同一 GUID 重加（对已存在 GUID 再 ADD 只返回原屏，不改模式） |
| `adapterOf` | ADD 返回的 LUID 是 `IddCxMonitorArrival` 的 `OsAdapterLuid`，【推断】是虚拟适配器而非渲染显卡；应以 DXGI 枚举到该输出所在适配器为准。指定显卡用 `IOCTL_SET_RENDER_ADAPTER`（全局，非按屏） |
| 保活 | 后端线程每 1 s 发 `IOCTL_DRIVER_PING`；启动时读 `IOCTL_GET_PROTOCOL_VERSION` 并校验 |

另：源码中的 SwapChain 处理线程不向外导出帧，三者均未见公开的直取帧通道，故 M0/M1 维持 ADR-002（DXGI），架构文档的"IddCx SwapChain 优先"只有自改/自研驱动才能实现。硬件光标已由 ADR-002 的指针合成覆盖。

## 安装与卸载

需管理员（安装一次即可；设备接口 [INF ACL](https://github.com/SudoMaker/SudoVDA/blob/master/Virtual%20Display%20Driver%20%28HDR%29/SudoVDA/SudoVDA.inf) 允许普通用户读写）。参照 [Apollo 安装脚本](https://github.com/ClassicOldSong/Apollo/blob/master/src_assets/windows/drivers/sudovda/install.bat)：

1. `certutil -addstore -f root` 与 `TrustedPublisher` 导入 `sudovda.cer`。[受信任发布者内的证书使安装不再弹窗](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/trusted-publishers-certificate-store)。
2. 用 [nefcon](https://github.com/nefarius/nefcon)（MIT）或 SetupAPI 创建根枚举设备节点 `root\sudomaker\sudovda` 并安装 INF（[pnputil](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/pnputil-command-syntax) `/add-driver` 只能入库，不能创建根设备）。
3. 设 `HKLM\SOFTWARE\SudoMaker\SudoVDA`：`maxMonitors=2`（`watchdog` 保持默认），重载设备。
4. 卸载：删设备节点 → `pnputil /delete-driver oemNN.inf /uninstall` → 按指纹删除两处证书 → 删注册表键。

安装器必须明示"将向本机导入一张第三方自签名根证书"并取得同意（该证书 EKU 仅代码签名）。检测到已有 SudoVDA（如 Apollo 装的）时复用、卸载时不删。

**签名与 Secure Boot**：包内只有 UMDF DLL，内核部分是系统自带的 WUDFRd / IndirectKmd；【推断】不受[内核模式签名策略](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-policy--windows-vista-and-later-)约束，Secure Boot 开启、无需 testsigning 即可安装（Apollo 即如此分发）。19045 与 Win11 均**未在本机验证**。VDD 路线不需导根证书；不预置 TrustedPublisher 时【推断】会弹一次发布者确认框。[Attestation 签名需 EV 证书，现仅面向测试场景](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation)，自签发布版时再评估。

**系统版本**：SudoVDA 按 IddCx 1.10 构建、UMDF 2.25；19045 仅提供 [IddCx 1.5](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/iddcx-versions)。Apollo 文档提及 Win10（仅无 HDR），【推断】19045 可用，最低版本**未证实**。

## 风险

- 自签根证书：信任面扩大，可能被安全软件或企业策略拒绝。
- Apollo 现带二进制（DriverVer 1.10.9.289，2025-07）晚于公开仓库末次提交，**对应源码未证实**。发布前应从固定提交自行构建并用本项目证书签名（仍有根证书问题，除非取得受信任代码签名；私有仓库能否用 SignPath Foundation 未证实）。
- 身份记忆：连接器号来自先进先出队列，删后重加可能换号，【推断】Windows 可能当成新显示器、丢失排列。若实测成立，需打补丁（按 GUID 固定连接器号）。
- 看门狗全局共享，任何进程的 IOCTL 都会续命；任何本地用户都能加删屏。与 Apollo 同机时共用配额。
- [Windows 10 按"在线显示器组合"记忆布局](https://github.com/nomi-san/parsec-vdd#2-windows-10-connectivity-registry-quirk)，先删中间屏会使其余回落默认。
- IddCx 回调内做重活会被系统看门狗终止（VDD [#531](https://github.com/VirtualDrivers/Virtual-Display-Driver/issues/531)）；SudoVDA 是否有同类问题未证实。
- 上游停滞：后端接口保证可换；长期以自研/自维护分支兜底。

## 实机待验（需用户批准安装驱动）

1. Win10 19045、Win11、Secure Boot 开：静默安装、卸载是否干净、是否需重启。
2. 加/删 1 与 2 屏；加第二屏时第一屏的 Duplication 是否仅需重建。
3. 1080p30 / 1440p30 / 4K30 实际生效的刷新率，运行时切换。
4. 重启、重连、交换连接顺序后排列与缩放是否保持。
5. 多显卡上渲染显卡切换、`adapterOf` 实际值、编码器跨卡情况。
6. 杀掉 Host 后撤屏时间；睡眠/唤醒、显卡驱动更新、锁屏/UAC 后恢复。
7. 30 分钟 2 路拖窗稳定性，光标合成是否正确（无双指针）。
