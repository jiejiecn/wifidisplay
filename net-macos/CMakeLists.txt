# SPDX-License-Identifier: GPL-3.0-only
# ed::net on macOS (ADR-008): net-win32's public headers and portable sources, with a POSIX implementation of
# the Winsock subset they use and macOS versions of the rest.
set(_shared ${PROJECT_SOURCE_DIR}/net-win32)

# A Swift target may hold Swift sources only.
add_library(ed_net_swift STATIC src/aes_gcm.swift)

add_library(ed_net STATIC
  ${_shared}/src/mdns.cpp
  ${_shared}/src/endpoint.cpp
  ${_shared}/src/udp_socket.cpp
  ${_shared}/src/control_channel.cpp
  ${_shared}/src/address_rank.cpp
  ${_shared}/src/base64.cpp
  ${_shared}/src/identity.cpp
  ${_shared}/src/trust_store.cpp
  src/winsock_mac.cpp
  src/mdns_socket_mac.cpp
  src/local_addresses_mac.cpp
  src/clock_mac.cpp
  src/random_mac.cpp
  src/secret_store_mac.cpp
  src/aes_gcm_mac.cpp)
add_library(ed::net ALIAS ed_net)
target_include_directories(ed_net PUBLIC ${_shared}/include)
ed_apply_defaults(ed_net)
target_link_libraries(ed_net PUBLIC ed::common PRIVATE ed_net_swift)
# The Swift objects name their runtime libraries themselves; clang++ only has to find them.
target_link_directories(ed_net INTERFACE ${CMAKE_OSX_SYSROOT}/usr/lib/swift)
