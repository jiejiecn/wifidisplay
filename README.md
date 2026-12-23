# 无线扩展显示器（Extended Display）

把同一局域网里的 Windows 电脑、Android 电视、盒子或投影仪用作 Windows 电脑的第二块屏幕。安装扩展屏组件后，新屏幕会出现在 Windows「显示设置」中，可以调整位置并把窗口拖过去；不安装也能连接，但只能镜像主屏。

## 功能

- 自动发现同一子网内的显示端，也可以手动填写 IPv4 地址。首次使用六位码配对，之后无需再次输入。
- 一台电脑最多连接两台显示端；每路可单独设置分辨率、帧率和码率，默认 **1080p / 60 FPS / 10 Mbps**。
- 通过 UDP 传输 H.264 视频，可选视频加密。显示端可全屏显示和叠加调试信息。
- 只传画面，不传声音，也不回传键鼠、触摸或遥控器输入。需要使用本项目的显示端，不兼容 Miracast 或 AirPlay。

## 支持的环境

| 角色 | 系统与要求 |
| --- | --- |
| **电脑端** `ed-host.exe` | Windows 10 / 11 x64，需要 H.264 编码能力。独立扩展屏需要管理员权限安装虚拟显示驱动和系统服务。 |
| **Windows 显示端** `ed-display.exe` | 目标为 Windows 7 SP1 至 Windows 11 x64，需要 Direct3D 11 和 Media Foundation；Windows 7 尚未实机验证。 |
| **Android 显示端** | Android 11（API 30）或更高，支持 `arm64-v8a` 或 `armeabi-v7a`，需要 MediaCodec H.264 解码。界面面向横屏和遥控器；实测设备与安装详情见 [Android 显示端说明](display-android/README.md)。 |

设备之间需通过局域网 IPv4 互通，允许 TCP 控制连接和 UDP 视频流量；不要求联网。建议使用网线或稳定的 Wi-Fi。设备解码性能不足时，可先试 **720p / 30 FPS**。

## 开始使用

1. 在另一台 Windows 电脑上运行 `ed-display.exe`，或在 Android 设备安装并打开「无线扩展屏」，保持应用在前台。
2. 在电脑端运行 `ed-host.exe`，选择「添加屏幕」，选中设备并输入显示端上的六位码。搜不到时，手动填写显示端显示的地址。
3. 如需独立扩展屏，在电脑端安装「扩展屏组件」，再到 Windows「显示设置」选择扩展并排列屏幕。

## 从源码构建

**Windows：** 在仓库根目录使用 PowerShell。需要 Visual Studio 2022 或 Build Tools（含 MSVC x64、Windows SDK、CMake 3.21+ 和 Ninja），以及已初始化的 vcpkg。将 `VCPKG_ROOT` 指向 vcpkg 目录。

```powershell
.\tools\msvc.cmd cmake --preset win-x64-release
.\tools\msvc.cmd cmake --build --preset win-x64-release
.\tools\msvc.cmd ctest --preset win-x64-release
powershell -ExecutionPolicy RemoteSigned -File .\tools\package.ps1
```

程序位于 `build/win-x64-release/` 下的 `host-windows/` 和 `display-windows/`，打包后的 ZIP 位于 `build/dist/`。开发调试可把预设换成 `win-x64-debug`。

**Android：** 需要 JDK 17、SDK Platform 35、Build Tools 35.0.0、NDK 27.3.13750724 和 CMake 3.22.1。配置 `ANDROID_HOME` 或 `display-android/local.properties` 后，从仓库根目录执行：

```powershell
Set-Location display-android
.\gradlew.bat :app:assembleDebug :app:testDebugUnitTest :app:lintDebug
```

APK 位于 `display-android/app/build/outputs/apk/debug/app-debug.apk`。安装和部署见 [Android 构建说明](display-android/README.md#构建和部署仅开发者需要)。

## 项目目录

| 目录 | 内容 |
| --- | --- |
| [`host-windows/`](host-windows/) | 电脑端：虚拟显示管理、画面捕获、编码和发送 |
| [`display-windows/`](display-windows/) · [`display-android/`](display-android/) | Windows 和 Android 接收端：解码、显示和本地设置 |
| [`common/`](common/) · [`net-win32/`](net-win32/) · [`ui-win32/`](ui-win32/) | 跨平台协议与统计、Windows 网络和 UI 公共库 |
| [`cmake/`](cmake/) · [`tests/`](tests/) · [`tools/`](tools/) | 构建配置、测试、诊断与打包脚本 |
| [`docs/`](docs/) | 需求、架构、协议、开发计划、架构决策和界面原型 |
| [`third_party/`](third_party/) · [`LICENSES/`](LICENSES/) | 随仓库分发的第三方组件及许可证 |

`build/` 和 `dist/` 是本地产物目录，不纳入版本控制。

## 许可证

本项目使用 [GPL-3.0-only](LICENSE)。第三方组件遵循各自的许可证，见 [第三方许可说明](LICENSES/README.md)。
