cmake_minimum_required(VERSION 3.22)
project(projector LANGUAGES C CXX)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(COMMON ${ROOT}/common/src)
set(MONO ${ROOT}/third_party/monocypher)
add_library(projector SHARED
    receiver.cpp
    ${MONO}/monocypher.c ${MONO}/monocypher-ed25519.c
    ${COMMON}/crypto/keys.cpp ${COMMON}/crypto/cpace.cpp
    ${COMMON}/crypto/handshake.cpp ${COMMON}/crypto/pairing_code.cpp ${COMMON}/crypto/sealer.cpp
    ${COMMON}/proto/control_framing.cpp ${COMMON}/proto/control_messages.cpp
    ${COMMON}/proto/media_packet.cpp ${COMMON}/proto/reassembler.cpp
    ${COMMON}/stats/clock_sync.cpp ${COMMON}/stats/jitter.cpp ${COMMON}/stats/meters.cpp)
target_compile_features(projector PRIVATE cxx_std_20)
target_compile_definitions(projector PRIVATE ED_VERSION="${ED_VERSION}")
target_compile_options(projector PRIVATE $<$<CONFIG:Debug>:-O2>)
target_include_directories(projector PRIVATE ${ROOT}/common/include ${MONO})
target_link_options(projector PRIVATE -Wl,-z,max-page-size=16384)
