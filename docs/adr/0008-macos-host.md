# ADR-008 macOS 电脑端

- 状态：已接受（2026-12-23，用户要求 Host 适配 macOS）
- 相关：`docs/01-requirements.md` §2、`docs/02-architecture.md` §3.4、任务卡 `docs/06-macos-host-tasks.md`

## 决策

| 部分 | macOS 做法 | 对应的 Windows 做法 |
|---|---|---|
| 虚拟屏 | CoreGraphics 私有类 `CGVirtualDisplay`，运行时用 `NSClassFromString` 查找，找不到时 `slots()` 为 0，只能显示主屏 | VDD + 系统服务（ADR-001） |
| 抓屏 | ScreenCaptureKit，直接输出 NV12，含鼠标指针 | DXGI Desktop Duplication（ADR-002） |
| 编码 | VideoToolbox H.264 High，低延迟码率控制、无 B 帧、`MaxFrameDelayCount` = 0、每 10 s 强制一个 IDR；不可用时改用软件编码 | Media Foundation（ADR-007） |
| 网络 | POSIX socket；`net-win32` 的公共头文件和平台无关源码照用 | Winsock |
| 媒体加密 | CryptoKit `AES.GCM`（薄 Swift 封装，C 接口）。CommonCrypto 没有公开的 GCM | CNG |
| 界面 | AppKit（Objective-C++）+ 菜单栏图标 | Win32 + Direct2D（ADR-006） |
| 会话、屏幕管理、视图模型、协议 | **编译同一份源码**，平台差异收进少数几个头文件 | 同左 |

- 最低 macOS 13.3（`std::format` 依赖的浮点 `to_chars` 自 13.3 起才在系统 libc++ 中），x86_64 与 arm64。不进 App Store（使用了私有 API），不启用沙盒。
- 不改协议，现有的 Windows / Android 显示端无须更新。
- **签名**（2026-12-23 补充）：默认临时签名。临时签名的身份就是可执行文件的指纹（cdhash），每次重新构建都会变，系统设置里「屏幕录制」的开关仍显示打开，但对新版本无效。常用的电脑上改用自签名证书「ED Host Local Signing」（`tools/create-signing-cert-macos.sh`），身份变为「标识符 + 证书」，更新后不变。证书只在本机钥匙串里，私钥不可导出，不加入系统信任；它不能代替公证，也不能让别的电脑信任本程序。
- `docs/01-requirements.md` 的非目标「ARM 版 Windows」不变；Apple 芯片的 Mac 支持。

## 本机实测（macOS 15.7.9，Intel UHD 630，2026-12-23，临时程序）

- 创建虚拟屏 7～54 ms，进入桌面并可用约 1.4～1.9 s；60 Hz 和 75 Hz 都接受；同时两块正常。
- 释放对象后约 40 ms 消失；进程被 `SIGKILL` 后系统自动移除，因此**不需要**服务或看护进程。
- **加入虚拟屏会改变实体屏**：macOS 按「显示器组合」记忆模式，遇到新组合时把主屏从 1600×900 改成了 1920×1080。用 `CGConfigureDisplayWithDisplayMode` + `CGConfigureDisplayOrigin` 能还原，但还原后系统有时会再改一次，所以必须监听重配置回调并重复还原。虚拟屏移除后系统恢复原来的组合。
- 1080p60 全屏变化画面，硬件编码：提交到出码流中位 24 ms；低延迟码率控制模式中位 14 ms。

## 编码器取舍（实现后实测，同一台电脑）

- 硬件编码只用低延迟码率控制。普通模式会压住一帧，用 `CompleteFrames` 逐帧取出又会让每一帧都变成 IDR（300 帧中 300 帧）。
- 抓取到编码完成（1080p60 虚拟屏）：简单动画中位 11.5 ms、95% 16.2 ms；满屏噪点中位 22.5 ms、95% 26.1 ms。
- 代价：画面所需码率超出设定时，低延迟模式**丢帧**而不是降低画质，满屏噪点丢 18%～30%，一般内容不丢。
- 加一块屏 3.3～4.8 s（含还原实体屏），改模式 0.7～1.0 s。期间实体屏可能短暂切到默认分辨率再还原；用户在这 5 s 内自己改的实体屏设置也会被还原。

## 放弃的做法

- **DriverKit 显示驱动**：苹果没有公开的虚拟显示 DriverKit 类别。
- **`CGDisplayStream`**：macOS 14 起弃用。
- **钥匙串保存身份私钥**：没有开发者证书时，每次重新构建签名都会变，钥匙串会反复弹窗。改为数据目录 0700、文件 0600，同一用户的其他程序可以读到，与 DPAPI 的保护范围相近，但备份里是明文。有 Developer ID 签名后再改用钥匙串。
- **Winsock 代码改写成跨平台抽象**：Windows 端在 macOS 上无法运行测试，改动越少越安全。改为在 `net-macos` 提供所用 Winsock 子集的 POSIX 实现。

## 风险

- 私有 API 可能随系统更新改变：只在 `virtual_display_mac.mm` 一处使用，失败时退回显示主屏，不崩溃。
- 用户须授予「屏幕录制」权限；macOS 15 起系统会定期要求再次确认，且会询问「本地网络」权限。
- 没有公证的程序首次打开需要在「隐私与安全性」中放行。
