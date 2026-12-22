# 03 协议规范

## 1. 发现（mDNS）

- 服务类型：`_virtdisp._tcp`，端口为控制通道 TCP 端口。
- TXT 字段：

| 字段 | 含义 |
|---|---|
| `id` | 设备 UUID |
| `name` | 显示名称 |
| `ver` | 软件版本 |
| `proto` | 协议版本 |
| `state` | `pairing` / `paired` / `busy` |
| `fp` | 长期公钥指纹前 8 字节（十六进制） |

- Win7 与 Android 内置 mDNS 应答/查询实现（common 库）；发现失败时可手动输入 IP。

## 2. 配对与认证

### 2.1 首次配对

1. Display 进入配对模式，屏幕显示 6 位数字码；码 120 秒过期，每次刷新。
2. Host 建立 TCP 连接，发送 `PairHello`（协议版本、Host ID）。
3. Display 返回随机数，双方以 6 位码作为口令执行 **SPAKE2**，确认 `HMAC(K, "confirm")` 一致。
4. 在加密通道内交换长期身份公钥（Ed25519）：Host 保存 Display 公钥与名称，Display 保存 Host 公钥并将其设为唯一 owner。
5. 限速：6 位码只允许在线尝试，每分钟最多 5 次；连续失败锁定并刷新码，避免离线爆破。

### 2.2 后续重连

- Host 通过 mDNS 或缓存 IP 直连 → 双向挑战-应答（长期密钥签名）→ 建立会话；无需再次输入配对码。

### 2.3 独占规则

- Display 已有 owner 时拒绝其他 Host 的配对与连接。
- 解绑：仅在 Display 本地界面操作，确认后重新进入配对模式。

## 3. 控制通道（TCP）

消息采用 Protobuf：

`Hello / PairHello / AuthChallenge / AuthResponse / StartStream(分辨率、fps、码率、加密开关、解码 GPU 建议) / StreamStarted / KeyframeRequest / StatsReport(每 500 ms) / ConfigUpdate / Pause / Resume / Bye`

- 认证后通道可选加密；身份认证始终开启。
- Display 通过 `StatsReport` 上报收包/丢包/抖动/解码排队/渲染帧率，供 Host 做码率自适应（M3）与延迟估算。

## 4. 媒体通道（UDP）

每会话独立 SSRC 与 UDP 端口，包头 24 字节（小端）：

```
offset size  field
0      2     magic = 'V','D'
2      1     version
3      1     type (0=Video, 1=FEC, 2=Config)
4      1     flags (bit0=Keyframe, bit1=LastChunkOfFrame, bit2=Encrypted)
5      1     reserved
6      2     headerLen
8      4     sessionId
12     4     frameId
16     2     chunkIndex
18     2     chunkCount
20     4     sendTimestampUs   // Host 单调时钟微秒
24     N     payload (≤ 1400 字节)
```

- 一帧按 MTU 切分为多个 chunk 连续发送；`LastChunkOfFrame` 标记帧结束。
- 丢包处理：Display 通过控制通道请求关键帧（M1），M3 增加 NACK 补发与 XOR/RS FEC。
- 编码负载：Annex-B H.264 NAL；关键帧为 IDR。

### 4.1 加密（可选，默认关闭）

- AES-128-GCM；12 字节 IV = 4 字节随机 salt + 8 字节包序号；AAD 为包头；密钥由配对/认证阶段 HKDF 派生。
- 开关由 Host 在 `StartStream` 中声明，开启后整条视频流加密。

### 4.2 时间戳与统计

- Host 在抓帧、编码完成、发送时打时间戳；Display 在收齐一帧、解码完成、呈现时打时间戳。
- 端到端延迟通过控制通道 RTT 估算单向偏移后换算；抖动按 RFC 3550 算法计算。

## 5. 端口与防火墙

- 控制通道：TCP（mDNS 公布），动态端口。
- 媒体通道：UDP，动态端口，由 Display 在配对/控制握手中告知；安装程序引导放行防火墙规则。

## 6. 状态机

**Host 会话**：`Idle → Connecting → Authenticating → Streaming → Reconnecting → Idle`

**Display**：`Unpaired → Pairing → Paired(Idle) → Busy(Streaming) → Paired(Idle)`；`Busy` 时拒绝其他 Host。
