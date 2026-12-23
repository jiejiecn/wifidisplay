# ADR-006 Windows 客户端 UI 技术：Win32 + Direct2D 自绘

- 状态：已接受（2026-12-22）
- 相关：`docs/02-architecture.md` §1/§2，效果图基准 `docs/mockups/style-c-fluent-light-v3.png`（2026-12-22 起为紧凑版 896×560，此前为 v2 1280×800）；显示端的配对与设置界面自 2026-12-23 起以 `docs/mockups/style-c-fluent-light-v5-display.png` 为准

## 背景

Host（Win10/11）与 Windows Display（Win7 SP1~11）都需要图形界面，视觉基准为 Fluent Light 紧凑版（v3，配色与文案沿用 v2）。
Display 必须在 Win7 SP1 运行，排除 WinUI 3 / WebView2；Qt 依赖重且 Win7 需停留在 Qt 5.15。

## 决策

- Host 与 Windows Display 共用自研轻量 UI 库 `ui-win32/`：Win32 窗口 + **Direct2D 1.0**（`ID2D1Factory`、`ID2D1HwndRenderTarget`）+ **DirectWrite 1.0**，不使用 Win8+ 才有的 API（D2D 1.1 DeviceContext、`IDWriteFontFallback` 等），保证 Win7 SP1 可运行。
- 字体：中文用 `Microsoft YaHei UI`，拉丁字符用 `Segoe UI`（与效果图字体栈一致，二者 Win7 起自带），数字等宽处用 `Consolas`。
- 浮层：对话框和下拉列表是窗口内可叠放的层，只有最上层接收输入。
- 控件：卡片、按钮（主/次/文字/危险）、开关、滑块、下拉、侧边导航、状态胶囊、指标卡、趋势线、进度环、配对码格子。设计 Token 取自 v2/v3 效果图 CSS（`--accent:#0f6cbd` 等）。
- DPI：Win10 使用 Per-Monitor V2（运行时动态加载 API），Win7 退化为 System DPI；所有布局以 96 DPI 逻辑像素编写后按 DPI 缩放。
- 两端主窗口固定 896×560（逻辑像素），不能改大小或最大化，标题栏只有最小化和关闭（2026-12-23）。
- 每个应用支持离屏截图：`--screenshot <out.png> --page <name>`，通过 WIC 位图渲染目标输出窗口默认尺寸 896×560 的 PNG，用于 Opus 对照效果图验收与 CI 回归。
- 界面文案遵循 `docs/mockups/README.md` 的「术语简化对照」：面向普通用户，不出现 Host/Display、码率、GPU、OSD、SPAKE2 等技术词；高级选项收进「更多设置」。例外：高级选项「编码器」（电脑端「更多设置」）与「解码器」（显示端「设置」对话框）按用户要求直接使用原词，选项文案见 `docs/02-architecture.md` §3.1。

## 后果

- 零第三方 UI 依赖，静态 CRT 单文件分发，Win7~11 一致外观。
- 需要自研控件与布局，前期工作量中等；无障碍与 IME 支持需后续补充（设备名称输入框将使用原生 EDIT 子窗口）。
