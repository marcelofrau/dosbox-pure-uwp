<#
.SYNOPSIS
    Compiles and runs host-side C++ unit tests for DOSBox Pure UWP (no UWP/WinRT required).
.PARAMETER Coverage
    Enables LLVM source-based coverage instrumentation and prints an llvm-cov report.
#>
[CmdletBinding()]
param(
    [switch]$Coverage
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$appDir   = Join-Path $repoRoot 'dosbox-uwp'
$testDir  = Join-Path $appDir 'tests'
$shimDir  = Join-Path $testDir 'shim'
$thirdPty = Join-Path $appDir 'ThirdParty\include'
$dosboxPure = Join-Path $repoRoot 'extern\dosbox-pure'
$libretro   = Join-Path $repoRoot 'extern\dosbox-pure\libretro-common\include'
$outDir     = Join-Path $repoRoot 'out\tests'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Find-LlvmTool([string]$name) {
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        "C:\Program Files\LLVM\bin\$name.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin\$name.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin\$name.exe",
        "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\$name.exe"
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c) { return $c }
    }
    throw "Required tool '$name' not found in PATH or Visual Studio LLVM directories."
}

$clang = Find-LlvmTool 'clang++'
$commonFlags = @(
    '-std=c++17', '-UNDEBUG', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-variable',
    '-D_CRT_SECURE_NO_WARNINGS',
    "-I$shimDir",
    "-I$appDir",
    "-I$thirdPty",
    "-I$dosboxPure",
    "-I$libretro"
)
if ($Coverage) {
    $commonFlags += @('-fprofile-instr-generate', '-fcoverage-mapping')
}

$tests = @(
    @{ Name = 'protocol_test';         Extra = @() },
    @{ Name = 'probe_helpers_test';    Extra = @() },
    @{ Name = 'file_browser_test';     Extra = @() },
    @{ Name = 'log_ring_test';         Extra = @() },
    @{ Name = 'settings_manager_test'; Extra = @( (Join-Path $appDir 'Content\SettingsManager.cpp') ) },
    @{ Name = 'config_overrides_test'; Extra = @( (Join-Path $appDir 'dosbox_pure_sta.cpp') ) }
)

$exes = @()
$profraws = @()
foreach ($t in $tests) {
    $src = Join-Path $testDir "$($t.Name).cpp"
    $exe = Join-Path $outDir "$($t.Name).exe"
    $args = @($commonFlags) + @($src) + $t.Extra + @('-o', $exe)
    Write-Host "==> Compiling $($t.Name)" -ForegroundColor Cyan
    & $clang @args
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $($t.Name)" }
    $exes += $exe

    $profraw = Join-Path $outDir "$($t.Name).profraw"
    if ($Coverage) { $env:LLVM_PROFILE_FILE = $profraw; $profraws += $profraw }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $($t.Name)" }
}

if ($Coverage) {
    Remove-Item Env:\LLVM_PROFILE_FILE -ErrorAction SilentlyContinue
    $llvmProfdata = Find-LlvmTool 'llvm-profdata'
    $llvmCov      = Find-LlvmTool 'llvm-cov'
    $profdata     = Join-Path $outDir 'dosbox-tests.profdata'
    & $llvmProfdata merge -sparse @profraws -o $profdata
    if ($LASTEXITCODE -ne 0) { throw 'llvm-profdata merge failed' }

    $objArgs = @()
    for ($i = 0; $i -lt $exes.Count; $i++) {
        if ($i -gt 0) { $objArgs += '-object' }
        $objArgs += $exes[$i]
    }
    Write-Host "`n=== DOSBox Pure UWP Unit Test Coverage ===" -ForegroundColor Green
    & $llvmCov report @objArgs "-instr-profile=$profdata" --ignore-filename-regex='tests\\|ThirdParty\\|extern\\|Program Files|Windows Kits'
}

Write-Host "`nAll $($tests.Count) DOSBox Pure UWP unit test suites PASSED." -ForegroundColor Green
