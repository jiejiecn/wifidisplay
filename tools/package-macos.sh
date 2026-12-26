#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds the release and packs "wifidisplay.app" with the licences into
# build/dist/wifidisplay-<version>-macos-<arch>.zip, then unpacks it again and checks the signature.
#
#   tools/package-macos.sh [--no-build]        --no-build: take build/macos-release as it is
#
# Tools are found as by tools/macos.sh. The program is not notarised. The packed copy is signed with
# $ED_CODESIGN_IDENTITY ("-" = ad hoc); unset, with "ED Host Local Signing" if the login keychain holds exactly one
# identity of that name (tools/create-signing-cert-macos.sh), else ad hoc.
set -eu

cd "$(dirname "$0")/.."
repo=$PWD
build="$repo/build/macos-release"

fail() {
    echo "$*" >&2
    exit 1
}

case "${1:-}" in
    "")
        tools/macos.sh configure release
        tools/macos.sh build release --target wifidisplay-host
        ;;
    --no-build) ;;
    *) fail "usage: $0 [--no-build]" ;;
esac

# The one place of the version: project() in the top CMakeLists.txt.
version=$(awk '/^project\(wifidisplay/ { found = 1 } found && $1 == "VERSION" { print $2; exit }' CMakeLists.txt)
[ -n "$version" ] || fail "no version in CMakeLists.txt"

app="$build/host-macos/app/wifidisplay.app"
[ -x "$app/Contents/MacOS/wifidisplay-host" ] || fail "no release build: $app"
type=$(sed -n 's/^CMAKE_BUILD_TYPE:[A-Z]*=//p' "$build/CMakeCache.txt")
case "$type" in
    Release | RelWithDebInfo | MinSizeRel) ;;
    *) fail "refusing to package a '$type' build" ;;
esac
built=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")
[ "$built" = "$version" ] || fail "the build is of version $built, the sources are $version: build again"
arch=$(lipo -archs "$app/Contents/MacOS/wifidisplay-host" | tr ' ' '-')

# Nothing but the system's libraries may be needed where it runs.
foreign=$(otool -L "$app/Contents/MacOS/wifidisplay-host" | tail -n +2 | awk '{ print $1 }' |
    grep -v -e '^/usr/lib/' -e '^/System/Library/' || true)
[ -z "$foreign" ] || fail "the program needs libraries that are not part of macOS: $foreign"

identity=${ED_CODESIGN_IDENTITY:-}
if [ -z "$identity" ]; then
    # Not "find-identity -v": the certificate is not a trusted one. By SHA-1, which cannot be ambiguous.
    keychain=$(security login-keychain | sed -e 's/^[[:space:]]*"//' -e 's/"[[:space:]]*$//')
    found=$(security find-identity -p codesigning "$keychain" |
        awk '/"ED Host Local Signing"/ { print $2 }' | sort -u)
    case $(printf '%s' "$found" | grep -c .) in
        0) identity=- ;;
        1) identity=$found ;;
        *)
            echo "several identities \"ED Host Local Signing\": set ED_CODESIGN_IDENTITY to one's SHA-1" >&2
            identity=-
            ;;
    esac
fi

name="wifidisplay-$version-macos-$arch"
dist="$repo/build/dist"
out="$dist/$name"
zip="$out.zip"
rm -rf "$out" "$zip"
mkdir -p "$out/LICENSES"
ditto "$app" "$out/wifidisplay.app"
# The copy is signed here, whatever the build was signed with; build/ stays as it is.
codesign --force --sign "$identity" --identifier org.extendeddisplay.host "$out/wifidisplay.app"
requirement=$(codesign --display --requirements - "$out/wifidisplay.app" 2>/dev/null)
if [ "$identity" = - ]; then
    echo "signature: ad hoc (macOS asks for screen recording again after every new build)"
else
    echo "signature: certificate, identity $identity"
    case $requirement in
        *cdhash*) fail "the signature is still tied to the code's hash: $requirement" ;;
        *"certificate leaf"*) ;;
        *) fail "the signature is not tied to the certificate: $requirement" ;;
    esac
fi
echo "$requirement"
cp LICENSE "$out/LICENSE"
# What the program contains; the Windows driver is not part of it.
cp LICENSES/README.md LICENSES/GPL-3.0-only.txt LICENSES/BSD-2-Clause-or-CC0-monocypher.txt \
    LICENSES/MIT-nlohmann-json.txt "$out/LICENSES/"

commit=$(git rev-parse --short HEAD 2>/dev/null || echo unknown)
[ -z "$(git status --porcelain 2>/dev/null)" ] || commit="${commit}（另有未提交的修改）"

cat >"$out/使用说明.txt" <<TXT
无线扩展屏 $version 电脑端（macOS，${arch}）

系统要求
  macOS 13.3 或以上。显示端用 Windows 版 wifidisplay-display.exe 或 Android 应用（另行提供）。

第一次打开
  1. 把“wifidisplay.app”拖进“应用程序”文件夹。
  2. 本程序没有经过 Apple 公证。第一次打开被拦下后，到“系统设置 › 隐私与安全性”点“仍要打开”。
  3. 按提示在“系统设置 › 隐私与安全性 › 屏幕录制”里允许“无线扩展屏”，然后重新打开程序。
  4. 系统询问“本地网络”权限时点“允许”，否则找不到显示端。
  换了新版本后，系统可能要求重新授予屏幕录制权限。

从 0.2.10 或更早版本升级
  应用改名为“wifidisplay.app”，请删掉旧的“ED Host.app”。设置和配对记录照常使用。
  开过“开机自动启动”的，在新版本里关掉再打开一次。

开始使用
  显示端打开后，在本程序里点“添加屏幕”，选那台设备，输入它显示的 6 位数字。
  新屏幕出现在“系统设置 › 显示器”里，可以调整排列。
  点关闭按钮只是隐藏窗口，程序仍在菜单栏中；要退出请选“退出”或按 ⌘Q。

设置和日志
  在 ~/Library/Application Support/ExtendedDisplay 里，日志在其中的 logs 文件夹，不记录画面内容。

许可证和源代码
  本软件按 GNU 通用公共许可证第 3 版（GPL-3.0-only）发布，全文见 LICENSE；
  所用第三方组件的许可证见 LICENSES 文件夹。本软件不附带任何担保。
  本版本对应的源代码：版本 ${version}，提交 ${commit}。
  把本程序交给你的人有义务按 GPL 第 6 条向你提供这份完整的对应源代码（收费不得超过传递成本），
  本要约自你收到本程序起三年内有效。请向提供本程序给你的人索取。
TXT

# ditto keeps what the signature covers (modes, links, extended attributes).
ditto -c -k --keepParent "$out" "$zip"

check=$(mktemp -d /tmp/ed-package.XXXXXX)
trap 'rm -rf "$check"' EXIT
ditto -x -k "$zip" "$check"
codesign --verify --deep --strict --verbose=2 "$check/$name/wifidisplay.app"
for file in LICENSE LICENSES/README.md LICENSES/GPL-3.0-only.txt 使用说明.txt; do
    [ -s "$check/$name/$file" ] || fail "missing from the archive: $file"
done

echo "$zip ($(stat -f %z "$zip") bytes)"
