# 构建、测试与发布

以下命令均从仓库根目录执行，除非另有说明。

## macOS 电脑端第一次打开

1. 解压后把 `ED Host.app` 拖进「应用程序」。程序没有经过 Apple 公证，第一次打开会被 Gatekeeper 拦下：到「系统设置 › 隐私与安全性」点「仍要打开」。
2. 按界面上的提示，在「系统设置 › 隐私与安全性 › 屏幕录制」里允许「无线扩展屏」，然后重新打开程序。macOS 15 起系统会定期要求再次确认；换了新版本也可能要重新授权。
3. 系统询问「本地网络」权限时点「允许」，否则搜不到也连不上显示端。
4. 连接后到「系统设置 › 显示器」排列屏幕。关闭窗口后程序留在菜单栏中，要退出请选「退出」或按 ⌘Q。

### 更新后要重新授权「屏幕录制」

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

APK 位于 `display-android/app/build/outputs/apk/debug/app-debug.apk`。安装和部署见 [Android 构建说明](../display-android/README.md#构建和部署仅开发者需要)。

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
- **发布新版本**：先在 `main` 提交功能改动，再在 [CHANGELOG.md](../CHANGELOG.md) 增加唯一的 `## [0.3.0]` 段落及更新内容。除了更新日志，工作区和暂存区必须干净。用 PowerShell 7 执行：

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
| [`host-windows/`](../host-windows/) | 电脑端：虚拟显示管理、画面捕获、编码和发送 |
| [`host-macos/`](../host-macos/) · [`net-macos/`](../net-macos/) | macOS 电脑端（与 `host-windows/` 共用会话和屏幕管理代码）及其网络实现 |
| [`display-windows/`](../display-windows/) · [`display-android/`](../display-android/) | Windows 和 Android 接收端：解码、显示和本地设置 |
| [`common/`](../common/) · [`net-win32/`](../net-win32/) · [`ui-win32/`](../ui-win32/) | 跨平台协议与统计、Windows 网络和 UI 公共库 |
| [`cmake/`](../cmake/) · [`tests/`](../tests/) · [`tools/`](../tools/) | 构建配置、测试、诊断与打包脚本 |
| [`docs/`](./) | 需求、架构、协议、开发计划、架构决策和界面原型 |
| [`third_party/`](../third_party/) · [`LICENSES/`](../LICENSES/) | 随仓库分发的第三方组件及许可证 |

`build/` 和 `dist/` 是本地产物目录，不纳入版本控制。
