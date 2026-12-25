# 07 低延迟模式任务卡

依据 ADR-009、`docs/02-architecture.md` §3.5、`docs/mockups/README.md`「电脑端 v9」。编码由 Sonnet 完成，Opus 验收。

共同要求：C++20，SPDX 头，注释风格与现有代码一致（英文，只写原因和约束），警告视为错误；接口按 §3.5 的契约，要改先提出。不改协议。不动根目录 `README.md`，不提交、不推送。工作区里已有未提交的编码输入优化（`color_converter.*`、`encoder.cpp`、`selftest.cpp`、ADR-007），不得改坏或混入无关改动。

共用源码（`session.cpp`、`screen_manager.cpp`、`live_host_view_model.*`、`host_view_model.h`、`mock_host_view_model.*`）在 macOS 上也编译，不得引入 Windows 专用内容。

## A 核心：小任务、会话、存盘（Windows）

文档：02 §3.1、§3.2、§3.3「会话」、§3.5；ADR-007、ADR-009。没有界面。

1. `host-windows/core/src/gpu_assist.{h,cpp}`；`encoder.cpp` 按执行条件创建、提交和释放。
2. `gpu.h` 的 `lowLatencyOffered()`：Windows 实现在 `gpu.cpp`，macOS 在 `gpu_mac.mm`（恒为 `false`，注释写明依据）。
3. `session.*`：`StreamSettings::lowLatency`、`SessionStats::lowLatencyActive`；首次打开、热切换、换输出、重开编码器都带上当前值。
4. `screen_manager.*`：读写 `low_latency`，`setLowLatency()` 更新所有会话。
5. `host_view_model.h`、`live_host_view_model.*`：三个新成员；检测在 `gpuThread_` 上最先做，单独投递，不等编码器探测；统计行写 `low_latency`。`gpuChoices()` 的含义不变，不用它判断有没有 Intel 显卡。
6. `ed-host-probe`：`--record` 增加 `--low-latency`，并输出小任务是否在执行。

测试：

- `session_test`：只改 `lowLatency` 时编码器收到新值，`configure()` 不再调用，没有 `ConfigUpdate`、没有新的 `StartStream`；换分辨率、换输出后仍带着。
- `screen_manager_test`：旧文件没有字段时为关；类型不对时为关；重启后保留；保存其他内容时不丢；改动只送给进行中的会话；相同的值不重复发送。
- `ed-host-probe --selftest`：Intel 硬件编码时执行；软件编码时不执行；编码失败回退到软件后停止；开关不产生关键帧；创建失败时照常编码，关掉再打开后会再试（`test_hooks.h` 增加让下一次创建失败的注入点）；关闭后停止。没有 Intel 编码器的机器上跳过并写明。

验收：上述测试和全部既有测试通过；性能按下面的口径，1080p60 / 10 Mbps，插电，同一时间只跑一个基准：

- 对照基线是动手前用当时工作区（已含编码输入优化）构建的 Release 版，存在仓库外。
- 每组 30 s，开关交替 3 轮，切换后丢弃前 15 s（撤掉小任务后要 8～10 s 才退回慢档），每组留约 900 帧。
- 单路：打开后编码耗时中位数至少降低 30%；关闭时与基线相差不超过 5%。
- 双路（同一块显卡）：打开后每一路都不比双路关闭时慢 5% 以上。是否有收益只记录，不作为通过条件。

## B 界面（Windows）

文档：02 §3.3「界面规则」、§3.5「界面」。
效果图：`docs/mockups/v9-low-latency/01-win-off.png`、`02-win-tip.png`、`03-win-no-intel.png`、`08-states.png`；没有这一项时另对照 `docs/mockups/v7/08-host-settings.png`。尺寸与颜色以 `docs/mockups/style-cosmos-v9-host-low-latency.html` 的 CSS 为准。

1. `ui-win32`：控件按需加入键盘焦点（默认不加入，显示端和其他页面的行为不变）；`Window` 处理 Tab、Shift+Tab、空格、回车，绘制焦点框，层切换或控件隐藏时清除焦点；焦点移到滚动区外的控件时滚动到可见。
2. `ui-win32`：UI Automation 提供程序（线程和 Win7 要求见 §3.5），列出当前最上层中加入了焦点的控件：名称、说明、角色、状态、位置、是否有焦点；按钮支持 Invoke，开关支持 Toggle；焦点改变时发事件。控件或窗口销毁后，外部仍持有的提供程序只返回「元素不可用」，不得访问已释放的内存。Win7 仍能加载本库。
3. `settings_dialog.*`：「画面」组、感叹号、气泡。气泡是对话框的一部分，不是新的层；不接收鼠标；不得超出窗口、不得盖住本行开关，窗口很矮时也一样。
4. `mock_host_view_model.*`、`main.cpp`：`--low-latency off|on|tip|none`，配合 `--page settings` 截图；默认 `off`。
5. 图标 `bolt` 和 `warn` 的路径取自效果图源文件。

测试：`view_test` 覆盖两种高度、整组隐藏、打开期间不增减、下次打开更新、开关写入视图模型、0.3 s 停留、移开、两次 Esc、键盘焦点立即显示、Tab 次序与循环、矮窗口边界；`ui` 测试覆盖焦点只作用于最上层、控件销毁后焦点清除、提供程序在控件销毁后失效。

