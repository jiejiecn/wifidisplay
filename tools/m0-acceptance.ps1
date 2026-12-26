# SPDX-License-Identifier: GPL-3.0-only
# Acceptance run on one machine (docs/05-m0-tasks.md exit criteria, with the pairing of M2): starts one or two
# wifidisplay-display and one wifidisplay-host on 127.0.0.1 with their data directories under %TEMP%, pairs with the codes the
# displays print, lets them stream and prints a table from the JSONL logs. A second, short phase connects
# again without a code.
#
#   powershell -ExecutionPolicy RemoteSigned -File tools\m0-acceptance.ps1 [-Duration 25] [-Encrypt] [-Virtual]
#              [-Displays 1|2] [-BuildDir build\win-x64-release]
#
# -Virtual: the host shows each display on its own virtual screen (needs the installed screen component,
# "wifidisplay-driver-setup install"; the screens disappear when the host ends). Without it the primary screen is captured and the desktop is not changed.
# Exit code: 0 all automatic checks passed, 1 a check failed, 2 the run could not be made or was incomplete.
# For a meaningful result use a release build and let something move on the screen: a still desktop uses far
# less than the configured bit rate. "Smooth window dragging" has to be judged by eye.
param(
    [int]$Duration = 25,
    [string]$BuildDir = "",
    [int]$Port = 47899,
    [string]$Encoder = "auto",
    [switch]$Encrypt,
    [switch]$Virtual,
    [ValidateRange(1, 2)][int]$Displays = 1,
    [int]$ReconnectSeconds = 6
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$culture = [System.Globalization.CultureInfo]::InvariantCulture

if (-not $BuildDir) {
    foreach ($candidate in "build\win-x64-release", "build\win-x64-debug") {
        if (Test-Path (Join-Path $repo "$candidate\host-windows\wifidisplay-host.exe")) { $BuildDir = $candidate; break }
    }
}
if (-not $BuildDir) { Write-Host "No build found; pass -BuildDir."; exit 2 }
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repo $BuildDir }
$hostExe = Join-Path $BuildDir "host-windows\wifidisplay-host.exe"
$displayExe = Join-Path $BuildDir "display-windows\wifidisplay-display.exe"
foreach ($exe in $hostExe, $displayExe) {
    if (-not (Test-Path $exe)) { Write-Host "Missing $exe"; exit 2 }
}

$root = Join-Path ([System.IO.Path]::GetTempPath()) ("ed-m0-" + (Get-Date -Format "yyyyMMdd-HHmmss"))
$hostData = Join-Path $root "host"
New-Item -ItemType Directory -Force $hostData | Out-Null

# The JSON lines a process has printed to its redirected standard output.
function Read-Events($file) {
    $result = @()
    foreach ($line in @(Get-Content $file -Encoding UTF8 -ErrorAction SilentlyContinue)) {
        if ($line.StartsWith("{")) { try { $result += ($line | ConvertFrom-Json) } catch {} }
    }
    return $result
}

$oldData = $env:ED_DATA_DIR
$processes = @()
$screens = @()
$hostCode = $null
$againCode = $null
$firstOut = Join-Path $root "host.out"
$againOut = Join-Path $root "host-again.out"

function Start-Host($extraArguments, $seconds, $out) {
    $arguments = $extraArguments + @("--duration", $seconds, "--encoder", $Encoder)
    $p = Start-Process $hostExe -ArgumentList $arguments -PassThru -RedirectStandardOutput $out `
        -RedirectStandardError "$out.err"
    $null = $p.Handle
    $script:processes += $p
    if (-not $p.WaitForExit(($seconds + 30) * 1000)) { Write-Host "wifidisplay-host did not exit."; return $null }
    return $p.ExitCode
}

try {
    # Long enough for both phases.
    $displaySeconds = $Duration + $ReconnectSeconds + 20
    for ($i = 0; $i -lt $Displays; $i++) {
        $data = Join-Path $root "display$i"
        New-Item -ItemType Directory -Force $data | Out-Null
        $env:ED_DATA_DIR = $data
        $out = Join-Path $root "display$i.out"
        $display = Start-Process $displayExe -PassThru -RedirectStandardOutput $out -RedirectStandardError "$out.err" `
            -ArgumentList "--port", ($Port + $i), "--windowed", "--duration", $displaySeconds
        $null = $display.Handle
        $processes += $display
        $screens += [pscustomobject]@{ Port = $Port + $i; Data = $data; Out = $out; Process = $display; Code = "" }
    }
    foreach ($screen in $screens) {
        $deadline = (Get-Date).AddSeconds(15)
        while (-not $screen.Code -and (Get-Date) -lt $deadline -and -not $screen.Process.HasExited) {
            $screen.Code = [string](Read-Events $screen.Out | Where-Object { $_.event -eq "code" } |
                Select-Object -Last 1).code
            if (-not $screen.Code) { Start-Sleep -Milliseconds 200 }
        }
        if (-not $screen.Code) { Write-Host "wifidisplay-display printed no pairing code."; exit 2 }
    }

    $env:ED_DATA_DIR = $hostData
    $pairing = @()
    $again = @()
    foreach ($screen in $screens) {
        $options = @()
        if ($Encrypt) { $options += "--encrypt" }
        if (-not $Virtual) { $options += "--no-virtual" }
        $address = "127.0.0.1:$($screen.Port)"
        $pairing += @("--connect", $address, "--pair", $screen.Code) + $options
        $again += @("--connect", $address) + $options
    }
    $hostCode = Start-Host $pairing $Duration $firstOut
    Start-Sleep -Seconds 1
    $againCode = Start-Host $again $ReconnectSeconds $againOut
    foreach ($screen in $screens) { $null = $screen.Process.WaitForExit(40000) }
} finally {
    $env:ED_DATA_DIR = $oldData
    foreach ($p in $processes) { if (-not $p.HasExited) { $p.Kill() } }
}

