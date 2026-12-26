# 无线扩展显示器（Extended Display）

我只是想要一个简单、纯粹的扩展屏工具，不用接视频线，就能把笔记本上的窗口拖到局域网里的另一块屏幕上。延迟还得足够低，像插着 HDMI 或者 DP 线那样丝滑。

osplay、oink、spacedesk、AirParrot 3 这几个都试过，在我的笔记本上没一个能正常运行。那就干脆自己写一个，顺便把家里的电视和投影也算进来，都能当扩展屏用。

电脑端有 Windows 和 Mac 两个版本，画面可以送到另一台 Windows 电脑，或者 Android 的电视、盒子、投影仪上。1080p60 的延迟在 20 ms 左右，投影仪稍微高一点。

| Windows 电脑端 | Windows 显示端 |
| --- | --- |
| ![Windows 电脑端的主界面，列出了两块屏幕](docs/screenshots/windows-host.png) | ![Windows 显示端，屏幕上是六位配对码](docs/screenshots/windows-display.png) |

这里和下面的界面截图用的都是演示数据。

## 怎么用

安装包还没放出来，得先[自己编译](docs/build-and-release.md#从源码构建)。

两台设备连同一个局域网，两边都得装这个软件，电视自带的 Miracast 和 AirPlay 用不了。

1. 先在当扩展屏的那台设备上打开显示端，Windows 是 `wifidisplay-display.exe`，电视和投影仪是「无线扩展屏」。屏幕上会出现一个六位配对码。
2. 在电脑上打开 `wifidisplay-host.exe`，Mac 是 `wifidisplay.app`。点「添加屏幕」，选中那台设备，输入配对码。配过一次，以后就能直接连。
3. 新屏幕默认排在最右边，把窗口一直往右拖就过去了。想换位置，到系统的显示设置里调。

列表里找不到那台设备的话，手动输地址也行，显示端的屏幕上写着。

Windows 第一次运行会提示安装「扩展屏组件」，要管理员权限。不装也能连，但只能镜像主屏。

Mac 不用装驱动，但要给「屏幕录制」和「本地网络」权限，第一次打开照着[这几步](docs/build-and-release.md#macos-电脑端第一次打开)来就行。

| 在 Mac 上选屏幕 | 连上以后 |
| --- | --- |
| ![Mac 电脑端的「选择屏幕」页](docs/screenshots/macos-host-connect.png) | ![Mac 电脑端的主界面，客厅电视已连接](docs/screenshots/macos-host-screens.png) |

一台电脑最多连两块屏，分辨率、帧率、码率各调各的，默认都是 1080p60、10 Mbps。老电视要是卡，就先降到 720p30。

这个软件只传画面，声音还在电脑上，也不能在扩展屏那边用键鼠或者触摸来操作电脑。Android 上要让它一直开在前台，切到别的应用就断了。

## 支持哪些系统

| | 电脑端 | 显示端 |
| --- | --- | --- |
| Windows | 10 / 11，x64 | 7 SP1 到 11，x64 |
| macOS | 13.3 及以上，Intel 和 Apple 芯片 | 不支持 |
| Android | 不支持 | 11 及以上，ARM |

显示端我实际跑过的有一台 Win11 电脑、坚果 T912 投影仪和一台小米电视。小米电视还是 Android 6.0，普通的 APK 装不上，另外改了个兼容版才跑起来，没合进这个仓库。Android 这边具体的要求看 [display-android](display-android/README.md)。

Win7 和 Apple 芯片的 Mac 还没在真机上试过。

## 延迟

2026-12-24 用笔记本连着另一台 Windows 电脑记了一分钟（[原始数据](docs/measurements/windows-to-windows-2026-12-24.csv)），延迟在 12 到 22 ms 之间，中位数 19.7 ms。

![笔记本连另一台 Windows 电脑，一分钟里的画面延迟曲线](docs/screenshots/windows-lan-stats.png)

投到坚果 T912 上是 [24～26 ms](display-android/device-test.md#windows-电脑端互通)。两次测的都是 1080p60、10 Mbps，帧率基本跑满。笔记本是 i7-10510U，用核显编码。

数字是软件自己算的，从抓到画面算到交给屏幕显示，屏幕本身的延迟不在里面。

自己连上以后也能看。Windows 显示端的左上角默认就有，按 `F1` 可以关掉；Android 上按遥控器的确认键，在菜单里打开「调试信息」。下面这张是在 T912 上截的，当时设的是 30 帧。

![坚果 T912 上的调试信息，延迟 14 ms，30 FPS](docs/screenshots/android-stream-stats.png)

### 低延迟模式

这 20 ms 里面，光编码就占了 10～11 ms，总想再压一压。先去掉了编码前一次多余的画面复制，省下差不多 1 ms。

后来想到，在 Mac 上编码的同时让 GPU 再跑一个小的计算任务，延迟能降下来，那 Windows 上是不是也行？2026-12-25 试了一下，编码一帧从 9～10 ms 降到 6 ms 左右。同一台电脑自己连自己，画面延迟从 17.1 ms 降到 13.5 ms，实际用起来也挺明显。我猜是光编码的话核显太闲，频率上不去，给它找点活干反而快了。

再拿同样的办法去一台 Intel Mac 上测了三轮，反倒没效果。得让显卡一直不停地跑才有用，太费电了，所以 Mac 版没加。

这个开关在 Windows 电脑端的「设置」里，0.2.10 开始有，默认是关的。只对 Intel 显卡有用，可能会费电一点，这个没测过。同时连两块屏的时候也没这么明显。

完整的数据在 [Wiki](https://github.com/jiejiecn/wifidisplay/wiki/性能与画质) 里，试过的其他办法记在[这里](docs/adr/0009-low-latency-mode.md)。

## 其他

更细的说明都在 [Wiki](https://github.com/jiejiecn/wifidisplay/wiki) 里。搜不到设备、连不上、画面卡的话，先看看[常见问题](https://github.com/jiejiecn/wifidisplay/wiki/常见问题)。

开发文档在 [docs](docs/README.md)，更新记录在 [CHANGELOG](CHANGELOG.md)。许可证是 [GPL-3.0-only](LICENSE)，用到的第三方组件列在 [LICENSES](LICENSES/README.md) 里。
