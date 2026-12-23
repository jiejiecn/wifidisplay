# 05 M0 技术验证任务清单

> 目标：2 周内打通最小闭环并验证第三方虚拟显示驱动路线，退出后即可并行展开 M1。

## 任务

1. **仓库脚手架**
   - Monorepo 目录、CMake Presets、vcpkg manifest、`.clang-format`、GPL-3.0 头注释模板、`LICENSES/`、`docs/protocol.md` 初稿。
   - GitHub Actions：`windows-latest` 构建 + 单测；Android 构建。
2. **common 库**
   - 协议包头 / 消息编解码（单测覆盖畸形包、边界长度、分片重组）、统计结构、日志。
3. **VDD 调研与脚本**
   - 列出候选第三方虚拟显示驱动并核对许可证（须与 GPL 兼容）。
   - 验证 Win10/11 上静默安装、动态加屏/删屏、分辨率切换、查询适配器 LUID；产出一页评估结论。
4. **Capture PoC**
   - DXGI Desktop Duplication 抓虚拟屏，输出 D3D11 纹理 + QPC 时间戳；验证 VDD 是否提供 SwapChain 直取通道。
5. **Encoder PoC**
   - 枚举 GPU 与硬件 MFT，H.264 CBR 1080p30 8 Mbps 编码，输出 Annex-B；支持 IDR 请求与运行时改码率。
6. **Transport PoC**
   - 最小 UDP 分片/重组 + 控制通道 TCP 框架（暂不加密、不配对）。
7. **Win Display PoC**
   - D3D11 + MF/DXVA 解码，全屏呈现，丢包占位；确认 Win7 工具链（VS2019 + Win7 兼容设置）可产出可运行二进制。
8. **测量工具**
   - 端到端延迟（抓帧到呈现）统计、码率/帧率/丢包采集，输出本地报表；定义 M0 验收脚本。
> 进度（2026-12-22）：4~8 按 `docs/02-architecture.md` §3.2 实现；抓帧、消息编码、编解码见 ADR-002、003、007。

9. **ADR-001~005**
   - 驱动选型、抓帧路线、协议帧格式、配对认证流程、许可证策略；评审定稿后进入 M1。

## 退出条件

- 上述 1~8 项在 CI 中通过。
- 测量报告满足：1080p30 H.264 8 Mbps，端到端中位延迟 < 80 ms，硬编硬解 CPU 占用 < 15%，拖窗流畅。
- ADR 定稿。
