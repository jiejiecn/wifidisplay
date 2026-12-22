# 无线扩展显示器（Extended Display）

把通过网络连接的 Display 设备变成 Windows 的一块扩展显示器：Host 端创建虚拟显示器，用户在系统"显示设置"中设置分辨率与位置，即可把应用窗口跨屏拖动。Host 与 Display 之间只传输视频数据，支持局域网自动发现、6 位码配对与持久重连。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/01-requirements.md](docs/01-requirements.md) | 需求基线与约束 |
| [docs/02-architecture.md](docs/02-architecture.md) | 系统架构、模块接口、技术选型、兼容性方案 |
| [docs/03-protocol.md](docs/03-protocol.md) | 发现、配对认证、控制通道、媒体通道协议规范 |
| [docs/04-development-plan.md](docs/04-development-plan.md) | 里程碑计划、验收标准、风险与对策、仓库与协作规范 |
| [docs/05-m0-tasks.md](docs/05-m0-tasks.md) | M0 技术验证任务清单与退出条件 |

## 一句话方案

- **Host**（Windows 10/11 x64）：第三方 IddCx 虚拟显示驱动（后端可替换）→ 抓帧 → H.264 硬件编码（用户可选 GPU）→ UDP 发送（可选 AES-GCM 加密）。
- **Display**（Windows 7~11 x64、Android 11+ 电视/盒子/投影仪）：UDP 接收 → H.264 硬解（用户可选 GPU）→ 全屏呈现，本地叠加调试 OSD。
- **默认参数**：1080p30 / H.264 CBR 8 Mbps / 单 Host 最多 2 台 Display，每路独立 8 Mbps / 同一子网。
- **许可证**：GPL-3.0-only；仓库暂为 GitHub 私有。
