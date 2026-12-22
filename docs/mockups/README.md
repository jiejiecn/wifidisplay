# UI 效果图（docs/mockups）

三种风格的 Host / Display 客户端效果图，均适配 Windows Fluent 视觉语言，简约、带科技感。每张图包含 4 个界面：

| 编号 | 界面 | 说明 |
|---|---|---|
| 01 | Host · 核心配置界面 | 已配对 Display 列表、每路分辨率/帧率/码率/编码器/编码 GPU/视频加密、显示布局示意 |
| 02 | Host · 运行时界面 | 2 路连接实时监控：延迟、抖动、带宽、丢包、帧率、编码/解码信息、事件日志 |
| 03 | Display · 核心配置与配对界面 | 本机信息、已配对 Host（永久信任/解除绑定）、显示与运行设置、6 位配对码 |
| 04 | Display · 运行时界面 | 全屏呈现 + 调试 OSD（端到端延迟分段、抖动、带宽、帧率、丢包、趋势曲线） |

## 三种风格

| 风格 | 名称 | 关键词 | 源文件 | 效果图 |
|---|---|---|---|---|
| A | Fluent Dark | Windows 11 深色 Mica、蓝色强调 `#60CDFF`、圆角卡片 | [style-a-fluent-dark.html](style-a-fluent-dark.html) | [style-a-fluent-dark.png](style-a-fluent-dark.png) |
| B | Neon HUD | 碳黑底、量子青 `#2DE2E6` 霓虹、网格、等宽数据、直角边框 | [style-b-neon-hud.html](style-b-neon-hud.html) | [style-b-neon-hud.png](style-b-neon-hud.png) |
| C | Fluent Light | Windows 11 浅色、白卡片、细分割线、`#0F6CBD` 强调 | [style-c-fluent-light.html](style-c-fluent-light.html) | [style-c-fluent-light.png](style-c-fluent-light.png) |
| **C v2** | **Fluent Light · 简洁版（选定方向）** | 在 C 基础上进一步精简：面向普通用户，界面只用「屏幕 / 连接 / 配对 / 延迟 / 网速 / 帧」等日常用语，编码器、GPU、加密、端口等高级项收进「更多设置」 | [style-c-fluent-light-v2.html](style-c-fluent-light-v2.html) | [style-c-fluent-light-v2.png](style-c-fluent-light-v2.png) |

### 术语简化对照（C v2 采用）

| 原界面用词 | C v2 用词 |
|---|---|
| Host / Display | 电脑端 / 显示端 |
| 虚拟显示器 2/2 | 2 台屏幕已连接 |
| 码率 Mbps | 占用网速（滑块两端：更省网速 ↔ 更清晰） |
| 帧率 30 fps | 流畅度 30 帧/秒 |
| 编码器 / 编码 GPU / 视频加密 | 收进卡片底部「更多设置」 |
| 端到端延迟 / 抖动 / 丢包率 | 画面延迟 / 网络波动 / 画面丢失 |
| 调试 OSD | 在画面角落显示调试信息 |
| 永久信任 / 解除绑定 | 已记住 / 取消配对 |
| 无人值守 | 自动连接 |
| 解码 GPU | 使用显卡 |
| 正在发现同子网设备… | 正在查找附近的屏幕… |
| 添加 Display | 添加屏幕 |

## 重新生成 PNG

HTML 为自包含单文件（无外部资源），修改后可用 Edge 无头模式重新截图：

```bash
msedge --headless=new --disable-gpu --hide-scrollbars --force-device-scale-factor=1 \
  --window-size=2680,1870 \
  --screenshot="docs/mockups/style-a-fluent-dark.png" \
  "file:///<repo>/docs/mockups/style-a-fluent-dark.html"
```

## 验收对照要点（Opus 验收时逐条核对）

- 需求对应：8 Mbps / 30 fps 默认值、H.264、单 Host 最多 2 台 Display、每路独立码率、编码/解码 GPU 可选、加密默认关闭、6 位配对码、永久信任与独占提示、开机自启/无人值守开关、调试 OSD 由 Display 叠加。
- 视觉：与选定风格的色彩、圆角、字体、间距、组件状态（已连接/未连接/开关/滑块/禁用）一致；文案无错漏、无占位符。
