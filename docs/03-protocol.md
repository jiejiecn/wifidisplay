# 03 协议规范

## 1. 发现（mDNS）

- 服务类型 `_virtdisp._tcp.local`，端口为控制通道 TCP 端口。**Display 应答，Host 查询**。
- 实例名为设备名（UTF-8，最长 63 字节，按字符截断）；与同网段重名时追加 ` (2)`、` (3)`…。
- TXT 字段（未知字段忽略）：

| 字段 | 含义 |
|---|---|
| `id` | 设备 UUID |
| `name` | 显示名称 |
| `ver` | 软件版本 |
| `proto` | 协议版本 |
| `state` | `pairing`（未配对，正在显示配对码）/ `paired` / `busy` |
| `fp` | 长期公钥的前 8 字节（十六进制小写） |
| `auto` | `1` 允许已配对的电脑自动连接，`0` 只接受用户手动发起的连接 |

- Display：绑定 UDP 5353（`SO_REUSEADDR`），加入每个 IPv4 网卡的 224.0.0.251；启动时及 `state`、地址变化时主动通告 2 次（间隔 1 s），退出时发 TTL 0 告别。应答含 PTR、SRV、TXT、A，A 只给收到查询的那块网卡的地址。TTL：PTR/TXT 120 s，SRV/A 120 s。
- Host：在每个 IPv4 网卡上用**临时端口**发查询（RFC 6762 §6.7 legacy unicast，应答单播返回查询端口，沿用查询 ID），不占用 5353。打开「添加屏幕」页、正在重连，或（有系统栏图标时）有受信任的显示端未连接时：立即、1 s、3 s，之后每 5 s 一次；其余时间不查询。15 s 没有应答的条目移除。
- Display 还会把变化和告别单播给最近 15 s 内查询过的地址（Host 不监听 5353，收不到组播通告）；被防火墙挡住时退化为 Host 的轮询（变化最迟 5 s、消失最迟 15 s）。
- 防火墙：Display 需放行入站 UDP 5353 与控制端口 TCP（仅本地子网）；Host 不需要入站规则。
- 查到的地址按 `id` 更新已保存屏幕的地址，因此显示端换了 IP 也能重连。
- 发现只用于找地址，**不作为信任依据**；身份以 §2 的握手为准。
- 发现失败时可手动输入 IP。

## 2. 配对与认证

算法选择见 ADR-004。`lp(x)` = 4 字节小端长度 + x。

### 2.1 握手（每次连接）

```
Host                                   Display
 Hello{id,name,identity_key,ephemeral_key}  ─▶
                          ◀─  Hello{…,pair_state,auto_connect}
 [仅配对] PairStart{ya}  ─▶
                          ◀─  PairReply{yb,error}
 [仅配对] PairConfirm{tag} ─▶
                          ◀─  PairResult{tag,error}
 AuthRequest{signature}   ─▶
                          ◀─  AuthResult{signature,error}
 ——— 此后双向所有帧均加密（§3.1）———
```

- `T = SHA-512(lp("ExtendedDisplay-HS-v2") || lp(Host Hello 帧体) || lp(Display Hello 帧体))`，帧体取线上原始字节。
- `dh = X25519(临时私钥, 对方临时公钥)`；结果全零则断开。
- 签名：Host 对 `"ED host auth" || T`，Display 对 `"ED display auth" || T`，用 Ed25519 身份密钥。
- `PRK = HKDF-SHA512-Extract(salt = T, ikm = dh || ISK)`；未配对的连接 ISK 为空。
- 密钥 `HKDF-Expand(PRK, label, L)`：`"control h2d"` 32、`"control d2h"` 32、`"media" || u32le(session_id)` 20（前 16 为 AES 密钥，后 4 为 salt）。
- 整个握手 10 s 内未完成即断开。握手完成前只接受上述消息和 `Bye`，其他消息视为协议错误。

### 2.2 首次配对

1. 未配对的 Display 显示 6 位码，120 秒过期自动更换。
2. 用户在 Host 输入该码后 Host 才发起连接；CPace 参数：`PRS` = 6 个 ASCII 数字，`CI` = `lp(host id) || lp(display id)`，`sid` = T，`ADa` = Host 身份公钥，`ADb` = Display 身份公钥，initiator 为 Host。
3. 确认：`ck = HKDF-Expand(HKDF-Extract("", ISK), "pair confirm", 64)`；Host 的 tag = `HMAC-SHA512(ck, "host" || T)` 前 32 字节，Display 为 `"display"`。常量时间比较。
4. **Display 每发出一个 `PairReply` 就计一次尝试**（无论对方是否继续），成功后清零。一个码用满 5 次即换码，并在 60 s 内以 `locked` 拒绝。
5. Host 验证 `PairResult.tag` 后保存 Display 的 id、公钥、名称；Display 验证 `AuthRequest` 后保存 Host 的公钥、id、名称为唯一 owner，再回 `AuthResult`。