function Read-Lines($dir, $prefix) {
    $result = @()
    $files = Get-ChildItem (Join-Path $dir "logs") -Filter "$prefix-*.jsonl" -ErrorAction SilentlyContinue
    foreach ($file in $files) {
        foreach ($line in Get-Content $file.FullName -Encoding UTF8) {
            try { $result += ($line | ConvertFrom-Json) } catch {}
        }
    }
    return $result
}
# Values of one property (dot separated) over the lines that have it.
function Values($lines, $name) {
    foreach ($line in $lines) {
        $value = $line
        foreach ($part in $name.Split('.')) { if ($null -ne $value) { $value = $value.$part } }
        if ($null -ne $value) { [double]$value }
    }
}
function Median($values) {
    $sorted = @($values | Sort-Object)
    if ($sorted.Count -eq 0) { return $null }
    $n = $sorted.Count
    if ($n % 2) { return $sorted[($n - 1) / 2] }
    return ($sorted[$n / 2 - 1] + $sorted[$n / 2]) / 2
}
function Average($values) {
    $list = @($values)
    if ($list.Count -eq 0) { return $null }
    return ($list | Measure-Object -Average).Average
}
function Text($value, $unit, $digits = 1) {
    if ($null -eq $value) { return "n/a" }
    return ([double]$value).ToString("F$digits", $culture) + $unit
}

$rows = New-Object System.Collections.ArrayList
$script:failed = $false
$script:incomplete = $false
function Row($item, $target, $measured, $ok) {
    if ($null -eq $ok) { $result = "-" }
    elseif ($ok -is [string]) { $result = "NO DATA"; $script:incomplete = $true }
    elseif ($ok) { $result = "PASS" }
    else { $result = "FAIL"; $script:failed = $true }
    $null = $rows.Add([pscustomobject]@{ Item = $item; Target = $target; Measured = $measured; Result = $result })
}
function Check($value, $condition) { if ($null -eq $value) { return "n/a" } return [bool]$condition }

$hostAll = Read-Lines $hostData "host"
$firstEvents = @(Read-Events $firstOut)
$againEvents = @(Read-Events $againOut)

Row "Host exit code, pairing run (0 = streamed)" "0" "$hostCode" ($hostCode -eq 0)
Row "Host exit code, second connection without a code" "0" "$againCode" ($againCode -eq 0)

