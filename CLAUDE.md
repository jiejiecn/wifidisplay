# CLAUDE.md

## 项目简介

无线扩展显示器（Extended Display）：Host（Windows 10/11 x64 / macOS 13.3+）通过局域网把 Display（Windows 7~11 x64 / Android 11+）变成一块扩展显示器。仅传视频，H.264，默认 1080p60 / 10 Mbps，单 Host 最多 2 台 Display，6 位码配对后永久信任，GPL-3.0-only，GitHub 私有 Monorepo。

## 先读文档

动手前先读 `docs/`，以文档为唯一事实来源：

- `docs/01-requirements.md` — 需求基线与约束
- `docs/02-architecture.md` — 架构、模块接口契约、兼容性方案
- `docs/03-protocol.md` — 发现、配对、控制通道、UDP 媒体包格式
- `docs/04-development-plan.md` — 里程碑、验收标准、协作规范
- `docs/05-m0-tasks.md` — M0 任务清单与退出条件

## 分工：Sonnet 编码，Opus 验收

| 角色 | 模型 | 职责 |
|---|---|---|
| 编码 | **Sonnet**（`model: "sonnet"`） | 按任务卡实现代码、补单元测试、更新文档。只写代码，不自评验收。 |
| 验收 | **Opus**（`model: "opus"`） | 只做评审：对照文档与效果图（`docs/mockups/`、`docs/design/` 中的截图或原型图）检查实现与界面，输出逐条验收结论，不直接改代码。 |

规则：

- 任务卡必须指明涉及的文档章节与对应效果图路径。
- 编码完成后交给 Opus 验收；验收结论按"通过 / 不通过（问题 + 对应文档条款或效果图位置）"列出。
- 不通过的条目退回 Sonnet 修复，再走一轮 Opus 验收，直到通过。

## 构建

- 工具链：VS2022 BuildTools（MSVC x64）+ 自带 CMake/Ninja；vcpkg 位于 `%USERPROFILE%\vcpkg`（`VCPKG_ROOT`）。
- Git Bash 下：`cmd //c "tools\msvc.cmd cmake --preset win-x64-debug"`，`cmd //c "tools\msvc.cmd cmake --build --preset win-x64-debug"`，`cmd //c "tools\msvc.cmd ctest --preset win-x64-debug"`。
- macOS：`tools/macos.sh configure|build|test`（预设 `macos-debug`）；共用源码改动后运行 `tools/check-windows-syntax.sh`。见 `docs/06-macos-host-tasks.md`。
- UI 截图验收：`<app>.exe --screenshot <out.png> --page <name>`（见 ADR-006）。

## 工程约定

- C++20 + CMake Presets + vcpkg manifest；Android 用 Kotlin + Gradle。
- 源文件带 SPDX 头：`// SPDX-License-Identifier: GPL-3.0-only`。
- 第三方组件必须与 GPL 兼容，并登记在 `LICENSES/`。
- 接口头文件先行评审再实现；每个 PR 必须带测试；提交前本地测试必须全部通过。
- UI 视觉基准：两端均为「星轨」，电脑端 `docs/mockups/style-cosmos-v7-host.png`（单张见 `v7/`），显示端 `docs/mockups/style-cosmos-v6-display.png`（单张见 `v6/`；全屏画面内容看 v2 的 04），macOS 电脑端见 `docs/mockups/v4/macos-host.md`；窗口 896×560；文案遵循 `docs/mockups/README.md` 术语简化对照。
- 协议以 `docs/03-protocol.md` 为准，改动协议先改文档并走 ADR（`docs/adr/`）。
- 性能优先：默认 1080p60 H.264 10 Mbps，端到端中位延迟目标 < 80 ms（Win10/11），硬编硬解 CPU 占用 < 15%。
- 调试 OSD 由 Display 本地叠加，不进入编码帧。
- 提交前检查：`docs/01-requirements.md` 的非目标不要做（无音频、无输入回传、无 ARM Windows、Win7 不做 Host）。