### 2.3 重连与独占

- Display 只接受 owner 的身份公钥；Host 只接受保存过的 Display 公钥（同一 id 换了公钥按「需要重新配对」处理，不自动信任）。
- 错误码（`error` 字段，空表示成功）：`not_paired`（Display 没有 owner）、`not_owner`（已属于其他电脑）、`busy`（正在使用）、`wrong_code`、`locked`、`bad_signature`。
- 没有打开配对界面时：没有 owner 的 Display 对 `PairStart` 回 `not_paired`；已有 owner 的回 `not_owner`，或在对方就是 owner 时回 `wrong_code`。
- Host 不认识该 Display 且没有配对码时，仍发 `AuthRequest` 以得知原因（`not_paired` / `not_owner`）；即使对方回成功也不接受。
- `error` 与 `Bye` 在认证完成前没有认证，只用于提示，不据此删除信任记录。
- 解绑只在 Display 本地界面操作，确认后断开当前连接并回到配对模式；Host 下次连接得到 `not_paired`，提示重新配对。
- Host 上「删除」只从列表移除，信任记录保留，因此再次添加不需要配对码。
- 已有 owner 会话时，同一 owner 的新连接通过认证后**取代**旧连接（Host 异常退出后可立即重连）。

## 3. 控制通道（TCP）

消息采用 Protobuf：

`Hello / PairStart / PairReply / PairConfirm / PairResult / AuthRequest / AuthResult / StartStream / StreamStarted / KeyframeRequest / StatsReport(每 500 ms) / ConfigUpdate / HostStats / Ping / Pong / Bye`

- 认证后通道始终加密（ADR-004）。

### 3.1 分帧

TCP 字节流按消息分帧（小端）：

```
offset size  field
0      4     length    // 后续 body 字节数，1 ~ 65536；0 或超限视为协议错误并断开
4      N     body      // Protobuf Envelope（oneof 包含上列各消息）
```

- 接收端使用增量解码器，允许一次读取到半帧或多帧。
- `AuthResult`（成功）之后，双向帧体改为 `密文 || 16 字节 tag`，`length` 计入 tag：XChaCha20-Poly1305，nonce 为 8 字节小端帧计数（每方向从 0 递增）后补 16 个零字节，AAD 为空。解密失败立即断开。Display 在发出 `AuthResult` 之前就切换接收密钥，发出之后切换发送密钥；Host 处理 `AuthResult` 时同时切换两个方向。
- M0 默认控制端口为 TCP 47800；被占用时改用系统分配的端口，界面显示的地址带上端口号。

### 3.2 消息定义（proto3 线格式，协议版本 2）

权威定义为 `common/proto/control.proto`；C++ 端为手写的等价编解码（ADR-003），未知字段跳过。

```proto
message Envelope { oneof msg {
  Hello hello = 1; PairStart pair_start = 2; PairReply pair_reply = 3; PairConfirm pair_confirm = 4; StartStream start_stream = 5; StreamStarted stream_started = 6;
  KeyframeRequest keyframe_request = 7; StatsReport stats_report = 8; ConfigUpdate config_update = 9;
  Bye bye = 12; Ping ping = 13; Pong pong = 14; HostStats host_stats = 15;
  PairResult pair_result = 16; AuthRequest auth_request = 17; AuthResult auth_result = 18; } }   // 10,11 预留给 Pause/Resume
message Hello         { uint32 protocol_version = 1; string device_id = 2; string device_name = 3; string app_version = 4;
                        bytes identity_key = 5; bytes ephemeral_key = 6;             // 各 32 字节
                        uint32 pair_state = 7; bool auto_connect = 8; }              // 仅 Display 填写；pair_state：0 未知 1 等待配对 2 已配对 3 使用中
message PairStart     { bytes ya = 1; }                        // 32
message PairReply     { bytes yb = 1; string error = 2; }
message PairConfirm   { bytes tag = 1; }                       // 32
message PairResult    { bytes tag = 1; string error = 2; }
message AuthRequest   { bytes signature = 1; }                 // 64
message AuthResult    { bytes signature = 1; string error = 2; }
message StartStream   { uint32 session_id = 1; uint32 width = 2; uint32 height = 3; uint32 fps = 4; uint32 bitrate_kbps = 5; bool encrypted = 6; }
message StreamStarted { uint32 session_id = 1; uint32 udp_port = 2; string error = 3; }   // error 非空表示拒绝，udp_port 为 0
message KeyframeRequest { uint32 session_id = 1; }
message StatsReport   { uint32 session_id = 1; uint64 packets_received = 2; uint64 frames_completed = 3; uint64 frames_dropped = 4;
                        uint32 jitter_us = 5; uint32 latency_us = 6; uint32 decode_us = 7; uint32 render_fps_x100 = 8; uint32 recv_kbps = 9; }
message ConfigUpdate  { uint32 session_id = 1; uint32 width = 2; uint32 height = 3; uint32 fps = 4; uint32 bitrate_kbps = 5; }
message HostStats     { uint32 session_id = 1; uint32 capture_to_send_us = 2; uint32 sent_fps_x100 = 3; string encoder = 4; }  // 每 500 ms；encoder 为 §3.1 配置标识
message Ping          { uint64 t0_us = 1; }                    // Display 发起，握手完成后立即开始，每 1 s；StreamStarted 后的前 5 次间隔 100 ms
message Pong          { uint64 t0_us = 1; uint64 host_us = 2; }
message Bye           { string reason = 1; }
```

