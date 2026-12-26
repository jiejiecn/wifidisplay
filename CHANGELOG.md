# 更新日志

## [未发布]

- 程序文件名改为以 `wifidisplay` 开头：Windows 电脑端是 `wifidisplay-host.exe`，Windows 显示端是 `wifidisplay-display.exe`，macOS 电脑端是 `wifidisplay.app`。设置、配对记录和已经装好的扩展屏组件照常使用。
- 安装包的文件名也改为以 `wifidisplay` 开头，例如 `wifidisplay-<版本号>-win-x64.zip`。
- 从旧版本升级时，如果开过「开机自动启动」，要在新版本里关掉再打开一次。macOS 上请删掉旧的 `ED Host.app`。

## [0.2.10]

- Windows 电脑端「设置」增加全局选项「低延迟模式」，默认关闭，只在有 Intel 显卡的电脑上显示。用 Intel 显卡硬件编码时缩短编码耗时，修改后立即生效、不用重新连接，可能更耗电。
- Windows 电脑端编码前少复制一次画面，编码耗时略有下降。
- Windows 电脑端「设置」对话框可以用键盘操作，并支持读屏软件。
- macOS 电脑端的「关于」改为与 Windows 相同的「设置」对话框，也可以按 ⌘, 打开。macOS 暂不提供「低延迟模式」。

## [0.2.9]

- 统一 Windows、macOS 和 Android 的版本号，Android 设备发现与连接握手使用同一版本。
- 增加三平台自动构建、测试和 GitHub Release 草稿，下载包附带 SHA-256 校验文件。
