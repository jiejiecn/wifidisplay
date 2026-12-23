# SPDX-License-Identifier: GPL-3.0-only
# Platform-neutral core (std only, no OS headers). Must also build for the Win7 Display.
find_package(nlohmann_json CONFIG REQUIRED)

# Unmodified third party C (LICENSES/BSD-2-Clause-or-CC0-monocypher.txt); warnings are not ours.
set(_monocypher ${PROJECT_SOURCE_DIR}/third_party/monocypher)
add_library(ed_monocypher STATIC ${_monocypher}/monocypher.c ${_monocypher}/monocypher-ed25519.c)
target_include_directories(ed_monocypher PUBLIC ${_monocypher})
if(MSVC)
  target_compile_options(ed_monocypher PRIVATE /w)
endif()

add_library(ed_common STATIC
  src/crypto/keys.cpp
  src/crypto/cpace.cpp
  src/crypto/sealer.cpp
  src/crypto/pairing_code.cpp
  src/crypto/handshake.cpp
  src/discovery/dns_message.cpp
  src/discovery/service.cpp
  src/discovery/responder.cpp
  src/discovery/device_cache.cpp
  src/proto/media_packet.cpp
  src/proto/fragmenter.cpp
  src/proto/reassembler.cpp
  src/proto/control_framing.cpp
  src/proto/control_messages.cpp
  src/stats/clock_sync.cpp
  src/stats/jitter.cpp
  src/stats/meters.cpp
  src/log/log.cpp
  src/codec/codec_options.cpp
  src/util/json_file.cpp)
add_library(ed::common ALIAS ed_common)
target_include_directories(ed_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
ed_apply_defaults(ed_common WIN7)
target_link_libraries(ed_common PUBLIC nlohmann_json::nlohmann_json PRIVATE ed_monocypher)
# The one place of the version is project() in the top CMakeLists.txt.
target_compile_definitions(ed_common PUBLIC ED_VERSION="${PROJECT_VERSION}${ED_VERSION_SUFFIX}")