流程：Host 连接 → Host 先发 `Hello`，Display 回 `Hello`（`protocol_version` 不同则 `Bye` 并断开）→ §2.1 握手 → Host 发 `StartStream` → Display 绑定 UDP 并回 `StreamStarted` → Host 向 Display 的 IP 和 `udp_port` 发媒体包。`ConfigUpdate` 改变宽高时，Host 从新的 IDR 开始发送。任一方 5 s 未收到任何控制消息即视为断线。Host 打开抓屏和编码器可能需要数秒，因此 `Ping`/`Pong` 从握手完成后就开始，保证这段时间双方都不会误判断线；Host 必须在打开编码器期间照常回 `Pong`。Host 在握手完成后 30 s 内没有发 `StartStream`，Display 发 `Bye` 并断开，以免一直占用。`session_id` 由 Host 随机生成，非 0，同一连接内不重复。切换加密时，Host 在同一连接上再发一次 `StartStream`（新的 `session_id`），Display 结束旧流并按新参数重新开始。程序正常退出时 Display 发 `Bye{reason: "display closed"}`，Host 只对这个原因自动重连，其他 `Bye` 不重连。

**时钟换算**：`offset = host_us - (t0_us + t1_us) / 2`，取最近 16 次中 RTT 最小的一次；网络段 = 收齐一帧的本地时间 + offset − `sendTimestampUs`（按 32 位回绕差值计算，负值按 0）。OSD 三段：电脑处理 = `capture_to_send_us`；网络传输 = 网络段；屏幕显示 = 收齐一帧到 `Present` 返回。画面延迟为三段之和，不含显示器自身的扫描延迟。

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

- 由 Host 在 `StartStream.encrypted` 声明；开启后该会话所有媒体包都加密并置 `Encrypted` 标志。Display 对开启加密的会话丢弃未加密的包，反之亦然。
- 加密包的包头为 32 字节（`headerLen = 32`）：标准 24 字节之后是 `u64 packetSeq`（小端，会话内从 0 递增，不重复）。包体为 `密文 || 16 字节 tag`，仍不超过 1400 字节，因此每个加密分片最多承载 1384 字节明文。
- 包头 `version` 字节仍为 1；`Hello.protocol_version` 为 2。
- AES-128-GCM；IV = 4 字节 salt + 8 字节 `packetSeq`（小端）；AAD 为 32 字节包头；密钥与 salt 见 §2.1。`session_id` 在同一连接内不得重复使用。
- 接收端用 1024 包的滑动窗口拒绝重放；认证失败的包按丢包处理，不断开。

### 4.2 时间戳与统计

- Host 在抓帧、编码完成、发送时打时间戳；Display 在收齐一帧、解码完成、呈现时打时间戳。
- 端到端延迟通过控制通道 RTT 估算单向偏移后换算；抖动按 RFC 3550 算法计算。

## 5. 端口与防火墙

- 控制通道：TCP（mDNS 公布），动态端口。
- 媒体通道：UDP，动态端口，由 Display 在配对/控制握手中告知；安装程序引导放行防火墙规则。

## 6. 状态机

**Host 会话**：`Idle → Connecting → Authenticating → Streaming → Reconnecting → Idle`

**Display**：`Unpaired → Pairing → Paired(Idle) → Busy(Streaming) → Paired(Idle)`；`Busy` 时拒绝其他 Host。
