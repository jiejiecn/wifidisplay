# UI 效果图（docs/mockups）

当前参考：Windows 电脑端见 [v7/](v7/)、显示端见 [v6/](v6/)（均为「星轨」），macOS 电脑端见 [v4/macos-host.md](v4/macos-host.md)（也是「星轨」），Android 见 [android/](android/)。早期 A/B/C 方案归档在 [archive/](archive/)，[v3/](v3/)（浅色紧凑版）与 v5 已被取代，[v4/](v4/) 为后续视觉探索。仓库保留原型源文件和单张预览；本地导出的 ZIP 放在 `dist/mockups/`，不纳入版本控制。

三种风格的 Host / Display 客户端效果图，均适配 Windows Fluent 视觉语言，简约、带科技感。每张图包含 4 个界面：

| 编号 | 界面 | 说明 |
|---|---|---|
| 01 | Host · 核心配置界面 | 已配对 Display 列表、每路分辨率/帧率/码率/编码器/编码 GPU/视频加密、显示布局示意 |
| 02 | Host · 运行时界面 | 2 路连接实时监控。**C v2 已取消此界面**（2026-12-22）：统计只在 Display 的调试信息中显示；A/B/C 旧图保留原样仅供参考 |
| 03 | Display · 核心配置与配对界面 | 本机信息、已配对 Host（永久信任/解除绑定）、显示与运行设置、6 位配对码 |
| 04 | Display · 运行时界面 | 全屏呈现 + 调试 OSD（端到端延迟分段、抖动、带宽、帧率、丢包、趋势曲线） |

## 三种风格

| 风格 | 名称 | 关键词 | 源文件 | 效果图 |
|---|---|---|---|---|
| A | Fluent Dark | Windows 11 深色 Mica、蓝色强调 `#60CDFF`、圆角卡片 | [style-a-fluent-dark.html](archive/style-a-fluent-dark.html) | [style-a-fluent-dark.png](archive/style-a-fluent-dark.png) |
| B | Neon HUD | 碳黑底、量子青 `#2DE2E6` 霓虹、网格、等宽数据、直角边框 | [style-b-neon-hud.html](archive/style-b-neon-hud.html) | [style-b-neon-hud.png](archive/style-b-neon-hud.png) |
| C | Fluent Light | Windows 11 浅色、白卡片、细分割线、`#0F6CBD` 强调 | [style-c-fluent-light.html](archive/style-c-fluent-light.html) | [style-c-fluent-light.png](archive/style-c-fluent-light.png) |
| C v3 | Fluent Light · 紧凑版（已被星轨取代） | 沿用 C v2 的配色与文案，窗口宽高各缩小 30%：1280×800 → **896×560**（16:10 不变）；字号不随之等比缩小（最小 10.5px），靠重排布局节省空间 | [style-c-fluent-light-v3.html](style-c-fluent-light-v3.html) | [style-c-fluent-light-v3.png](style-c-fluent-light-v3.png) |
| C v2 | Fluent Light · 简洁版（文案与配色来源） | 在 C 基础上进一步精简：面向普通用户，界面只用「屏幕 / 连接 / 配对 / 延迟 / 网速 / 帧」等日常用语，编码器、GPU、加密、端口等高级项收进「更多设置」 | [style-c-fluent-light-v2.html](style-c-fluent-light-v2.html) | [style-c-fluent-light-v2.png](style-c-fluent-light-v2.png) |

### 术语简化对照（C v2 采用）

| 原界面用词 | C v2 用词 |
|---|---|
| Host / Display | 电脑端 / 显示端 |
| 虚拟显示器 2/2 | 2 台屏幕已连接 |
| 码率 Mbps | 占用网速（滑块两端：更省网速 ↔ 更清晰） |
| 帧率 60 fps | 流畅度 60 帧/秒（可选 30 / 60 / 75） |
| 编码器 / 编码 GPU / 视频加密 | 收进卡片底部「更多设置」，项名为「编码器」「使用显卡」「视频加密」 |
| NVENC / QSV / AMF / MFT / OpenH264 | NVIDIA 硬件编码 / Intel 硬件编码 / AMD 硬件编码 / 系统硬件编码 / 软件编码 |
| 硬解 / 软解 | 「解码器」：硬件解码 / 软件解码 |
| 端到端延迟 / 抖动 / 丢包率 | 画面延迟 / 网络波动 / 画面丢失 |
| 调试 OSD | 在画面角落显示调试信息 |
| 永久信任 / 解除绑定 | 已记住 / 取消配对 |
| 无人值守 | 自动连接 |
| 解码 GPU | 使用显卡 |
| 正在发现同子网设备… | 正在查找附近的屏幕… |
| 添加 Display | 添加屏幕 |

