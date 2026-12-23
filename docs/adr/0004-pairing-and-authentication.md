# ADR-004 配对、认证与加密

- 状态：采纳（2026-12-22）；其中「SPAKE2 → CPace」改动了需求基线的算法名，已同步 `docs/01-requirements.md`
- 相关：R6、R9、R12，`docs/03-protocol.md` §2、§3.1、§4.1

## 决策

| 项目 | 选择 | 理由 |
|---|---|---|
| 6 位码口令认证 | **CPace**（`CPACE-X25519-SHA512`，draft-irtf-cfrg-cpace-14，initiator-responder 模式） | CFRG 选定的平衡型 PAKE；与 SPAKE2 同样只允许在线猜测。只需 X25519 + Elligator2 + SHA-512，不需要点加；草案附测试向量，可逐项核对 |
| 密码库 | **Monocypher 4.0.2**（BSD-2-Clause / CC0，单文件，`third_party/monocypher`） | 无依赖，Win7 可用，Android 可经 JNI 共用；避免为几个函数引入 OpenSSL |
| 长期身份 | Ed25519（SHA-512，标准 Ed25519） | 与需求一致 |
| 前向保密 | 每次连接临时 X25519，双方对握手记录签名 | 长期密钥泄露不影响以往会话 |
| 控制通道 | 认证后一律加密（XChaCha20-Poly1305，Monocypher） | 只认证不加密会让 TCP 被中途接管；控制消息很少，成本可忽略，不给用户选项 |
| 视频 | AES-128-GCM，可选，默认关闭（R9 不变） | Windows 用 CNG（BCrypt），Android 用系统实现，均有硬件加速 |
| 私钥与信任存储 | `identity.json` 中私钥经 DPAPI（当前用户）加密 | Win7 起可用；复制文件到别的电脑无效 |

## 安全边界

- 6 位码每次显示有效 120 s；一个码最多 5 次尝试，用完即换码并锁定 60 s。只有配对界面打开时才可尝试。
- 视频加密关闭时，同网段的人可以看到、也可能伪造视频包；界面在开关旁说明。
- 控制信道的 `Hello`（设备名、公钥）是明文；不含敏感内容。
- 不防御已登录同一 Windows 账户的恶意程序。

## 放弃的方案

- SPAKE2：需要额外的椭圆曲线点加和两个约定常量点，Monocypher 与 CNG 都不直接提供。
- TLS + PSK：引入 OpenSSL，且 6 位码做 PSK 可被离线爆破。
