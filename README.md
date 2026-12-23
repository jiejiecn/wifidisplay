# 无线扩展显示器（Extended Display）

把同一局域网里的 Windows 电脑、Android 电视、盒子或投影仪用作 Windows 或 macOS 电脑的第二块屏幕。新屏幕会出现在系统的显示器设置中，可以调整位置并把窗口拖过去。Windows 需要先安装扩展屏组件（不安装也能连接，但只能镜像主屏）；macOS 不用安装组件，只需授予「屏幕录制」权限。

正式版见 [GitHub Releases](https://github.com/jiejiecn/wifidisplay/releases)。Windows 下载 `win-x64.zip`，Mac 按芯片选择 `macos-arm64.zip` 或 `macos-x86_64.zip`，Android 11 及以上设备下载 `android.apk`；Android 6.0 小米电视实测使用的是单独的兼容测试包。完整文件名含版本号；`Source code` 是源码，不是安装包。

## 功能

- 自动发现同一子网内的显示端，也可以手动填写 IPv4 地址。首次使用六位码配对，之后无需再次输入。
- 一台电脑最多连接两台显示端；每路可单独设置分辨率、帧率和码率，默认 **1080p / 60 FPS / 10 Mbps**。
- 通过 UDP 传输 H.264 视频，可选视频加密。显示端可全屏显示和叠加调试信息。
- 只传画面，不传声音，也不回传键鼠、触摸或遥控器输入。需要使用本项目的显示端，不兼容 Miracast 或 AirPlay。

## 支持的环境

| 平台 | 电脑端（发送桌面画面） | 显示端（接收并显示画面） |
| --- | --- | --- |
| **Windows** | Windows 10 / 11 x64，运行 `ed-host.exe`，需要 H.264 编码能力。独立扩展需管理员安装扩展屏组件；不装可镜像主屏。 | 运行 `ed-display.exe`，需要 Direct3D 11 和 Media Foundation。目标为 Windows 7 SP1 至 Windows 11 x64；Windows 7 尚未实机验证。 |
| **macOS** | macOS 13.3 及以上，Apple 芯片或 Intel，运行 `ED Host.app`。需授予「屏幕录制」权限，无需安装驱动。 | 不支持。Mac 可发送画面，但不能用本项目接收画面。 |
| **Android** | 不支持。 | 电视、电视盒子或投影仪，需支持横屏和 MediaCodec H.264 解码。标准 APK 要求 Android 11（API 30）及以上，支持 `arm64-v8a` 和 `armeabi-v7a`。 |

**Android 真机实测：**

| 设备 | 底层 Android 版本 | 测试结果 |
| --- | --- | --- |
| 小米电视 | **Android 6.0（API 23）** | 已使用 `0.2.5-mitv23` 兼容测试包运行成功。这是目前实测的最低版本；标准 APK 不能安装在 Android 6.0 上。 |
| 坚果投影仪 | **Android 11（API 30）** | 已作为显示端运行成功，系统版本满足标准 APK 要求。 |

兼容测试包不在当前自动发布产物中。其他电视和投影仪请按底层 Android 版本、CPU 架构和解码能力判断，详见 [Android 显示端说明](display-android/README.md)。

设备之间需通过局域网 IPv4 互通，允许 TCP 控制连接和 UDP 视频流量；不要求联网。建议使用网线或稳定的 Wi-Fi。设备解码性能不足时，可先试 **720p / 30 FPS**。

## 界面预览

**Windows · 程序截图**（使用演示设备和配对码）

| 电脑端：查看、连接和管理屏幕 | 显示端：在电脑上输入这里的六位码 |
| --- | --- |
| ![Windows 电脑端的屏幕列表](docs/screenshots/windows-host.png) | ![Windows 显示端等待配对](docs/screenshots/windows-display.png) |

**macOS · 电脑端程序截图**

| 选择屏幕：查看附近设备及配对状态 | 我的屏幕：客厅电视已连接 |
| --- | --- |
| ![macOS 电脑端列出附近的会议室投影和客厅电视](docs/screenshots/macos-host-connect.png) | ![macOS 电脑端显示客厅电视已连接，可调整位置或断开](docs/screenshots/macos-host-screens.png) |

## 开始使用

1. **先打开显示端。** 在另一台 Windows 电脑上运行 `ed-display.exe`，或在 Android 电视、盒子、投影仪上安装对应的 APK，打开「无线扩展屏」并保持在前台。
2. **再从电脑发起配对。** Windows 打开 `ed-host.exe`，Mac 打开 `ED Host.app`。选择「添加屏幕」，选中设备，在电脑上输入显示端的六位码。搜不到设备时，手动填写显示端显示的地址。
3. **排列扩展屏。** Windows 需先安装「扩展屏组件」，再到「显示设置」选择扩展并排列屏幕。Mac 在首次授权后，到「系统设置 › 显示器」排列屏幕。macOS 的虚拟屏依赖系统私有接口，系统升级后若接口不可用，只能镜像主屏。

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

## 自动构建和发布

分支推送、PR 和单平台手动运行分别构建并测试 Windows、macOS（Apple 芯片和 Intel）、Android。可在 Actions 的对应运行记录中下载构建产物。手动运行 `release` 可一次试构建全部平台，不签名、不发布；只有推送版本标签才会使用 Android 证书并创建 Release 草稿。

### 一次性配置

1. 将工作流连同项目代码推送到 GitHub 默认分支，启用 Actions，允许发布任务使用 `contents: write`。建议用仓库规则限制 `v*` 标签的创建、修改和删除，只允许可信维护者发布。
2. 在 Settings → Secrets and variables → Actions 中添加四个 Repository secrets。证书放在仓库外并备份；若已有正式版，使用原签名。不要提交证书、密码或 Base64 文本。

| Secret | 值 |
| --- | --- |
| `ANDROID_KEYSTORE_BASE64` | 密钥库文件的单行 Base64，不含引号和前缀 |
| `ANDROID_KEYSTORE_PASSWORD` | 密钥库密码 |
| `ANDROID_KEY_ALIAS` | 签名密钥别名 |
| `ANDROID_KEY_PASSWORD` | 签名密钥密码，若与库密码相同也需配置 |

Windows 可用 PowerShell 将 Base64 直接复制到剪贴板，粘贴到对应 Secret 后清空剪贴板。Base64 不是加密，请勿分享或保存到日志。

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes('D:\Certificates\extended_display\android-release.jks')) | Set-Clipboard
```

### 试跑与发布

- **不需要证书**：Actions → `release` → Run workflow，检查三个 ZIP 和未签名的 `app-release-unsigned.apk`。未签名包不能直接安装；需要真机调试时运行 `android` 工作流下载 Debug APK。普通推送和 PR 不会读取正式签名。
- **预览当前版本说明**：在项目根目录运行 `pwsh ./tools/release.ps1 -Version 0.2.9 -Check`，版本号替换为当前版本。此模式只验证版本和生成说明，不写文件或访问远端。
- **发布新版本**：先在 `main` 提交功能改动，再在 [CHANGELOG.md](CHANGELOG.md) 增加唯一的 `## [0.3.0]` 段落及更新内容。除了更新日志，工作区和暂存区必须干净。用 PowerShell 7 执行：

