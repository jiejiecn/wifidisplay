#requires -Version 7.0
[CmdletBinding(SupportsShouldProcess, ConfirmImpact = 'High')]
param(
    [Parameter(Mandatory)][string]$Version,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
function Invoke-Git {
    $output = & git @args
    if ($LASTEXITCODE) { throw "git $args failed. Inspect git status and local tags before retrying." }
    $output
}

Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $tag = "v$Version"
    $log = Get-Content CHANGELOG.md -Raw -Encoding utf8
    $heading = '(?m)^## \[' + [regex]::Escape($Version) + '\][ \t]*\r?$'
    $entries = [regex]::Matches($log, $heading + '(?s:(.*?))(?=^## |\z)')
    if ($entries.Count -ne 1 -or !$entries[0].Groups[1].Value.Trim()) {
        throw "Expected exactly one nonempty '## [$Version]' entry in CHANGELOG.md."
    }
    if ($Check) {
        & ./tools/set-version.ps1 -Version $Version -Check
        $template = Get-Content .github/release-template.md -Raw -Encoding utf8
        return $template.Replace('{{version}}', $Version).Replace('{{changes}}', $entries[0].Groups[1].Value.Trim())
    }

    if ((Invoke-Git branch --show-current) -ne 'main') { throw 'Release from main only.' }
    if (Invoke-Git status --porcelain '--' . ':(exclude)CHANGELOG.md') {
        throw 'Commit all changes except CHANGELOG.md before releasing.'
    }
    if (Invoke-Git tag --list $tag) { throw "Local tag $tag already exists." }
    & ./tools/set-version.ps1 -Version $Version -WhatIf
    if (!$PSCmdlet.ShouldProcess("origin/main + $tag", 'Update versions, commit release files and push atomically')) { return }
    if (Invoke-Git ls-remote --tags origin "refs/tags/$tag") { throw "Remote tag $tag already exists." }
    & ./tools/set-version.ps1 -Version $Version -Confirm:$false
    & ./tools/set-version.ps1 -Version $Version -Check
    $files = 'CMakeLists.txt', 'host-windows/res/host.manifest', 'display-windows/res/display.manifest', 'CHANGELOG.md'
    if (Invoke-Git status --porcelain '--' @files) {
        Invoke-Git commit --only -m "Release $tag" '--' @files
    }
    if (Invoke-Git status --porcelain) { throw 'Working tree changed during release. Stopping before tagging.' }
    Invoke-Git tag -a $tag -m "Release $tag"
    Invoke-Git push --atomic origin HEAD:refs/heads/main "refs/tags/$tag"
} finally {
    Pop-Location
}
