# 01 需求基线与约束

## 1. 功能需求

| 编号 | 需求 | 说明 |
|---|---|---|
| R1 | Host 将 Display 作为 Windows 扩展显示器 | 在"显示设置"中可设定分辨率、缩放、扩展屏位置；窗口可跨屏拖动 |
| R2 | Host 与 Display 通过 Wi-Fi / LAN 连接 | 必须处于同一子网；点对点带宽要求 20 Mbps 以上 |
| R3 | 仅发送视频数据 | 不做音频、不做键鼠/触摸输入回传 |
| R4 | 默认视频参数 | 8 Mbps / 30 FPS；分辨率、码率、帧率允许用户设定 |
| R5 | 局域网互相发现 | 支持自动发现，并保留手动输入 IP 作为兜底 |
| R6 | 配对与持久连接 | 6 位数字码配对；配对后永久信任，下次由 Host 直接发起连接，无需再次确认 |
| R7 | 多 Display | 一台 Host 可同时连接多台 Display，最多 2 台；每路默认独立 8 Mbps |
| R8 | 多 GPU | 多 GPU 主机上由用户指定编码 GPU（Host）与解码 GPU（Display） |
| R9 | 加密可选 | 视频流加密默认关闭，可开启；控制通道始终做身份认证 |
| R10 | 无人值守 | 支持开机自启动、无人值守运行、断线自动重连 |
| R11 | 性能监控 | 集成延迟、抖动、带宽、帧率等数据后台记录；调试模式下 OSD 在扩展屏上由 Display 本地叠加显示 |
| R12 | 独占使用 | 一台 Display 配对后永久信任该 Host；一旦被某 Host 连接使用，不能再同时与其他 Host 建立连接 |

## 2. 平台与兼容性

| 角色 | 平台 | 备注 |
|---|---|---|
| Host | Windows 10 / 11 x64 | 不支持 ARM64 Windows；Win7 不做 Host |
| Display（桌面） | Windows 7 SP1 ~ 11 x64 | 不支持 ARM64 Windows |
| Display（移动/大屏） | Android 11+ | 主要面向电视、电视盒子、投影仪 |

## 3. 技术约束与决策

| 项目 | 决策 |
|---|---|
| 虚拟显示驱动 | 先用第三方 IddCx 类虚拟显示驱动实现功能，抽象后端接口，后续可替换为自研驱动 |
| 编码格式 | v1 仅 H.264（Win7 与 Android 兼容性最好） |
| 抓帧 | Win10/11 优先 IddCx SwapChain 直接取帧，DXGI Desktop Duplication 作为备选 |
| 传输 | 媒体走 UDP（分片、序列号、关键帧请求、后续加 FEC）；控制/统计走 TCP |
| 发现 | mDNS / DNS-SD（`_virtdisp._tcp`），Win7 与 Android 内置应答器；保留手动 IP |
| 配对安全 | 6 位码 + SPAKE2 在线口令认证 + 限速；长期身份密钥 Ed25519 |
| 加密 | 视频流 AES-128-GCM 可选，默认关闭 |
| 开发优先级 | 性能优先；先完成 Windows 平台全部功能，再做 Android，最后做 Win7 适配 |
| 许可证 | GPL-3.0-only；第三方组件须与 GPL 兼容并登记在 `LICENSES/` |
| 仓库 | GitHub 私有 Monorepo |
| 团队 | 全部为 AI Agent，接口契约先行、测试先行 |

## 4. 非目标（v1 不做）

- 音频传输、输入回传（键鼠/触摸）
- ARM 版 Windows
- Win7 作为 Host
- HEVC / AV1 编码（保留扩展位）
- 跨子网 / 公网穿透
- 多 Host 共享同一 Display
