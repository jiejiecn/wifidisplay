# 无线扩展显示器（Extended Display）

我想要的很简单：不用接视频线，就能把笔记本上的窗口拖到局域网里的另一块屏幕上。我最在意的是延迟：希望窗口能跟着鼠标走，像用 HDMI 或 DisplayPort（DP）直连显示器一样顺滑。

我试过 osplay、oink、spacedesk 和 AirParrot 3，可惜都没能在我这台笔记本上正常运行。那就自己写一个，顺便让家里的电视和投影仪也能当扩展屏。

## 局域网扩展屏：延迟实测

### Windows → Windows

2026-12-24，局域网内两台 Windows 电脑连接时，发送端启用了独立虚拟屏，使用 Intel QSV 编码，设置为 **1080p / 60 FPS / 10 Mbps**。连续 59.5 秒的 120 条上报记录中，画面延迟中位数为 **19.71 ms**，P95 为 **22.06 ms**；接收帧率中位数为 **59 FPS**，重组缺帧计数增加了 **0 帧**。

![Windows 到 Windows 的实测曲线：画面延迟中位数 19.71 ms，P95 22.06 ms](docs/screenshots/windows-lan-stats.png)

图由[本次会话的匿名采样数据](docs/measurements/windows-to-windows-2026-12-24.csv)生成，不是接收端截屏。每个延迟读数是显示端最近 2 秒的估算中位数；上面的 P95 按这些读数计算，不是逐帧 P95，也不含面板实际发光时间。

### Windows → Android 投影仪

Windows 电脑端使用 Intel QSV 编码，T912 投影仪（Android 11）硬件解码。两轮测试传输的都是**独立扩展桌面**，不是主屏镜像；画面设置为 **1080p / 60 FPS / 10 Mbps**。

| 测试场景 | 接收帧率（中位数） | 画面延迟（软件估算中位数） |
| --- | ---: | ---: |
| 首次配对（30 秒） | 59.925 FPS | **23.75 ms** |
| 重新连接并开启视频加密（18 秒） | 60.025 FPS | **26.17 ms** |

延迟统计到接收端提交画面为止，不含投影仪实际成像的时间。这两次短测没有与 HDMI / DP 直连对测，不代表每台设备都能达到同样的延迟。[查看真机测试记录](display-android/device-test.md#windows-电脑端互通)。

![Android 显示端调试信息：画面延迟 14 ms、帧率 30 FPS、解码耗时 7.5 ms](docs/screenshots/android-stream-stats.png)

*显示端调试面板局部。图中 14 ms 是另一段串流在 30 FPS 时的即时读数，不是上表 60 FPS 测试的中位数。*

## 支持的环境

| 平台 | 电脑端（发送） | 显示端（接收） |
| --- | --- | --- |
| Windows | Windows 10 / 11 x64，需支持 H.264 编码 | 目标为 Windows 7 SP1 至 11 x64；需 Direct3D 11 和 Media Foundation，Windows 7 尚未实机验证 |
| macOS | macOS 13.3 及以上，支持 Apple 芯片和 Intel | 不支持 |
| Android | 不支持 | 标准 APK 要求 Android 11 及以上、32 或 64 位 ARM、MediaCodec H.264 解码 |

**Android 实测：** 坚果投影仪（Android 11）已运行成功；小米电视使用单独的 `0.2.5-mitv23` 兼容测试包，实测最低为 **Android 6.0**。该兼容包不在自动发布产物中。[Android 设备要求与操作说明](display-android/README.md)。

## 开始使用

1. **打开显示端。** 两台设备接入同一局域网，确保 IPv4 互通。Windows 运行 `ed-display.exe`；Android 打开「无线扩展屏」并保持在前台。
2. **在电脑上配对。** Windows 运行 `ed-host.exe`，Mac 打开 `ED Host.app`。点「添加屏幕」，选择设备，输入显示端上的六位码。搜不到时可手动填写显示端地址。
3. **排列屏幕。** Windows 需以管理员权限安装「扩展屏组件」，不装只能镜像。Mac 无需驱动，但要允许「屏幕录制」及系统询问的「本地网络」权限。连接后，在系统显示设置中排列屏幕，就能把窗口拖过去。[Mac 首次打开及授权说明](docs/build-and-release.md#macos-电脑端第一次打开)。

一台电脑最多可连接两块屏幕，每块都能单独调整分辨率、帧率和码率；老设备若卡顿，可先试 **720p / 30 FPS**。本工具只传画面，不传声音，也不回传键鼠或触摸输入；两端均需运行本项目的软件，不兼容 Miracast 或 AirPlay。

## 界面预览

**Windows · 程序截图**（使用演示设备和配对码）

| 电脑端：查看、连接和管理屏幕 | 显示端：在电脑上输入这里的六位码 |
| --- | --- |
| ![Windows 电脑端的屏幕列表](docs/screenshots/windows-host.png) | ![Windows 显示端等待配对](docs/screenshots/windows-display.png) |

**macOS · 电脑端程序截图**

| 选择屏幕：查看附近设备及配对状态 | 我的屏幕：客厅电视已连接 |
| --- | --- |
| ![macOS 电脑端列出附近的会议室投影和客厅电视](docs/screenshots/macos-host-connect.png) | ![macOS 电脑端显示客厅电视已连接，可调整位置或断开](docs/screenshots/macos-host-screens.png) |

## 开发与许可

[源码构建与发布指南](docs/build-and-release.md) · [项目文档](docs/README.md) · [更新日志](CHANGELOG.md)

本项目使用 [GPL-3.0-only](LICENSE)；第三方组件见[许可说明](LICENSES/README.md)。
