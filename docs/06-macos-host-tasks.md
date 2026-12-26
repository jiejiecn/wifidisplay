# 06 macOS 电脑端任务卡

依据 ADR-008 与 `docs/02-architecture.md` §3.4。编码由 Sonnet 完成，Opus 验收。

共同要求：C++20 / Objective-C++（ARC），SPDX 头，注释风格与现有代码一致（英文，只写原因和约束）；警告视为错误（`-Wall -Wextra`，第三方代码除外）；测试不得在用户桌面上留下虚拟屏或改动实体屏；单个测试程序在 1 分钟内结束。

## 接口约定（A、B、C 共用）

`host-windows/core/include/ed/host/platform_types.h`（A 建立）：

```cpp
#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
namespace ed::host { using FrameTexture = Microsoft::WRL::ComPtr<ID3D11Texture2D>; using FrameDevice = ID3D11Device; }
#else
// 全局命名空间，字段与 Windows 相同
using LONG = std::int32_t;
struct LUID { std::uint32_t LowPart; std::int32_t HighPart; };
struct POINT { LONG x, y; };
struct RECT { LONG left, top, right, bottom; };
namespace ed::host {
class FrameTexture;   // 持有一个 CVPixelBufferRef：可复制，构造和复制时 retain，析构时 release；get()、operator bool
class FrameDevice;    // 只声明；macOS 上 device() 返回 nullptr
}
#endif
```

- `frame_source.h`、`encoder.h`、`gpu.h`、`virtual_display.h`、`session.h` 只改用上述类型。工厂函数：macOS 为 `createScreenCaptureSource()`、`createVideoToolboxEncoder()`、`createCgVirtualBackend(VirtualDisplayOptions)`，各自在同一头文件的 `#else` 分支声明；Windows 的声明不变。
- 时钟 `qpcNowUs()`、`net::nowUs()` 在 macOS 上都是 `CLOCK_UPTIME_RAW` 微秒；`CapturedFrame::captureUs` 同一时基。
- 权限（B 实现，C 使用）`host-macos/core/include/ed/host/mac_permissions.h`：`bool screenCaptureAllowed(); void requestScreenCapture(); bool virtualDisplaysSupported();`
- CMake 目标：`ed_net`（`ed::net`）、`ed_host_core`（`ed::host_core`）、`wifidisplay-host`。根 `CMakeLists.txt` 归 A；`host-macos/CMakeLists.txt` 归 A，目录存在时加入 `core`、`app`；`host-macos/core/`、`tests/host-macos/` 归 B；`host-macos/app/` 归 C。

## A 基础：构建、网络、共用源码

文档：02 §3.2、§3.4；03 §1、§3、§4.1。

1. `CMakeLists.txt`、`CMakePresets.json`：增加 `macos-debug` / `macos-release`（Ninja、vcpkg、部署目标 13.3）。Windows 预设与目标不变。
2. `tools/macos.sh configure|build|test`：找 CMake / Ninja（PATH 优先，其次 `ED_TOOLS_BIN` 目录）和 vcpkg（`VCPKG_ROOT`，默认 `~/vcpkg`）；`test` 并行运行。
3. `net-macos/`：`src/winsock.h` 提供共用网络源码用到的 Winsock 子集（`WSAEventSelect` 语义用管道 + `poll`；`SO_NOSIGPIPE`；超长数据报丢弃）；`mdns.cpp` 里的 socket 类和网卡枚举拆成平台文件；时钟、随机数、AES-GCM（CryptoKit）、密钥存储、本机地址各自实现。
4. `ed/host/platform_types.h`，`session.cpp`、`screen_manager.cpp` 能在两个平台编译；睡眠、线程优先级、防休眠、CPU 计量移到平台头文件，Windows 部分原样搬移。
5. `tools/check-windows-syntax.sh`：用 `zig c++ -target x86_64-windows-gnu -fsyntax-only` 检查改过的共用源码。

验收：`common`、`discovery`、`net`、`mdns`、`util` 的现有测试在 macOS 全部通过；`screen_manager_test`、`session_test` 改到能在 macOS 编译并通过（只把合成画面源和编码器换成平台版本，断言不放宽）；Windows 语法检查通过。

## B 核心：虚拟屏、抓屏、编码

文档：02 §3.1、§3.3「虚拟屏」、§3.4；ADR-008。

1. `virtual_display_mac.mm`：实现 `IVirtualDisplayBackend`（接口见 `ed/host/virtual_display.h`）。
2. `screen_capture_source.mm`：实现 `IFrameSource`；流被系统停止时 `lost()` 为真并自动重建。
3. `videotoolbox_encoder.mm`：实现 `IEncoder`；输出 Annex-B，每个 IDR 前带 SPS/PPS；关键帧按需加每 10 s 一个；码率可在运行中修改；硬件失败回退软件；画面与编码尺寸不同时等比缩放留黑边。
4. `gpu_mac.mm`：`enumerateGpus()`、`enumerateOutputs()`。
5. `wifidisplay-host-probe`（macOS 版）：列出显示器、显卡；`--record` 抓取并编码到文件，输出帧率与各段延迟；`--virtual` 临时建虚拟屏。

