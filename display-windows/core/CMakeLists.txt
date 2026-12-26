# SPDX-License-Identifier: GPL-3.0-only
# Display decode + present core (Windows 7 SP1 loadable). See docs/02-architecture.md §3.2 and ADR-007.

# Shaders are compiled at build time: no d3dcompiler_47.dll dependency at run time.
find_program(ED_FXC fxc HINTS "$ENV{WindowsSdkVerBinPath}/x64" REQUIRED)
set(_shader_src ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/present.hlsl)
set(_shader_dir ${CMAKE_CURRENT_BINARY_DIR}/shaders)
set(_shader_headers)
function(ed_compile_shader entry profile)
  set(_out ${_shader_dir}/${entry}.h)
  add_custom_command(
    OUTPUT ${_out}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_shader_dir}
    COMMAND ${ED_FXC} /nologo /O3 /T ${profile} /E ${entry} /Vn g_${entry} /Fh ${_out} ${_shader_src}
    DEPENDS ${_shader_src}
    VERBATIM)
  set(_shader_headers ${_shader_headers} ${_out} PARENT_SCOPE)
endfunction()
# Feature level 9.1 profiles run on every GPU Windows 7 can drive.
ed_compile_shader(vsQuad    vs_4_0_level_9_1)
ed_compile_shader(psVideo   ps_4_0_level_9_1)
ed_compile_shader(psOverlay ps_4_0_level_9_1)

add_library(ed_display_core STATIC
  src/adapters.cpp
  src/mf_decoder.cpp
  src/d3d_presenter.cpp
  src/session.cpp
  src/autostart.cpp
  ${_shader_headers})
add_library(ed::display_core ALIAS ed_display_core)
ed_apply_defaults(ed_display_core WIN7)
target_include_directories(ed_display_core
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE src ${_shader_dir})
# Media Foundation (mfplat.dll) is loaded at run time, so only GUID libraries are linked for it.
target_link_libraries(ed_display_core PUBLIC ed::common ed::net d3d11 dxgi ole32 oleaut32
  PRIVATE mfuuid wmcodecdspuuid strmiids dxguid uuid advapi32)

# Command line decode/present probe; lives in tools/ but is declared here to leave shared CMake files alone.
set(_probe_dir ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/display-probe)
if(EXISTS ${_probe_dir}/main.cpp)
  add_executable(wifidisplay-display-probe ${_probe_dir}/main.cpp)
  ed_apply_defaults(wifidisplay-display-probe WIN7)
  target_link_libraries(wifidisplay-display-probe PRIVATE ed::display_core windowscodecs ole32 user32 gdi32)
endif()
