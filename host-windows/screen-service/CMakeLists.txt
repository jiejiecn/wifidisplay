# SPDX-License-Identifier: GPL-3.0-only
# The service that creates the virtual screens (docs/adr/0001-virtual-display-driver.md).

# Protocol, pipe server and pipe client: shared by the service, the Host, the installer and the tests.
add_library(ed_screen_pipe STATIC protocol.cpp server.cpp client.cpp)
add_library(ed::screen_pipe ALIAS ed_screen_pipe)
ed_apply_defaults(ed_screen_pipe)
target_include_directories(ed_screen_pipe PUBLIC include)
target_link_libraries(ed_screen_pipe PUBLIC advapi32)

add_executable(wifidisplay-screen-service main.cpp)
ed_apply_defaults(wifidisplay-screen-service)
target_link_libraries(wifidisplay-screen-service PRIVATE ed::screen_pipe swdevice)
# DEPENDENTLOADFLAG: DLLs only from System32.
target_link_options(wifidisplay-screen-service PRIVATE /DEPENDENTLOADFLAG:0x800)
