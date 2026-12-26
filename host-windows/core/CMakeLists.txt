# SPDX-License-Identifier: GPL-3.0-only
# Host capture and encode core (Windows 10/11): DXGI Desktop Duplication (ADR-002) and Media Foundation H.264
# (ADR-007). See docs/02-architecture.md sections 3.1 and 3.2.
add_library(ed_host_core STATIC
  src/annexb.cpp
  src/color_converter.cpp
  src/desktop_compositor.cpp
  src/dxgi_frame_source.cpp
  src/encoder.cpp
  src/gpu.cpp
  src/gpu_assist.cpp
  src/h264_transform.cpp
  src/placement.cpp
  src/pointer_shape.cpp
  src/screen_manager.cpp
  src/session.cpp
  src/virtual_display.cpp
  src/win_util.cpp)
add_library(ed::host_core ALIAS ed_host_core)
target_include_directories(ed_host_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ed_host_core
  PUBLIC ed::common ed::net d3d11 dxgi
  PRIVATE ed::display_topology ed::screen_pipe ed::driver_setup_core
  PRIVATE avrt winmm d3dcompiler mfplat mfuuid mf strmiids wmcodecdspuuid ole32)
ed_apply_defaults(ed_host_core)

# Developer tool: lists capture/encode capabilities and records the desktop to an Annex-B file.
# Declared here so that no shared CMake file has to change.
set(_probe_dir ${PROJECT_SOURCE_DIR}/tools/host-probe)
add_executable(wifidisplay-host-probe ${_probe_dir}/main.cpp ${_probe_dir}/selftest.cpp)
ed_apply_defaults(wifidisplay-host-probe)
# src/ is private to the library; the probe's self-test checks internals that have no public surface.
target_include_directories(wifidisplay-host-probe PRIVATE src)
target_link_libraries(wifidisplay-host-probe PRIVATE ed::host_core winmm)
set_target_properties(wifidisplay-host-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