电脑端没有导航栏：主界面进入「添加屏幕」「调整屏幕位置」两页和「设置」、单个屏幕两个对话框。逐屏验收参考图：电脑端看 [v7/](v7/)，显示端看 [v6/](v6/)，全屏显示的画面内容看 [v2/04](v2/04-display-fullscreen.png)、叠加层配色看 v6/06。

### C v3 相对 v2 的交互调整（2026-12-22）

- 电脑端侧栏去掉品牌区（标题栏已有名称）。
- 屏幕卡片的「连接 / 断开连接」「更多设置」移到标题行右侧，去掉底部按钮行与右下角提示。
- 「应用更改」只在有未应用的改动时出现，应用后或改回原值后消失。
- 「占用网速」的数值移到标签行右侧，「更省网速 / 更清晰」放在滑块两端。
- 展开「更多设置」放不下时，页面可以滚动。
- 显示端已配对电脑的副标题只留「上次连接 …」（v5 起显示在主界面底部条）。
- 画面以窗口方式显示且可用宽度小于 1100 px 时，调试信息用 316 px 宽的紧凑样式（没有曲线）；更宽或全屏时用 v2 的 392 px 样式。
- 调试信息在画面左上角，底色为 68% 白、无阴影，格子为 35% 白，文字加深以便在深浅画面上都能看清；标题为「调试信息 · <电脑名>」，显示时左上角的「<电脑> · 已连接」不再单独出现（2026-12-22）。
- 「屏幕」页不再有「屏幕排列」卡片；「更多设置」不再有「断开后保留屏幕」（2026-12-22）。
- 两端窗口固定为 896×560，不能改大小或最大化，标题栏没有最大化按钮；效果图未重绘（2026-12-23）。
- 显示端「显示设置」在「全屏显示」下面增加一行开关「垂直同步 · 防止画面撕裂，延迟会略有增加」；效果图未重绘（2026-12-23）。已被 v5 取代：该开关在「设置」对话框的「画面」组。
- 两端增加系统栏图标：点「关闭」隐藏到系统栏，右键为系统原生菜单（电脑端带「显示屏」子菜单，可快速连接）；无效果图，规则见 02-architecture §3.3（2026-12-23）。

### 显示端 v6：星轨（当前基准（2026-12-23））

总览 [style-cosmos-v6-display.png](style-cosmos-v6-display.png)，源文件 [style-cosmos-v6-display.html](style-cosmos-v6-display.html)（尺寸与颜色以其 CSS 为准），单张见 [v6/](v6/)（896×560，1:1）：[01 配对](v6/01-display-pairing.png)、[02 等待连接](v6/02-display-waiting.png)、[03 已连接](v6/03-display-connected.png)、[04 设置](v6/04-display-settings.png)、[05 取消配对](v6/05-display-unpair.png)、[06 画面叠加层](v6/06-display-runtime.png)。源自用户选定的 v4/cosmos-display.png 与 v4/flows/cosmos-03/05/07/08。电脑端见下面的 v7。

与 v5 的差异：

- 深色背景贯通整个窗口；标题栏高 56、无底色和分割线，24 px 图标加「无线扩展屏」（任务栏标题不变）。
- 左侧插图，右栏依次为设备名与状态（「设置」按钮在右）、内容（左对齐、垂直居中）、已配对电脑；不再有卡片。
- 顶部胶囊与「已联网」合并为一行状态：已连接 / 等待连接 / 未联网 / 无法连接。
- 配对码为大号数字（无格子）；「换一个码」改为「换一组数字」；倒计时写作「118 秒后更换 · 已试 0 / 5 次」。
- 对话框、下拉列表和画面上的叠加层改为深色。效果图 07 的「退出全屏 / 断开」按钮未做。

插图 `ui-win32/res/orbit.png`（968×1000，透明底，两端共用）的重新导出：打开源文件的 `#art`，2 倍缩放、透明背景截图：

```bash
msedge --headless=new --disable-gpu --hide-scrollbars --force-device-scale-factor=2 \
  --default-background-color=00000000 --window-size=484,500 \
  --screenshot="<repo>/ui-win32/res/orbit.png" \
  "file:///<repo>/docs/mockups/style-cosmos-v6-display.html#art"
```

### 电脑端 v7：星轨（当前基准）

