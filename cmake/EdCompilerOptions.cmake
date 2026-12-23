# SPDX-License-Identifier: GPL-3.0-only
# Shared compiler settings. Every target calls ed_apply_defaults(<target> [WIN7]).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Static CRT: Display binaries must run on clean Win7 SP1 machines without the VC++ redist.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# ed_apply_defaults(target [WIN7])
#   macOS: -Wall -Wextra as errors, ARC for Objective-C++; WIN7 has no meaning.
#   WIN7: target must run on Windows 7 SP1 (_WIN32_WINNT=0x0601). Otherwise Windows 10 (0x0A00).
function(ed_apply_defaults target)
  cmake_parse_arguments(ARG "WIN7" "" "" ${ARGN})
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(APPLE)
    target_compile_options(${target} PRIVATE
      # Partial aggregate initialisation is used on purpose in the shared sources.
      "$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wall;-Wextra;-Werror;-Wno-missing-field-initializers>"
      "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    return()
  endif()
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus /MP)
  endif()
  if(ARG_WIN7)
    set(_winnt 0x0601)
  else()
    set(_winnt 0x0A00)
  endif()
  target_compile_definitions(${target} PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=${_winnt} WINVER=${_winnt})
endfunction()
