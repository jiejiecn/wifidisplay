# 无线扩展显示器（Extended Display）

把同一局域网里的 Windows 电脑、Android 电视、盒子或投影仪用作 Windows 或 macOS 电脑的第二块屏幕。新屏幕会出现在系统的显示器设置中，可以调整位置并把窗口拖过去。Windows 需要先安装扩展屏组件（不安装也能连接，但只能镜像主屏）；macOS 不用安装组件，只需授予「屏幕录制」权限。

## 功能

- 自动发现同一子网内的显示端，也可以手动填写 IPv4 地址。首次使用六位码配对，之后无需再次输入。
- 一台电脑最多连接两台显示端；每路可单独设置分辨率、帧率和码率，默认 **1080p / 60 FPS / 10 Mbps**。
- 通过 UDP 传输 H.264 视频，可选视频加密。显示端可全屏显示和叠加调试信息。
- 只传画面，不传声音，也不回传键鼠、触摸或遥控器输入。需要使用本项目的显示端，不兼容 Miracast 或 AirPlay。

## 支持的环境

| 角色 | 系统与要求 |
| --- | --- |
| **电脑端** `ed-host.exe` | Windows 10 / 11 x64，需要 H.264 编码能力。独立扩展屏需要管理员权限安装虚拟显示驱动和系统服务。 |
| **电脑端** `ED Host.app` | macOS 13.3 或更高，Apple 芯片或 Intel。需要「屏幕录制」权限。独立扩展屏使用系统的私有接口，系统大版本更新后可能失效，这时只能镜像主屏。 |
| **Windows 显示端** `ed-display.exe` | 目标为 Windows 7 SP1 至 Windows 11 x64，需要 Direct3D 11 和 Media Foundation；Windows 7 尚未实机验证。 |
| **Android 显示端** | Android 11（API 30）或更高，支持 `arm64-v8a` 或 `armeabi-v7a`，需要 MediaCodec H.264 解码。界面面向横屏和遥控器；实测设备与安装详情见 [Android 显示端说明](display-android/README.md)。 |

设备之间需通过局域网 IPv4 互通，允许 TCP 控制连接和 UDP 视频流量；不要求联网。建议使用网线或稳定的 Wi-Fi。设备解码性能不足时，可先试 **720p / 30 FPS**。

## 开始使用

1. 在另一台 Windows 电脑上运行 `ed-display.exe`，或在 Android 设备安装并打开「无线扩展屏」，保持应用在前台。
2. 在电脑端运行 `ed-host.exe`，选择「添加屏幕」，选中设备并输入显示端上的六位码。搜不到时，手动填写显示端显示的地址。
3. 如需独立扩展屏，在电脑端安装「扩展屏组件」，再到 Windows「显示设置」选择扩展并排列屏幕。

### macOS 电脑端第一次打开

1. 解压后把 `ED Host.app` 拖进「应用程序」。程序没有经过 Apple 公证，第一次打开会被 Gatekeeper 拦下：到「系统设置 › 隐私与安全性」点「仍要打开」。
2. 按界面上的提示，在「系统设置 › 隐私与安全性 › 屏幕录制」里允许「无线扩展屏」，然后重新打开程序。macOS 15 起系统会定期要求再次确认；换了新版本也可能要重新授权。
3. 系统询问「本地网络」权限时点「允许」，否则搜不到也连不上显示端。
4. 连接后到「系统设置 › 显示器」排列屏幕。关闭窗口后程序留在菜单栏中，要退出请选「退出」或按 ⌘Q。

#### 更新后要重新授权「屏幕录制」

macOS 按签名辨认已授权的程序。默认的临时签名（ad hoc）只能用程序内容的哈希（cdhash）辨认，每次重新构建都不一样，所以更新后原来的授权失效。自己构建时，先运行一次下面的脚本，再打包：

```sh
tools/create-signing-cert-macos.sh   # 在钥匙串里建自签名证书 “ED Host Local Signing”，已有则什么都不做
tools/package-macos.sh
```

之后打出的包按证书辨认，更新后授权保留。从临时签名换到证书签名时还要最后授权一次。证书只在这台电脑的钥匙串里，不需要设为信任；换电脑构建或删掉它重建，也要重新授权一次。环境变量 `ED_CODESIGN_IDENTITY` 可指定别的签名身份，`-` 表示临时签名；直接用 CMake 构建时用同名缓存变量（默认 `-`）。

如果「屏幕录制」列表里的开关已经打开，程序仍提示未授权，说明记录还是旧签名的。退出程序，执行下面的命令清掉旧记录，再打开程序重新授权：

```sh
tccutil reset ScreenCapture org.extendeddisplay.host
```

## 从源码构建

**Windows：** 在仓库根目录使用 PowerShell。需要 Visual Studio 2022 或 Build Tools（含 MSVC x64、Windows SDK、CMake 3.21+ 和 Ninja），以及已初始化的 vcpkg。将 `VCPKG_ROOT` 指向 vcpkg 目录。

```powershell
.\tools\msvc.cmd cmake --preset win-x64-release
.\tools\msvc.cmd cmake --build --preset win-x64-release
.\tools\msvc.cmd ctest --preset win-x64-release
powershell -ExecutionPolicy RemoteSigned -File .\tools\package.ps1
```

程序位于 `build/win-x64-release/` 下的 `host-windows/` 和 `display-windows/`，打包后的 ZIP 位于 `build/dist/`。开发调试可把预设换成 `win-x64-debug`。

**macOS：** 需要 Xcode 或 Command Line Tools（含 Swift）、CMake 3.21+、Ninja、pkg-config，以及已初始化的 vcpkg（`VCPKG_ROOT`，默认 `~/vcpkg`）。在仓库根目录执行：

```sh
tools/macos.sh configure release
tools/macos.sh build release
tools/macos.sh test release
tools/package-macos.sh
```

程序位于 `build/macos-release/host-macos/app/ED Host.app`，打包后的 ZIP 位于 `build/dist/`。开发调试把 `release` 换成 `debug`。`tools/e2e-macos.sh` 在本机用命令行显示端 `ed-fake-display` 做端到端联调（先构建 debug）：它会在真实桌面上临时加虚拟屏，运行时不要同时开着电脑端。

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
| [`host-macos/`](host-macos/) · [`net-macos/`](net-macos/) | macOS 电脑端（与 `host-windows/` 共用会话和屏幕管理代码）及其网络实现 |
| [`display-windows/`](display-windows/) · [`display-android/`](display-android/) | Windows 和 Android 接收端：解码、显示和本地设置 |
| [`common/`](common/) · [`net-win32/`](net-win32/) · [`ui-win32/`](ui-win32/) | 跨平台协议与统计、Windows 网络和 UI 公共库 |
| [`cmake/`](cmake/) · [`tests/`](tests/) · [`tools/`](tools/) | 构建配置、测试、诊断与打包脚本 |
| [`docs/`](docs/) | 需求、架构、协议、开发计划、架构决策和界面原型 |
| [`third_party/`](third_party/) · [`LICENSES/`](LICENSES/) | 随仓库分发的第三方组件及许可证 |

`build/` 和 `dist/` 是本地产物目录，不纳入版本控制。

## 许可证

本项目使用 [GPL-3.0-only](LICENSE)。第三方组件遵循各自的许可证，见 [第三方许可说明](LICENSES/README.md)。
