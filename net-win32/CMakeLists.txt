# SPDX-License-Identifier: GPL-3.0-only
# Winsock wrappers, monotonic clock and control channel shared by Host and Windows Display
# (docs/02-architecture.md section 3.2). Windows 7 SP1 compatible.
add_library(ed_net STATIC
  src/mdns.cpp
  src/mdns_socket_win.cpp
  src/address_rank.cpp
  src/clock.cpp
  src/endpoint.cpp
  src/winsock.cpp
  src/udp_socket.cpp
  src/control_channel.cpp
  src/local_addresses.cpp
  src/random.cpp
  src/aes_gcm.cpp
  src/secret_store.cpp
  src/base64.cpp
  src/identity.cpp
  src/trust_store.cpp)
add_library(ed::net ALIAS ed_net)
target_include_directories(ed_net PUBLIC include)
ed_apply_defaults(ed_net WIN7)
target_link_libraries(ed_net PUBLIC ed::common PRIVATE ws2_32 iphlpapi bcrypt crypt32)

# Developer tool for discovery (docs/03-protocol.md section 1).
add_executable(wifidisplay-mdns-probe ${PROJECT_SOURCE_DIR}/tools/mdns-probe/main.cpp)
ed_apply_defaults(wifidisplay-mdns-probe WIN7)
target_link_libraries(wifidisplay-mdns-probe PRIVATE ed::net)
set_target_properties(wifidisplay-mdns-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