$hostCpu = $null
$displayCpu = 0.0
for ($i = 0; $i -lt $screens.Count; $i++) {
    $name = ""
    if ($screens.Count -gt 1) { $name = "[$($i + 1)] " }
    $paired = $firstEvents | Where-Object { $_.event -eq "handshake" -and $_.index -eq $i } | Select-Object -First 1
    Row "${name}Paired with the code" "yes" "$($paired.ok) / new: $($paired.paired)" ($paired.ok -and $paired.paired)
    $back = $againEvents | Where-Object { $_.event -eq "handshake" -and $_.index -eq $i } | Select-Object -First 1
    Row "${name}Reconnected without a code" "yes" "$($back.ok) / new: $($back.paired)" ($back.ok -and -not $back.paired)
    $stream = $firstEvents | Where-Object { $_.event -eq "streaming" -and $_.index -eq $i } | Select-Object -First 1
    $shown = "primary"
    if ($stream.virtual) { $shown = "virtual $($stream.output)" }
    Row "${name}Captured screen" $(if ($Virtual) { "virtual" } else { "primary" }) $shown ([bool]$stream.virtual -eq [bool]$Virtual)
    Row "${name}Encrypted" "$([bool]$Encrypt)" "$($stream.encrypted)" ($stream.encrypted -eq [bool]$Encrypt)

    # The first 3 s are start-up (encoder warm-up, first keyframe, clock sync) and are left out. Only the
    # pairing run is measured: the host wrote it first.
    $peer = $paired.peer_id
    $streaming = @($hostAll | Where-Object { $_.screen -eq $peer -and $_.state -eq "streaming" -and $null -ne $_.sent_fps })
    $hostLines = @($streaming | Select-Object -Skip 6 -First (2 * $Duration - 6))
    $displayAll = Read-Lines $screens[$i].Data "display"
    $displayLines = @($displayAll | Where-Object { $null -ne $_.fps -and $null -ne $_.kbps } |
        Select-Object -Skip 6 -First (2 * $Duration - 6))

    $encoderName = ($hostLines | Where-Object { $_.encoder } | Select-Object -Last 1).encoder
    Row "${name}Encoder" "hardware" "$encoderName" (Check $encoderName ($encoderName -ne "software"))
    $sentFps = Median (Values $hostLines "sent_fps")
    Row "${name}Frames sent per second" "60 (>= 58)" (Text $sentFps "") (Check $sentFps ($sentFps -ge 58))
    $kbps = Average (Values $hostLines "kbps")
    Row "${name}Bit rate sent (screen content dependent)" "up to 10000 kbps" (Text $kbps " kbps" 0) $null
    $cts = Median (Values $hostLines "capture_to_send_us")
    $ctsP95 = Median (Values $hostLines "capture_to_send_p95_us")
    Row "${name}Capture to send, median / p95" "-" ((Text ($cts / 1000) "") + " / " + (Text ($ctsP95 / 1000) " ms")) $null
    $encode = Median (Values $hostLines "encode_us")
    if ($null -ne $encode) { Row "${name}Encode time, median" "-" (Text ($encode / 1000) " ms") $null }
    $key = @($hostLines | Where-Object { $null -ne $_.keyframe_bytes } | Sort-Object keyframe_bytes | Select-Object -Last 1)
    if ($key.Count) { Row "${name}Largest keyframe / time to send it" "-" ("{0:F0} KB / {1:F1} ms" -f ($key[0].keyframe_bytes / 1024), ($key[0].keyframe_send_us / 1000)) $null }

    $decoderName = ($displayLines | Where-Object { $_.decoder } | Select-Object -Last 1).decoder
    Row "${name}Decoder" "hardware" "$decoderName" (Check $decoderName ($decoderName -eq "hardware"))
    $latency = Median (Values $displayLines "latency_ms.median")
    if ($null -eq $latency) { $latency = Median (Values $displayLines "latency_ms") }
    Row "${name}End to end latency, median" "< 80 ms" (Text $latency " ms") (Check $latency ($latency -lt 80))
    $latencyP95 = Median (Values $displayLines "latency_ms.p95")
    if ($null -ne $latencyP95) { Row "${name}End to end latency, p95" "-" (Text $latencyP95 " ms") $null }
    foreach ($part in @(@("pc_ms", "  computer"), @("net_ms", "  network"), @("display_ms", "  display"), @("jitter_ms", "Jitter"))) {
        $v = Median (Values $displayLines $part[0])
        if ($null -ne $v) { Row "$name$($part[1])" "-" (Text $v " ms" 2) $null }
    }
    $fps = Median (Values $displayLines "fps")
    Row "${name}Frames shown per second" "60 (>= 58)" (Text $fps "") (Check $fps ($fps -ge 58))
    $dropped = @(Values $displayLines "frames_dropped")
    if ($dropped.Count) { Row "${name}Frames dropped (last line) / keyframe requests" "-" ("{0} / {1}" -f $dropped[-1], @(Values $displayLines "keyframe_requests")[-1]) $null }
    # Both streams of one host process report the same number: the whole process.
    if ($null -eq $hostCpu) { $hostCpu = Average (Values $hostLines "process_cpu_pct") }
    $cpu = Average (Values $displayLines "process_cpu_pct")
    if ($null -eq $cpu) { $displayCpu = $null } elseif ($null -ne $displayCpu) { $displayCpu += $cpu }
}
Row "CPU, host (whole machine)" "-" (Text $hostCpu " %") $null
Row "CPU, display (whole machine)" "-" (Text $displayCpu " %") $null
$total = $null
if ($null -ne $hostCpu -and $null -ne $displayCpu) { $total = $hostCpu + $displayCpu }
$limit = 15 * $Displays
Row "CPU, both" "< $limit %" (Text $total " %") (Check $total ($total -lt $limit))
Row "Window dragging is smooth" "judge by eye" "-" $null

Write-Host ""
Write-Host "Acceptance, $Duration s + $ReconnectSeconds s on 127.0.0.1, $Displays display(s), build $BuildDir"
$rows | Format-Table -AutoSize | Out-String -Width 160 | Write-Host
Write-Host "Logs: $root"
if ($script:failed) { exit 1 }
if ($script:incomplete) { exit 2 }
exit 0
