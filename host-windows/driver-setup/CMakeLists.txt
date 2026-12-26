# SPDX-License-Identifier: GPL-3.0-only
# Installer of the virtual screen component: the third-party driver and our screen service (docs/adr/0001-virtual-display-driver.md).
find_package(nlohmann_json CONFIG REQUIRED)

# Everything that only reads: the driver state for the Host app (ed/host/driver_status.h) and the pure logic.
add_library(ed_driver_setup_core STATIC core.cpp devices.cpp)
add_library(ed::driver_setup_core ALIAS ed_driver_setup_core)
ed_apply_defaults(ed_driver_setup_core)
target_include_directories(ed_driver_setup_core PUBLIC include ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ed_driver_setup_core
  PUBLIC ed::display_topology ed::screen_pipe setupapi cfgmgr32 advapi32 bcrypt shell32 ole32
  PRIVATE nlohmann_json::nlohmann_json)

set(_hash ${CMAKE_CURRENT_BINARY_DIR}/service_hash.h)
add_custom_command(OUTPUT ${_hash}
  COMMAND ${CMAKE_COMMAND} -DINPUT=$<TARGET_FILE:wifidisplay-screen-service> -DOUTPUT=${_hash}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/hash.cmake
  DEPENDS wifidisplay-screen-service ${CMAKE_CURRENT_SOURCE_DIR}/hash.cmake
  VERBATIM)
add_executable(wifidisplay-driver-setup WIN32 main.cpp system.cpp setup.rc ${_hash})
# The resource compiler's dependency scan does not see the files an .rc names.
set_source_files_properties(setup.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/setup.ico")
target_include_directories(wifidisplay-driver-setup PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
ed_apply_defaults(wifidisplay-driver-setup)
target_link_libraries(wifidisplay-driver-setup PRIVATE ed::driver_setup_core newdev wintrust dxgi shell32 ole32 user32)
# DEPENDENTLOADFLAG: an elevated exe must not load DLLs from the folder it sits in.
target_link_options(wifidisplay-driver-setup PRIVATE
  "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'"
  /DEPENDENTLOADFLAG:0x800)

# Beside the exe: the service program, and the driver package in <exe folder>\driver.
set(_vdd ${PROJECT_SOURCE_DIR}/third_party/vdd)
add_custom_command(TARGET wifidisplay-driver-setup POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:wifidisplay-driver-setup>/driver
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_vdd}/MttVDD.inf ${_vdd}/MttVDD.cat ${_vdd}/MttVDD.dll
          $<TARGET_FILE_DIR:wifidisplay-driver-setup>/driver
  VERBATIM)
add_custom_command(TARGET wifidisplay-driver-setup POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:wifidisplay-screen-service> $<TARGET_FILE_DIR:wifidisplay-driver-setup>
  VERBATIM)
