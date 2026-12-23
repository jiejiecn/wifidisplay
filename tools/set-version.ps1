#requires -Version 7.0
[CmdletBinding(SupportsShouldProcess)]
param(
    [Parameter(Mandatory)][string]$Version,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$format = '^(?<base>(?:0|[1-9]\d{0,3})\.(?:0|[1-9]\d?)\.(?:0|[1-9]\d?))(?<suffix>-beta\.(?<beta>[1-9]\d?))?\z'
if ($Version -cnotmatch $format) { throw 'Expected X.Y.Z or X.Y.Z-beta.N without v.' }
$base = $Matches.base
$suffix = [string]$Matches.suffix
$revision = $suffix ? [int]$Matches.beta : 99
if (([version]$base).Major -gt 2099 -or ($suffix -and $revision -gt 98)) {
    throw 'Version outside supported range (major 0-2099, minor/patch 0-99, beta 1-98).'
}

$cmake = Join-Path $root 'CMakeLists.txt'
$source = [IO.File]::ReadAllText($cmake)
$project = [regex]'(project\(ExtendedDisplay\s+VERSION\s+)(\d+\.\d+\.\d+)(?=\s)'
$marker = [regex]'set\(ED_VERSION_SUFFIX "(-beta\.(\d+))?"\)'
if ($project.Matches($source).Count -ne 1 -or $marker.Matches($source).Count -ne 1) {
    throw 'Expected one project version and one ED_VERSION_SUFFIX in CMakeLists.txt.'
}
$oldBase = $project.Match($source).Groups[2].Value
$oldBeta = $marker.Match($source).Groups[2].Value
$oldRevision = $oldBeta ? [int]$oldBeta : 99
if ([version]"$base.$revision" -lt [version]"$oldBase.$oldRevision") {
    throw "Refusing to downgrade from $oldBase$($marker.Match($source).Groups[1].Value) to $Version."
}
$updated = $project.Replace($source, '${1}' + $base)
$updated = $marker.Replace($updated, 'set(ED_VERSION_SUFFIX "' + $suffix + '")')
$changes = @{}
if ($updated -cne $source) { $changes[$cmake] = $updated }

$identity = [regex]'(<assemblyIdentity\b[^>]*\bname="ExtendedDisplay\.(?:Host|Display)"[^>]*\bversion=")\d+\.\d+\.\d+\.\d+"'
foreach ($file in 'host-windows/res/host.manifest', 'display-windows/res/display.manifest') {
    $path = Join-Path $root $file
    $source = [IO.File]::ReadAllText($path)
    if ($identity.Matches($source).Count -ne 1) { throw "Missing assembly version: $file" }
    $updated = $identity.Replace($source, '${1}' + $base + '.0"')
    if ($updated -cne $source) { $changes[$path] = $updated }
}
if ($Check) {
    if ($changes.Count) { throw "Version $Version does not match: $($changes.Keys -join ', ')" }
    return
}
if ($changes.Count -and $PSCmdlet.ShouldProcess(($changes.Keys -join ', '), "Set version $Version")) {
    foreach ($path in $changes.Keys) { [IO.File]::WriteAllText($path, $changes[$path]) }
}