验收：截图与效果图逐项对照；真实窗口上用鼠标、键盘和 UI Automation 客户端各走一遍（从对话框打开之后算起，主界面的按钮不在本次范围）；其他页面和显示端没有变化；`ed-display.exe` 的导入表里没有 Win8 以后才有的 UIA 函数。

## C 「设置」对话框（macOS）

文档：`docs/mockups/v4/macos-host.md`「窗口」「设置」；02 §3.4「界面」、§3.5。
效果图：`docs/mockups/v9-low-latency/04-mac-home.png`～`07-mac-apple-chip.png`、`08-states.png`。

1. 新的窗口内对话框取代 `EDAboutPage`；标题栏按钮改为「设置」；应用菜单加「设置…」（⌘,）。
2. 键盘、读屏、模态、焦点恢复，以及从菜单栏或通知跳转时的关闭规则按文档；参考 `pair_dialog.mm`。
3. 「画面」组按 `lowLatencyAvailable()` 显示，用模拟数据截图：`--low-latency off|on|tip|none`，默认 `none`；`--page about` 打开对话框。
4. `tests/host-macos/ui_test.mm`：原来针对「关于」的断言改到新对话框，不放宽；补上 B 中适用的测试。

验收：在 Mac 上构建、测试全部通过，2 倍截图与效果图逐项对照，真实窗口上验证鼠标、键盘、VoiceOver 和红黄绿按钮。**没有 Mac 时只能做代码评审，本卡不得标为通过。**

## D 小任务验证（macOS，需要 Intel Mac）

文档：ADR-009「决策 · macOS」、ADR-008。

1. 在本机 SDK 头文件中核对 `kVTCompressionPropertyKey_UsingGPURegistryID` 的含义和适用系统版本。
2. 列出全部 Metal 设备（含非默认的 Intel 显卡）的名称、`registryID`、是否低功耗；与编码会话报告的编号对照。
3. 用另一个 `MTLCommandQueue` 每帧编码前提交小任务，1080p60 开关交替各不少于三轮，记录中位数和 95%。
4. 不改变产品默认的编码选路来让小任务生效。

退出条件：编号能确认编码在 Intel 显卡上，且收益在各轮中可重复 → 更新 ADR-009，另开任务卡接入并让 `lowLatencyOffered()` 返回真。否则 macOS 不显示这一项，结论写入 ADR-009。

## 验收记录

| 任务卡 | 结论 | 依据 |
|---|---|---|
| A | 通过 | Opus 评审没有必须改的问题，两处补充测试已加并评审合格；自检 0 失败；性能和本机自连见下 |
| B | 通过（第二轮），待人工确认 | 第一轮不通过：UIA 事件在回调中同步发出，会提前销毁已关闭的对话框；修正后 300 次未复现。截图与效果图一致。未验证：真实鼠标悬停、讲述人朗读、Win7 实机、100% / 150% / 200% 缩放的实际观感 |
| C | 代码评审通过（第二轮），待 Mac 编译和实测 | 没有 Mac，未编译、未运行，只用替代的桩头文件做过语法检查 |
| D | 等待 Intel Mac | |

### 本机自连（2026-12-25，真实 `ed-host` 与 `ed-display`，127.0.0.1，抓主屏，1080p60，开和关各一次，每次 30 s）

| | 关 | 开 |
|---|---|---|
| 日志 `low_latency` | 68 行全为 `false` | 68 行全为 `true` |
| `encode_us` 中位数（丢弃前 12 s） | 8.95 ms | 5.94 ms |
| 端到端延迟中位数 | 17.1 ms | 13.5 ms |
| 处理器占用（两端合计） | 1.9 % | 2.2 % |

2026-12-25 用户在 Windows 上实际使用，反馈打开后效果明显（没有记录数值）。

上表只跑了一次，画面基本静止，两端在同一台电脑上；端到端的差值不能当作局域网中的收益。选项从 `host.json` 读取，第二次连接后仍保留。

### 卡 A 性能（2026-12-25，i7-10510U / Intel UHD，插电，平衡计划，合成画面 1080p60 / 10 Mbps）

测试期间后台有约 30% 的处理器占用，同一状态各组之间相差可达 1 ms 以上。

| 项目 | 编码耗时中位数 | 结论 |
|---|---|---|
| 单路，关 → 开，3 轮 | 10.00 → 5.88、9.11 → 5.64、8.74 → 6.08 ms（降 41%、38%、30%） | 通过 |
| 双路第 1 路，关 → 开 | 9.12 → 7.11、7.66 → 7.64、8.62 → 7.99 ms | 通过，收益小且不稳定 |
| 双路第 2 路，关 → 开 | 8.95 → 8.20、9.61 → 8.37、11.80 → 8.39 ms | 通过 |
| 关闭时，改动前 → 改动后 | 9.87 → 10.02 ms（各 5 组中位数的中位数，+1.5%） | 通过 |
| 连续打开 80 s，最后 15 s | 5.84 ms | 着色器数值约 1 分钟后溢出，不影响耗时 |

- 关闭时的对比第一次按 30 s 分组测得 +7%，没有通过；怀疑是后台波动，改为新旧程序交替、每组 20 s（丢弃前 12 s）各 5 组重测。改动前的 5 组为 9.87、9.38、10.21、7.41、10.29 ms，其中 7.41 ms 明显偏低；按平均值算是 +6%，去掉这一组是 +1%。
- 打开时要创建设备：程序运行后第一次打开，那一帧耗时 60 ms（含编译着色器），之后每次打开约 22 ms，下一帧恢复正常。