总览 [style-cosmos-v7-host.png](style-cosmos-v7-host.png)，源文件 [style-cosmos-v7-host.html](style-cosmos-v7-host.html)（尺寸与颜色以其 CSS 为准），单张见 [v7/](v7/)（896×560，1:1）：[01 我的屏幕](v7/01-host-screens.png)、[02 组件提示与出错](v7/02-host-driver.png)、[03 还没有屏幕](v7/03-host-empty.png)、[04 单个屏幕的设置](v7/04-host-screen.png)、[05 添加屏幕](v7/05-host-connect.png)、[06 配对码](v7/06-host-pair.png)、[07 调整屏幕位置](v7/07-host-arrange.png)、[08 设置](v7/08-host-settings.png)。

与 v3 的差异：

- 背景、标题栏和左侧插图同显示端；去掉侧栏。
- 主界面右栏顶部是本机名称、连接状态和「设置」；每台屏幕一行，设置卡片改为「单个屏幕的设置」对话框，改动只在点「应用更改」时保存。
- 「屏幕排列」改为「调整屏幕位置」（插图下方进入），「连接」改为「添加屏幕」（雷达插图），「关于」并入「设置」对话框。

「添加屏幕」的雷达分三层（各 864×864，透明底）：源文件的 `#radar-base` → `host-windows/res/radar.png`，`#radar-sweep` → `radar-sweep.png`，`#radar-top` → `radar-top.png`；`#radar` 是合成后的整张（`05` 的静止画面）。重新导出（三个锚点各一次）：2 倍缩放、透明背景截图：

```bash
msedge --headless=new --disable-gpu --hide-scrollbars --force-device-scale-factor=2 \
  --default-background-color=00000000 --window-size=432,432 \
  --screenshot="<repo>/host-windows/res/radar.png" \
  "file:///<repo>/docs/mockups/style-cosmos-v7-host.html#radar-base"
```

动画：扫描层绕圆心顺时针匀速旋转，4.5 秒一圈；亮边扫过光点时该处亮起，随后 60°（0.75 秒）内淡出。静止画面是第一帧；窗口隐藏或最小化、有对话框时暂停，Windows 关闭动画时停在静止画面。

### 电脑端 v8：在线屏幕提示（2026-12-24，叠加在 v7 上）

总览 [style-cosmos-v8-host-online.png](style-cosmos-v8-host-online.png)，源文件 [style-cosmos-v8-host-online.html](style-cosmos-v8-host-online.html)，单张见 [v8-online/](v8-online/)：[01 在线的屏幕排到最上面](v8-online/01-online.png)、[02 三台](v8-online/02-mixed.png)、[03 都不在线](v8-online/03-offline.png)、[04 状态对照](v8-online/04-states.png)。规则见 02-architecture §3.3「在线屏幕提示」。

- 只取代 v7/01、02 中屏幕行的样式和顺序，其余仍以 v7 为准；v7 未重绘（其中未连接的「连接」应为描边按钮）。
- 高亮底：比右栏左右各宽 14、圆角 18，横向渐变 `#54f4d4` 14% → 5%，描边 `#54f4d4` 35%；上下各留 4，两张相邻时间隔 8（源文件里是 4，以本文为准）。高亮行与相邻行之间没有分割线。
- 空心圆点外径 9、线宽 1.8；扩散环从 9 放大到 2.4 倍，不透明度 80% → 0。
- macOS 的尺寸见 [v4/macos-host.md](v4/macos-host.md)「在线屏幕提示」。

### 电脑端 v9：低延迟模式（当前基准，2026-12-25 用户确认；叠加在 v7 / v8 上）

总览 [style-cosmos-v9-host-low-latency.png](style-cosmos-v9-host-low-latency.png)，源文件 [style-cosmos-v9-host-low-latency.html](style-cosmos-v9-host-low-latency.html)（尺寸与颜色以其 CSS 为准），单张见 [v9-low-latency/](v9-low-latency/)：[01 Windows 设置](v9-low-latency/01-win-off.png)、[02 Windows 气泡](v9-low-latency/02-win-tip.png)、[03 Windows 没有 Intel 显卡](v9-low-latency/03-win-no-intel.png)、[04 macOS 主页](v9-low-latency/04-mac-home.png)、[05 macOS 设置（Intel 机型）](v9-low-latency/05-mac-off.png)、[06 macOS 气泡](v9-low-latency/06-mac-tip.png)、[07 macOS Apple 芯片](v9-low-latency/07-mac-apple-chip.png)、[08 图标状态与显示规则](v9-low-latency/08-states.png)。

