# Third-party components

Every third-party component must be GPL-3.0-only compatible and listed here before it is merged
(docs/02-architecture.md section 7). The project itself is GPL-3.0-only (see `../LICENSE`).

| Component | Version source | License (SPDX) | Usage | GPL-3.0 compatibility |
|---|---|---|---|---|
| GoogleTest | vcpkg manifest (`vcpkg.json`, pinned by `builtin-baseline`) | BSD-3-Clause | test only (unit tests); not shipped | Compatible; not linked into release binaries |
| nlohmann-json | vcpkg manifest (`vcpkg.json`, pinned by `builtin-baseline`) | MIT | runtime, header-only: settings files and JSONL logs | Compatible; license text shipped with the binaries |
| Monocypher 4.0.2 | `third_party/monocypher` (unmodified; tarball SHA-512 `bf275d4c…dc084714`) | BSD-2-Clause OR CC0-1.0 | runtime, statically linked: pairing, authentication, control channel encryption | Compatible; license text shipped with the binaries |
| Virtual Display Driver (MttVDD) 24.12.24 | `third_party/vdd` (unmodified release binaries; zip SHA-256 `f93e7ce3…2da82fa4`) | MIT; derived from Microsoft's IndirectDisplay sample (MS-PL) | separate driver package installed next to the Host, not linked | Mere aggregation (ADR-001); license text shipped with the binaries |
| vcpkg | `builtin-baseline` commit in `vcpkg.json` | MIT | build tool (dependency manager); not shipped | Compatible; tool only |

Add one row per new dependency (name, where its version is pinned, SPDX id, build/test/runtime,
compatibility note). Runtime dependencies additionally need their license text shipped with the
binaries.

## macOS

The macOS Host adds no third-party component. It links only libraries that are part of macOS (AppKit,
ScreenCaptureKit, VideoToolbox, CryptoKit, the Swift runtime and others), which are System Libraries in the
sense of GPL-3.0 section 1. The declarations of the private CoreGraphics classes `CGVirtualDisplay*` in
`host-macos/core` are the project's own; no Apple code is copied or shipped (ADR-008). The release ZIP
(`tools/package-macos.sh`) carries the licences of GPL-3.0, Monocypher and nlohmann-json.
