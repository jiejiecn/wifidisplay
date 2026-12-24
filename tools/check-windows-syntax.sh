#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Type checks the Windows side of the sources shared with macOS, with zig's mingw-w64 headers:
# zig c++ -target x86_64-windows-gnu -fsyntax-only. No replacement for an MSVC build (no linking, another
# standard library and other headers).
#
# Usage: tools/check-windows-syntax.sh [source-root]
# zig: $ZIG, else zig on PATH, else "$ED_TOOLS_BIN/python -m ziglang".
# Header-only parts of the dependencies (nlohmann/json, gtest): $ED_DEPS_INCLUDE, else build/vcpkg_installed.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
# A worker (see below) already runs in the source root.
[ "${ED_SYNTAX_WORKER:-}" ] || root=$(cd "${1:-$repo}" && pwd)

if [ -n "${ZIG:-}" ]; then
    zig() { "$ZIG" "$@"; }
elif command -v zig >/dev/null 2>&1; then
    :
elif [ -n "${ED_TOOLS_BIN:-}" ] && [ -x "$ED_TOOLS_BIN/python" ]; then
    zig() { "$ED_TOOLS_BIN/python" -I -m ziglang "$@"; }
else
    echo "zig not found: set ZIG or ED_TOOLS_BIN" >&2
    exit 1
fi

[ "${ED_SYNTAX_WORKER:-}" ] || deps=${ED_DEPS_INCLUDE:-}
if [ -z "$deps" ]; then
    for d in "$repo"/build/vcpkg_installed/*/include; do
        [ -d "$d/nlohmann" ] && deps=$d && break
    done
fi
if [ -z "$deps" ]; then
    echo "no nlohmann/json headers: configure a build first or set ED_DEPS_INCLUDE" >&2
    exit 1
fi

# With -fsyntax-only there is no object file, which zig (0.17) reports as "failed to rename" after a
# compilation without errors. Any other error line is one of the source.
only_rename_failed() {
    printf '%s\n' "$1" | grep -q "error: failed to rename" &&
        ! printf '%s\n' "$1" | grep "error:" | grep -qv "error: failed to rename"
}

# One file, run by xargs below: --one <result-dir> <number> <_WIN32_WINNT> <file>. The result of a file
# that fails is left in <result-dir>/<number>: its name, then the compiler's output.
if [ "${ED_SYNTAX_WORKER:-}" ]; then
    out=$1 number=$2 winnt=$3 file=$4
    extra=""
    case "$file" in
        */h264_transform.cpp) extra="-include $repo/tools/mingw-missing.h" ;;
    esac
    # shellcheck disable=SC2086  # $extra is empty or two words
    if ! output=$(zig c++ -target x86_64-windows-gnu -std=c++20 -fsyntax-only -w -ferror-limit=20 \
        -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN "-D_WIN32_WINNT=$winnt" "-DWINVER=$winnt" \
        '-DED_VERSION="0"' \
        -Icommon/include -Ithird_party/monocypher -Inet-win32/include -Ihost-windows/core/include \
        -Ihost-windows/core/src -Ihost-windows/src -Ihost-windows/topology/include \
        -Ihost-windows/screen-service/include -Ihost-windows/driver-setup/include -Ihost-windows/driver-setup -Iui-win32/include \
        -isystem "$deps" $extra "$file" 2>&1); then
        only_rename_failed "$output" || printf '%s\n%s\n' "$file" "$output" >"$out/$number"
    fi
    exit 0
fi

cd "$root"
results=$(mktemp -d "${TMPDIR:-/tmp}/ed-syntax.XXXXXX")
trap 'rm -rf "$results"' EXIT
trap 'exit 130' INT TERM
checked=0
# check <_WIN32_WINNT> <file>...: adds them to the list, one "number winnt file" each.
check() {
    winnt=$1
    shift
    for file in "$@"; do
        [ -f "$file" ] || continue
        checked=$((checked + 1))
        echo "$checked $winnt $file" >>"$results/list"
    done
}

# Windows 7 targets (ed_common, ed_net and their tests), then the Windows 10 ones (Host).
check 0x0601 net-win32/src/*.cpp common/src/util/json_file.cpp ui-win32/src/*.cpp \
    tests/net/control_channel_test.cpp tests/net/secure_channel_test.cpp tests/net/stores_test.cpp
check 0x0A00 host-windows/core/src/*.cpp host-windows/src/*.cpp tools/host-probe/*.cpp \
    tests/host/session_test.cpp tests/host/screen_manager_test.cpp tests/host/view_test.cpp \
    tests/host/screen_order_test.cpp

jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
ED_SYNTAX_WORKER=1 deps=$deps xargs -n 3 -P "$jobs" sh "$repo/tools/check-windows-syntax.sh" "$results" <"$results/list"

failed=""
number=1
while [ "$number" -le "$checked" ]; do
    if [ -f "$results/$number" ]; then
        file=$(sed -n 1p "$results/$number")
        sed 1d "$results/$number" >&2
        failed="$failed $file"
        echo "FAILED $file" >&2
    fi
    number=$((number + 1))
done

echo "$checked files checked"
if [ -n "$failed" ]; then
    echo "failed:$failed" >&2
    exit 1
fi
