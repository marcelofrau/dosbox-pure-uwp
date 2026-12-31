<#
.SYNOPSIS
    Builds (unless -SkipBuild), registers, and launches DOSBox Pure UWP locally on PC without opening Visual Studio.
.EXAMPLE
    pwsh -NoProfile -File scripts/run.ps1
    pwsh -NoProfile -File scripts/run.ps1 -Configuration Debug
    pwsh -NoProfile -File scripts/run.ps1 -SkipBuild
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [ValidateSet('x64')][string]$Platform = 'x64',
    [switch]$SkipBuild,
    [switch]$NoBump
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

if (-not $SkipBuild) {
    $buildArgs = @{ Configuration = $Configuration; Platform = $Platform }
    if ($NoBump) { $buildArgs['NoBump'] = $true }
    & (Join-Path $PSScriptRoot 'build.ps1') @buildArgs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$pkgRoot = Join-Path $root 'AppPackages\dosbox-uwp'
$configSuffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }
$msix = Get-ChildItem $pkgRoot -Recurse -Filter "dosbox-uwp_*_${Platform}${configSuffix}.msix" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $msix) { throw "MSIX not found under $pkgRoot. Run scripts/build.ps1 -Configuration $Configuration first." }

$extractDir = Join-Path $env:TEMP "dosbox-uwp-${Configuration}"
if (Test-Path $extractDir) { Remove-Item $extractDir -Recurse -Force; Start-Sleep -Milliseconds 200 }
New-Item -ItemType Directory -Path $extractDir -Force | Out-Null

$makeappx = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter 'MakeAppx.exe' -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
if (-not $makeappx) { throw 'MakeAppx.exe not found. Install Windows SDK.' }

Write-Host "=== Extract $($msix.Name) ===" -ForegroundColor Cyan
& $makeappx unpack /p $msix.FullName /d $extractDir /o
if ($LASTEXITCODE -ne 0) { throw "Extract failed ($LASTEXITCODE)." }

Write-Host '=== Register ===' -ForegroundColor Cyan
$pkgName = '81ef2129-2f08-4d22-9816-050b2b62b308'
$old = Get-AppxPackage -Name $pkgName -ErrorAction SilentlyContinue
if ($old) { Remove-AppxPackage $old.PackageFullName }
Add-AppxPackage -Register (Join-Path $extractDir 'AppxManifest.xml')

Write-Host '=== Launch ===' -ForegroundColor Cyan
$pkg = Get-AppxPackage -Name $pkgName -ErrorAction SilentlyContinue
if ($pkg) {
    Start-Process "shell:AppsFolder\$($pkg.PackageFamilyName)!App"
    Write-Host "Launched ($($pkg.PackageFullName))." -ForegroundColor Green
} else {
    Write-Warning 'Package not found after registration. Start manually from Start Menu.'
}