```powershell
pwsh ./tools/release.ps1 -Version 0.3.0 -WhatIf
pwsh ./tools/release.ps1 -Version 0.3.0
```

确认后脚本同步版本，按需提交版本文件与更新日志，创建 `v0.3.0` 标签，将 `main` 和标签原子推送到 `origin`。如果推送被拒绝，本地提交和标签仍保留，先检查 `git status` 和 `git tag`，不要强推或重复打标签。若 `main` 要求 PR，改用 `pwsh ./tools/set-version.ps1 -Version 0.3.0` 更新版本，经 PR 合并后在对应提交上创建并推送标签。

测试版使用 `0.3.0-beta.1` 等完整版本号，更新日志标题也要包含后缀。`CMakeLists.txt` 提供主版本和后缀；Windows 清单及 macOS 系统版本使用纯数字，发布文件名带后缀。Android 的 `versionCode` 按主、次、补丁、修订号依次以 100 为基数拼接：主版本 0–2099，次版本、补丁 0–99，Beta 为 1–98，正式版为 99。不能从正式版退回同一版本的 Beta。

推送标签后，工作流校验版本、更新日志，等待各平台构建和测试通过，再独立签名并验证 APK。签名缺失或验证失败时不发布。成功后到 Releases 检查草稿里的四个下载包和 `SHA256SUMS.txt`；Beta 草稿标记为预发布。macOS 包为临时签名，CI 不验证屏幕录制、虚拟屏或实际投屏；请真机验收后手动点击 Publish release。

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
