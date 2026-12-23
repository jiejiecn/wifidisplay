#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Usage: tools/macos.sh configure|build|test [debug|release] [extra arguments of the underlying command]
# CMake and Ninja are taken from PATH, else from $ED_TOOLS_BIN; vcpkg from $VCPKG_ROOT, else ~/vcpkg.
# vcpkg also needs pkg-config, found the same way (brew install pkg-config, or pip install pkgconf).
set -eu

usage() {
    echo "usage: $0 configure|build|test [debug|release] [args...]" >&2
    exit 2
}

find_tool() {
    if command -v "$1" >/dev/null 2>&1; then
        command -v "$1"
    elif [ -n "${ED_TOOLS_BIN:-}" ] && [ -x "$ED_TOOLS_BIN/$1" ]; then
        echo "$ED_TOOLS_BIN/$1"
    else
        echo "$1 not found: put it on PATH or set ED_TOOLS_BIN" >&2
        exit 1
    fi
}

[ $# -ge 1 ] || usage
command=$1
shift
config=debug
case "${1:-}" in
    debug | release)
        config=$1
        shift
        ;;
esac
preset="macos-$config"

VCPKG_ROOT="${VCPKG_ROOT:-$HOME/vcpkg}"
export VCPKG_ROOT
cd "$(dirname "$0")/.."

# For the programs vcpkg looks up itself; what is already on PATH comes first.
if [ -n "${ED_TOOLS_BIN:-}" ]; then
    PATH="$PATH:$ED_TOOLS_BIN"
    export PATH
fi

cmake=$(find_tool cmake)
ninja=$(find_tool ninja)
jobs=$(sysctl -n hw.ncpu)

case "$command" in
    configure)
        if [ ! -x "$VCPKG_ROOT/vcpkg" ]; then
            echo "no bootstrapped vcpkg in $VCPKG_ROOT: set VCPKG_ROOT" >&2
            exit 1
        fi
        exec "$cmake" --preset "$preset" -DCMAKE_MAKE_PROGRAM="$ninja" "$@"
        ;;
    build)
        exec "$cmake" --build --preset "$preset" "$@"
        ;;
    test)
        # ctest comes with cmake.
        exec "$(dirname "$cmake")/ctest" --preset "$preset" -j "$jobs" "$@"
        ;;
    *) usage ;;
esac