- 全局开关「低延迟模式 · 画面延迟更低，可能更耗电」，默认关闭，修改后立即生效、不用重新连接，适用于所有符合条件的投屏：只有实际用 Intel 显卡硬件编码的那一路起作用，用其他显卡或软件编码时不起作用。两端都在「设置」对话框新增的「画面」组。
- macOS 改用与 Windows 相同的「设置」对话框（内容、尺寸、交互一致，只有开机启动的说明文字不同）：标题栏右侧的「关于」换成「设置」按钮，原「关于」页取消，内容并入对话框；应用菜单增加「设置…」（⌘,）。左上角红黄绿按钮是系统原生控件，不随遮罩变暗。单个屏幕的「画面设置」仍是整页，不在这次范围内。
- 启动时检测显卡：有 Intel 显卡才出现；没有时整行连同「画面」组标题不出现，布局与 v7/08 相同。Apple 芯片的 Mac 没有 Intel 显卡，不出现。Intel 芯片的 Mac 实测没有收益（2026-12-25，ADR-009），也不出现，界面同 07；05、06 只用模拟数据截图。检测完成前按没有处理；对话框打开期间不增减这一项，下次打开时更新。
- 感叹号图标 14×14，紧跟在名称后面，可点范围 22×22。鼠标停留 0.3 秒或键盘选中时出现气泡，移开、失去焦点或按 Esc 后消失；气泡出现时第一次按 Esc 只关气泡，再按才关对话框。读屏读出气泡全文。
- 气泡标题「专门针对 Intel 显卡」，正文「使用 Intel 显卡编码时，画面延迟更低。用其他显卡或软件编码时不起作用。」。放在图标右侧，宽 250，不得超出窗口或盖住本行开关。
- 对话框高 424；没有这一项时为 344。
- 行为、键盘和读屏规则见 02-architecture §3.5。

### 显示端 v5：简化主界面（2026-12-23，界面样式已被 v6 取代）

总览 [style-c-fluent-light-v5-display.png](style-c-fluent-light-v5-display.png)，源文件 [style-c-fluent-light-v5-display.html](style-c-fluent-light-v5-display.html)，单张见 [v5/](v5/)（01～04）。主界面与设置的内容划分沿用至 v6。

- 主界面只有配对和状态：顶部是设备名、连接状态和「设置」；中间是配对码、等待连接或已连接；配对后底部显示已配对的电脑和「取消配对」。
- 原「显示设置」的 8 项全部移入「设置」对话框，分「画面」「启动与连接」两组，修改后立即生效；版本号也移到对话框底部。
- 窗口化画面右下角提示改为「按 Esc 返回主界面」，v3/04 效果图未重绘。

## 程序 Logo 与图标（0.2.3 起，「星轨」）

- 用户选定 [v4/identity/cosmos/](v4/identity/cosmos/)；总览 [brand-preview.png](v4/identity/cosmos/brand-preview.png)，标题栏与任务栏的用法 [desktop-preview.png](v4/identity/cosmos/desktop-preview.png)。Windows 两端界面均已换成「星轨」（显示端 v6、电脑端 v7）；macOS 电脑端也是「星轨」界面（2026-12-23）。
- 程序文件、任务栏、窗口图标：电脑端用 `computer.ico`，显示端用 `display.ico`，组件安装程序用 `app.ico`。
- 标题栏 Logo：两端均为 24×24，与各自的程序图标相同，取代蓝底「屏」字。「设置」对话框「关于」的大 Logo 用 `computer.ico`。

## 重新生成 PNG

HTML 为自包含单文件（无外部资源），修改后可用 Edge 无头模式重新截图：

```bash
msedge --headless=new --disable-gpu --hide-scrollbars --force-device-scale-factor=1 \
  --window-size=2680,1870 \
  --screenshot="docs/mockups/archive/style-a-fluent-dark.png" \
  "file:///<repo>/docs/mockups/archive/style-a-fluent-dark.html"
```

## 验收对照要点（Opus 验收时逐条核对）

- 需求对应：10 Mbps / 60 fps 默认值、H.264、单 Host 最多 2 台 Display、每路独立码率、编码/解码 GPU 可选、加密默认关闭、6 位配对码、永久信任与独占提示、开机自启/无人值守开关、调试 OSD 由 Display 叠加。
- 视觉：与选定风格的色彩、圆角、字体、间距、组件状态（已连接/未连接/开关/滑块/禁用）一致；文案无错漏、无占位符。
