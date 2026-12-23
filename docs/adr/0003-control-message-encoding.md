# ADR-003 控制消息编码：Protobuf 线格式，C++ 端手写编解码

- 状态：已接受（2026-12-22）
- 相关：`docs/03-protocol.md` §3

## 背景

控制消息约定用 Protobuf。官方 C++ 运行时依赖 abseil，体积大、编译慢，新版本也不再支持 Windows 7，而 Display 必须在 Win7 SP1 运行。

## 决策

- `common/proto/control.proto` 是权威定义；Android 端直接用它生成代码。
- C++ 端在 `common` 里手写 proto3 线格式的编解码，只支持用到的类型（varint、string、嵌套消息），未知字段跳过，长度和 UTF-8 越界一律按错误处理。
- 单元测试用 `protoc` 生成的字节作为固定样例，保证与官方实现互通。
- 相对原消息清单新增 `Ping`、`Pong`（时钟换算）与 `HostStats`（电脑端耗时，供 Display 的 OSD 使用）。

## 后果

- 不增加第三方依赖，Win7 可用。
- 新增消息时要同时改 `.proto`、结构体和测试。
