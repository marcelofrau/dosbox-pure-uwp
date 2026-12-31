<#
.SYNOPSIS
    Builds DOSBox Pure Unleashed UWP (x64) with MSBuild (VS 2026 / VS 2022) without opening Visual Studio.
.EXAMPLE
    pwsh -NoProfile -File scripts/build.ps1
    pwsh -NoProfile -File scripts/build.ps1 -Configuration Debug
    pwsh -NoProfile -File scripts/build.ps1 -NoBump
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [ValidateSet('x64')][string]$Platform = 'x64',
    [switch]$NoBump
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$sln = Join-Path $root 'dosbox-pure-unleashed-uwp.sln'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = $null
if (Test-Path $vswhere) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property installationPath | Select-Object -First 1
    if ($vsPath) {
        $candidate = Join-Path $vsPath 'MSBuild\Current\Bin\MSBuild.exe'
        if (Test-Path $candidate) { $msbuild = $candidate }
    }
}
if (-not $msbuild) {
    foreach ($p in @(
        "${env:ProgramFiles}\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe"
    )) {
        if (Test-Path $p) { $msbuild = $p; break }
    }
}
if (-not $msbuild) { throw 'MSBuild.exe not found. Install Visual Studio 2022/2026 with UWP C++ workload.' }

# Optional -NoBump preserves version files touched by PreBuildEvent (tools\increment-version.ps1).
$tracked = @('build_counter.txt', 'version.txt', 'dosbox-uwp\Package.appxmanifest')
$backup = @{}
if ($NoBump) {
    foreach ($rel in $tracked) {
        $full = Join-Path $root $rel
        if (Test-Path -LiteralPath $full) { $backup[$full] = [IO.File]::ReadAllBytes($full) }
    }
}

Write-Host "MSBuild: $msbuild" -ForegroundColor DarkGray
Write-Host "Building $Configuration|$Platform ..." -ForegroundColor Cyan
try {
    & $msbuild $sln "/p:Configuration=$Configuration" "/p:Platform=$Platform" `
        /m:1 /p:MultiProcessorCompilation=false /nr:false /nowarn:MSB4011 /nologo /v:minimal
    if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)." }
} finally {
    if ($NoBump) {
        foreach ($kv in $backup.GetEnumerator()) {
            [IO.File]::WriteAllBytes($kv.Key, $kv.Value)
        }
    }
}

$version = if (Test-Path (Join-Path $root 'version.txt')) { (Get-Content (Join-Path $root 'version.txt') -Raw).Trim() } else { '' }
Write-Host "Build succeeded ($Configuration|$Platform $version)." -ForegroundColor Green
