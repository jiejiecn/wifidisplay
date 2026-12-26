# SPDX-License-Identifier: GPL-3.0-only
# Collects the release files of an existing build (it builds nothing) into
# build\dist\wifidisplay-<version>-win-x64\ and a .zip of it.
#
#   powershell -ExecutionPolicy RemoteSigned -File tools\package.ps1 [-BuildDir build\win-x64-release]
#
# Saved as UTF-8 with a byte order mark: Windows PowerShell reads the Chinese names and text only then.
param([string]$BuildDir = "build\win-x64-release")
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repo $BuildDir }

function Fail($message) { Write-Host $message; exit 1 }

# The one place of the version: project() in the top CMakeLists.txt.
$cmake = Get-Content (Join-Path $repo "CMakeLists.txt") -Raw -Encoding UTF8
if ($cmake -notmatch '(?s)project\(wifidisplay\s+VERSION\s+([0-9.]+)') { Fail "No version in CMakeLists.txt." }
$version = $Matches[1]

foreach ($manifest in "host-windows\res\host.manifest", "display-windows\res\display.manifest") {
    $text = Get-Content (Join-Path $repo $manifest) -Raw -Encoding UTF8
    if ($text -notmatch [regex]::Escape("version=`"$version.0`"")) { Fail "$manifest is not of version $version." }
}

$cache = Join-Path $BuildDir "CMakeCache.txt"
if (-not (Test-Path $cache)) { Fail "Not a build directory: $BuildDir" }
$type = (Select-String -Path $cache -Pattern '^CMAKE_BUILD_TYPE:\w+=(.*)$' | Select-Object -First 1).Matches.Groups[1].Value
if ($type -notin "Release", "RelWithDebInfo", "MinSizeRel") { Fail "Refusing to package a '$type' build." }
$built = (Select-String -Path $cache -Pattern '^CMAKE_PROJECT_VERSION:\w+=(.*)$' | Select-Object -First 1).Matches.Groups[1].Value
if ($built -ne $version) { Fail "The build is of version $built, the sources are $version. Build again." }

$hostDir = Join-Path $BuildDir "host-windows"
$files = @(
    @{ From = Join-Path $hostDir "wifidisplay-host.exe"; To = "电脑端\wifidisplay-host.exe" },
    @{ From = Join-Path $hostDir "wifidisplay-driver-setup.exe"; To = "电脑端\wifidisplay-driver-setup.exe" },
    @{ From = Join-Path $hostDir "wifidisplay-screen-service.exe"; To = "电脑端\wifidisplay-screen-service.exe" },
    @{ From = Join-Path $hostDir "driver\MttVDD.inf"; To = "电脑端\driver\MttVDD.inf" },
    @{ From = Join-Path $hostDir "driver\MttVDD.cat"; To = "电脑端\driver\MttVDD.cat" },
    @{ From = Join-Path $hostDir "driver\MttVDD.dll"; To = "电脑端\driver\MttVDD.dll" },
    @{ From = Join-Path $BuildDir "display-windows\wifidisplay-display.exe"; To = "显示端\wifidisplay-display.exe" },
    @{ From = Join-Path $repo "LICENSE"; To = "LICENSE" }
)
foreach ($license in Get-ChildItem (Join-Path $repo "LICENSES") -File) {
    $files += @{ From = $license.FullName; To = "LICENSES\$($license.Name)" }
}
foreach ($file in $files) { if (-not (Test-Path $file.From)) { Fail "Missing $($file.From)" } }

$commit = "unknown"
try {
    $commit = (& git -C $repo rev-parse --short HEAD).Trim()
    if (& git -C $repo status --porcelain) { $commit += "（另有未提交的修改）" }
} catch {}

$name = "wifidisplay-$version-win-x64"
$dist = Join-Path $repo "build\dist"
$out = Join-Path $dist $name
$zip = "$out.zip"
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
if (Test-Path $zip) { Remove-Item $zip -Force }
foreach ($file in $files) {
    $target = Join-Path $out $file.To
    New-Item -ItemType Directory -Force (Split-Path -Parent $target) | Out-Null
    Copy-Item $file.From $target
}

$usage = @"
无线扩展屏 $version 使用说明

这是什么
  通过局域网，把另一台 Windows 电脑或 Android 设备变成这台电脑的扩展屏。只传画面，不传声音，也不控制对方。

系统要求
  电脑端：Windows 10 或 11（64 位）。
  Windows 显示端：Windows 7、10、11（64 位）。Windows 7 还没有实际测试过。
  Android 显示端（APK 另行提供）：Android 11 或以上，ARM64 或 ARMv7，支持横屏和 H.264 Main Profile 解码。
  两台设备要在局域网内通过 IPv4 互通，允许 TCP 控制连接和 UDP 视频传输。

开始使用
  1. 在另一台 Windows 电脑上运行 显示端\wifidisplay-display.exe，或在 Android 设备上安装并打开“无线扩展屏”，保持前台显示。
  2. 在这台电脑上运行 电脑端\wifidisplay-host.exe，点“添加屏幕”，选那台设备，输入它显示的 6 位数字。
     以后会记住，不用再输入。找不到时可以手动输入显示端上写的地址。

从 0.2.10 或更早版本升级
  程序文件名改了：ed-host.exe 改为 wifidisplay-host.exe，ed-display.exe 改为 wifidisplay-display.exe。
  设置和配对记录照常使用，旧文件可以删掉。开过“开机自动启动”的，在新版本里关掉再打开一次。

关闭和退出
  两边的程序点右上角“关闭”只是隐藏到系统栏（任务栏右下角的图标区），连接和画面照常。
  单击图标重新打开；要退出，右键点图标选“退出”。电脑端图标的右键菜单里还有“显示屏”，
  列出已配对且在线的设备，点一下就能连接。

扩展屏组件（只需安装一次）
  电脑端顶部出现“还差一步：安装扩展屏组件”时点“安装”，在系统弹出的管理员确认里选“是”。
  从 0.2.0 或更早版本升级时显示“扩展屏组件需要更新”，点“更新”即可；更新前请先退出旧版电脑端（右键点系统栏图标选“退出”）。
  从 0.2.1 升级时也会显示它：不更新扩展屏照常可用，但最高 60 帧/秒；更新后可以选 75 帧/秒。
  组件包括虚拟显示驱动和一个系统服务（Extended Display Screens）。只有连接着屏幕时，Windows 的
  显示设置里才会多出对应的显示器；断开或退出电脑端（系统栏图标上选“退出”）后它就消失。服务按需启动，不用时自行停止。
  不安装也能连接，但显示端看到的是主屏画面。

防火墙
  显示端第一次运行时，Windows 会询问是否允许访问网络，请勾选“专用网络”并点“允许访问”。

显示端的按键
  Windows：Esc 退出全屏、返回主界面；F1 显示或隐藏调试信息。
  Android：遥控器 OK 或菜单键打开设置，方向键选择，返回键退一级；主界面或全屏时 2 秒内连按两次返回键退出。

卸载扩展屏组件
  先退出电脑端（右键点系统栏图标选“退出”），在 电脑端 文件夹里打开命令提示符，运行：
      wifidisplay-driver-setup.exe uninstall
  按提示同意管理员确认。其余文件直接删除即可；如果打开过“开机自动启动”，删除前先关掉它。

设置和日志
  在 %LOCALAPPDATA%\ExtendedDisplay 里，日志在其中的 logs 文件夹。日志不记录画面内容。

许可证和源代码
  本软件按 GNU 通用公共许可证第 3 版（GPL-3.0-only）发布，全文见 LICENSE；
  所用第三方组件的许可证见 LICENSES 文件夹。本软件不附带任何担保。
  本版本对应的源代码：版本 $version，提交 $commit。
  把本程序交给你的人有义务按 GPL 第 6 条向你提供这份完整的对应源代码（收费不得超过传递成本），
  本要约自你收到本程序起三年内有效。请向提供本程序给你的人索取。
"@
# With a byte order mark, so that every Notepad shows it.
[System.IO.File]::WriteAllText((Join-Path $out "使用说明.txt"), ($usage -replace "`r?`n", "`r`n"),
    (New-Object System.Text.UTF8Encoding $true))

# Not Compress-Archive: Windows PowerShell 5.1 writes backslashes into the entry names.
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in Get-ChildItem $out -Recurse -File) {
        $entry = "$name/" + $file.FullName.Substring($out.Length + 1).Replace("\", "/")
        $null = [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file.FullName, $entry,
            [System.IO.Compression.CompressionLevel]::Optimal)
    }
} finally {
    $archive.Dispose()
}

Get-ChildItem $out -Recurse -File | ForEach-Object { "{0,10}  {1}" -f $_.Length, $_.FullName.Substring($out.Length + 1) }
"{0,10}  {1}" -f (Get-Item $zip).Length, $zip
