# ADR-007 编解码：M0 统一走 Media Foundation

- 状态：已接受（2026-12-22）
- 相关：`docs/02-architecture.md` §3.1、§3.2

## 决策

- **编码**：硬件编码使用显卡厂商提供的 H.264 硬件 MFT（NVIDIA、Intel、AMD 的 MFT 底层即 NVENC、Quick Sync、AMF），按厂商和显卡筛选。「系统硬件编码」为该显卡上任一硬件 MFT。软件编码使用 Windows 自带的 Microsoft H.264 Encoder MFT。
- **参数**：CBR、低延迟模式、无 B 帧、Baseline/Main、关键帧按需加每 10 s 一个；每个 IDR 前带 SPS/PPS。
- **解码**：Microsoft H.264 Decoder MFT，低延迟模式；硬件解码为 D3D11 + DXVA，软件解码为同一 MFT 的系统内存输出。
- Win8 以后才有的入口（如 `MFCreateDXGIDeviceManager`）一律动态加载；Win7 的 DXVA2 路径在 M5 实现，此前 Win7 只走软件解码。
- 直接调用厂商 SDK 与 OpenH264 推迟：只有 M0 测得延迟或画质不达标，或需要支持不带媒体功能的 Windows N 版时才引入。

## 后果

- 不引入第三方编解码库，无额外许可证与专利分发问题。
- Windows N 版需安装媒体功能包，否则提示无法使用。