验收：单元测试不需要权限即可通过；`ED_TEST_VDD=1` 时在真实桌面验证两块虚拟屏增删、75 Hz、实体屏始终不变（含加屏后 5 s）；1080p60 变化画面下抓取到编码完成中位 < 40 ms，录像可解码且画面正确。

## C 应用：界面、菜单栏、命令行

文档：02 §3.3「会话」「系统栏图标」「界面规则」、§3.4；`docs/mockups/README.md` 术语对照。
效果图：`docs/mockups/v3/01-host-screens.png`、`docs/mockups/v3/02-host-more.png`。

1. `live_host_view_model.cpp` 两平台共用；调度器、驱动卡片、GPU 列表按平台分开。
2. AppKit 窗口：屏幕 / 屏幕排列 / 连接 / 关于四页，配对码对话框，菜单栏图标与「显示屏」子菜单。
3. 命令行与 Windows 版相同：`--connect … --duration`、`--demo`、`--autostart`、`--screenshot <png> --page <name>` 及模拟数据开关。
4. `wifidisplay.app` 应用包：图标、`NSLocalNetworkUsageDescription`、临时签名。

验收：截图与效果图逐项对照；所有状态（未授权、正在重新连接、两台已连接、配对码错误等）都有截图。

## D 联调、打包、CI

1. `tools/fake-display`（macOS）：命令行显示端，走真实发现、配对、握手、收流，用 VideoToolbox 解码，保存 PNG，输出帧率、延迟、丢包。
2. `tools/package-macos.sh`：生成 `build/dist/` 下的 ZIP。
3. ~~`.github/workflows/macos.yml`：构建加单元测试。~~（2026-12-25 移除，改为本机运行 `tools/macos.sh`）
4. README、LICENSES 更新。

验收：`wifidisplay-host --connect` 对两个 `fake-display`（一个加密）推流 20 s，60 帧/秒、无解码错误、PNG 为虚拟屏内容；退出后没有虚拟屏残留，实体屏不变。

## E 界面改为「02 星轨」

规格：`docs/mockups/v4/macos-host.md`（含各画面对应的效果图）；行为见 02 §3.3、§3.4。取代卡片 C 的效果图。

1. 只改 `host-macos/app/` 和 `tests/host-macos/`；共用的视图模型、协议和 Windows 界面不动。
2. 命令行保留，`--page` 为 `screens`、`connect`、`arrange`、`about`（2026-12-25 起为「设置」对话框，见 `docs/07-low-latency-tasks.md` 卡 C）、`settings`；`--expand-more` 等同 `--page settings`；增加 `--scale 2`，截图可与 2 倍效果图直接对照。
3. 原有 15 项界面测试改到新界面，断言不放宽；补充：0 / 1 / 2 / 3 块屏幕的主页、返回放弃未应用的改动、状态更新不冲掉选择、不可连接的设备点不动、「找不到屏幕？」展开、长名称不挤掉按钮。
4. 删除不再使用的 v3 颜色、控件和页面代码。

验收：全部状态的截图与效果图逐项对照；测试全部通过。

## 验收记录

2026-12-23，Opus，macOS 15.7.9 / Intel UHD 630：

| 任务卡 | 结论 | 依据 |
|---|---|---|
| A | 通过 | 288 项测试 0 失败（2 项实机测试另跑）；Windows 语法检查 47 个文件。**待 Windows CI 确认**（MSVC 编译、链接、运行未验证） |
| B | 待复验 | 实机测试曾全部通过；其后改了移除与退出代码，只有双屏增删那一项重跑过，再之后又改了位置存盘 |
| C | 通过（界面已由 E 取代） | 19 张截图与 v3 效果图对照；15 项界面操作测试。权限授予、登录项、通知未实测 |
| D | 待复验 | 修复前的完整推流：两路（一路加密）中位 60 帧/秒，延迟中位 26 ms，解码错误 0，画面正确；当时退出过慢，不通过。修复后 `sigterm`（0.18 s 退出）、`sigkill`、`drop` 通过，`main` 因电脑锁屏抓到壁纸而失败 |
| E | 离屏通过，待桌面实测 | 全部状态的 2 倍截图与「02 星轨」效果图对照；303 项测试 0 失败（2 项实机测试跳过），其中界面 29 项；Windows 语法检查 47 个文件。两轮退回：顶栏被配对页盖住、圆点错位、第三块屏幕看不到、错误文字截断、提交时关闭对话框会崩溃、报错文案指向旧的「更多设置」。电脑锁屏，未验证：红黄绿按钮位置、真实鼠标点击与拖动、悬停与焦点、VoiceOver |
| 签名 | 通过，待升级实测 | 证书签名的新旧两个版本 designated requirement 相同；临时签名和证书签名都能打包并通过校验；303 项测试 0 失败。「屏幕录制」授权能否跨版本保留，要等下次更新才能确认 |

待办：解锁后在桌面上验证 E 的窗口操作；`ControlChannel.CloseFromCallback` 在高负载下偶发失败（测试自身的时序问题）；解锁后重跑 `tools/e2e-macos.sh` 和 `ED_TEST_VDD=1` 实机测试；Apple 芯片、macOS 13/14、真实的 Windows / Android 显示端联调。
