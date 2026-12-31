<#
.SYNOPSIS
    Queries and controls DOSBox Pure UWP on an Xbox in Dev Mode via Device Portal (:11443)
    and its embedded HTTP diagnostic probe (:9090).

.DESCRIPTION
    Reads XBOX_IP, XBOX_PORT (default 11443), XBOX_USER, XBOX_PASS, and PROBE_PORT (default 9090)
    from .env at the repo root, or accepts parameters directly.

.EXAMPLE
    pwsh -NoProfile -File scripts/xbox.ps1
    pwsh -NoProfile -File scripts/xbox.ps1 -Action status
    pwsh -NoProfile -File scripts/xbox.ps1 -Action logs -Lines 100
    pwsh -NoProfile -File scripts/xbox.ps1 -Action probe -Endpoint /status
    pwsh -NoProfile -File scripts/xbox.ps1 -Action files
    pwsh -NoProfile -File scripts/xbox.ps1 -Action launch
    pwsh -NoProfile -File scripts/xbox.ps1 -Action stop
    pwsh -NoProfile -File scripts/xbox.ps1 -Action uninstall
#>
[CmdletBinding()]
param(
    [ValidateSet('status', 'logs', 'probe', 'files', 'launch', 'stop', 'uninstall')]
    [string]$Action = 'status',
    [int]$Lines = 150,
    [string]$Endpoint = '/status',
    [string]$XboxIp = $env:XBOX_IP,
    [int]$PortalPort = 11443,
    [int]$ProbePort = 0,
    [string]$User = $env:XBOX_USER,
    [string]$Pass = $env:XBOX_PASS
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$pkgName = '81ef2129-2f08-4d22-9816-050b2b62b308'
$exeName = 'dosbox-uwp.exe'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$envFile = Join-Path $root '.env'
if (Test-Path $envFile) {
    foreach ($line in Get-Content $envFile) {
        if ($line -match '^\s*([^#=]+?)\s*=\s*(.*)\s*$') {
            $k = $Matches[1].Trim()
            $v = $Matches[2].Trim().Trim('"').Trim("'")
            if ($k -eq 'XBOX_IP' -and -not $XboxIp) { $XboxIp = $v }
            if ($k -eq 'XBOX_PORT' -and $v -and -not $PSBoundParameters.ContainsKey('PortalPort')) { $PortalPort = [int]$v }
            if ($k -eq 'PROBE_PORT' -and $v -and $ProbePort -le 0) { $ProbePort = [int]$v }
            if ($k -eq 'XBOX_USER' -and -not $User) { $User = $v }
            if ($k -eq 'XBOX_PASS' -and -not $Pass) { $Pass = $v }
        }
    }
}
if ($ProbePort -le 0) { $ProbePort = 9090 }
if (-not $XboxIp) { throw 'Provide -XboxIp or set XBOX_IP in .env (copy from .env.example).' }

$base = "https://${XboxIp}:${PortalPort}"
$auth = if ($User) { @('-u', "${User}:${Pass}") } else { @() }

function Get-CsrfArgs {
    $hdr = (& curl.exe -s -k --connect-timeout 10 @auth -D - -o NUL "$base/api/os/info") -join "`n"
    if ($hdr -notmatch 'HTTP/[\d.]+\s+200') {
        throw "Failed to reach Device Portal at $base."
    }
    if ($hdr -match 'CSRF-Token=([^;\r\n]+)') {
        return @('-H', "X-CSRF-Token: $($Matches[1])", '-H', "Cookie: CSRF-Token=$($Matches[1])")
    }
    return @()
}

function Get-AppPackage {
    $json = ((& curl.exe -s -k --connect-timeout 10 @auth "$base/api/app/packagemanager/packages") -join "`n") | ConvertFrom-Json
    return $json.InstalledPackages | Where-Object {
        ($null -ne $_.PSObject.Properties['PackageFullName'] -and $_.PackageFullName -like "${pkgName}_*") -or
        ($null -ne $_.PSObject.Properties['PackageFamilyName'] -and $_.PackageFamilyName -like "${pkgName}*")
    } | Select-Object -First 1
}

function Get-RealPfn($pkg) {
    if ($null -ne $pkg.PSObject.Properties['PackageRelativeId'] -and $pkg.PackageRelativeId -match '^([^!]+)!') {
        return $Matches[1]
    }
    return $pkg.PackageFamilyName
}

switch ($Action) {
    'status' {
        $os = ((& curl.exe -s -k --connect-timeout 10 @auth "$base/api/os/info") -join "`n") | ConvertFrom-Json
        $platform = if ($null -ne $os.PSObject.Properties['Platform']) { $os.Platform }
                    elseif ($null -ne $os.PSObject.Properties['PlatformName']) { $os.PlatformName }
                    else { 'Xbox' }
        Write-Host "=== Xbox ($base) ===" -ForegroundColor Cyan
        Write-Host "  Device : $($os.ComputerName) ($platform)"
        Write-Host "  OS     : $($os.OsEdition) $($os.OsVersion)"

        $pkg = Get-AppPackage
        Write-Host "`n=== DOSBox Pure Package ===" -ForegroundColor Cyan
        if ($pkg) {
            Write-Host "  FullName   : $($pkg.PackageFullName)" -ForegroundColor Green
            Write-Host "  PFN        : $(Get-RealPfn $pkg)"
            Write-Host "  AppId      : $($pkg.PackageRelativeId)"
        } else {
            Write-Host "  Not installed." -ForegroundColor Yellow
        }

        Write-Host "`n=== Process ===" -ForegroundColor Cyan
        $procs = (((& curl.exe -s -k --connect-timeout 10 @auth "$base/api/resourcemanager/processes") -join "`n") | ConvertFrom-Json).Processes
        $running = @($procs | Where-Object {
            ($null -ne $_.PSObject.Properties['PackageFullName'] -and $_.PackageFullName -like "${pkgName}_*") -or
            ($null -ne $_.PSObject.Properties['ImageName'] -and $_.ImageName -eq $exeName)
        })
        if ($running.Count -gt 0) {
            foreach ($p in $running) {
                $wsBytes = if ($null -ne $p.PSObject.Properties['WorkingSetSize']) { $p.WorkingSetSize }
                           elseif ($null -ne $p.PSObject.Properties['WorkingSet']) { $p.WorkingSet }
                           else { 0 }
                $privBytes = if ($null -ne $p.PSObject.Properties['PrivateWorkingSet']) { $p.PrivateWorkingSet } else { 0 }
                $wsMb = [math]::Round($wsBytes / 1MB, 1)
                $privMb = [math]::Round($privBytes / 1MB, 1)
                Write-Host "  RUNNING PID=$($p.ProcessId) Image=$($p.ImageName) WorkingSet=${wsMb}MB Private=${privMb}MB" -ForegroundColor Green
            }
        } else {
            Write-Host "  Not running." -ForegroundColor DarkGray
        }
    }

    'logs' {
        $url = "http://${XboxIp}:${ProbePort}/logs?count=$Lines"
        Write-Host "=== GET $url ===" -ForegroundColor Cyan
        $resp = Invoke-WebRequest -Uri $url -Method Get -UseBasicParsing -TimeoutSec 10
        Write-Output $resp.Content
    }

    'probe' {
        $ep = if ($Endpoint.StartsWith('/')) { $Endpoint } else { "/$Endpoint" }
        $url = "http://${XboxIp}:${ProbePort}${ep}"
        Write-Host "=== GET $url ===" -ForegroundColor Cyan
        $resp = Invoke-WebRequest -Uri $url -Method Get -UseBasicParsing -TimeoutSec 10
        Write-Output $resp.Content
    }

    'files' {
        $pkg = Get-AppPackage
        if (-not $pkg) { throw 'DOSBox Pure is not installed on the console.' }
        $pfnEnc = [Uri]::EscapeDataString($pkg.PackageFullName)
        $pathEnc = [Uri]::EscapeDataString('\LocalState')
        $url = "$base/api/filesystem/apps/files?knownfolderid=LocalAppData&packagefullname=$pfnEnc&path=$pathEnc"
        $res = ((& curl.exe -s -k @auth $url) -join "`n") | ConvertFrom-Json
        Write-Host "=== LocalState ($($pkg.PackageFullName)) ===" -ForegroundColor Cyan
        foreach ($item in $res.Items) {
            $kb = [math]::Round($item.FileSize / 1KB, 1)
            Write-Host ("  {0,-42} {1,8} KB" -f $item.Name, $kb)
        }
    }

    'launch' {
        $pkg = Get-AppPackage
        if (-not $pkg) { throw 'DOSBox Pure is not installed on the console.' }
        $csrfArgs = Get-CsrfArgs
        $appId = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageRelativeId)))
        $pfn = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName)))
        $out = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -H 'Content-Length: 0' -X POST "$base/api/taskmanager/app?appid=$appId&package=$pfn") -join "`n"
        if ($out -notmatch 'HTTP_CODE:20[024]') {
            throw "Launch failed: $($out.Trim())"
        }
        Write-Host "Launched: $($pkg.PackageFullName)" -ForegroundColor Green
    }

    'stop' {
        $pkg = Get-AppPackage
        if (-not $pkg) { throw 'DOSBox Pure is not installed on the console.' }
        $csrfArgs = Get-CsrfArgs
        $pfn = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName)))
        & curl.exe -s -k @auth @csrfArgs -X DELETE "$base/api/taskmanager/app?package=$pfn" | Out-Null
        Write-Host "Stopped: $($pkg.PackageFullName)" -ForegroundColor Green
    }

    'uninstall' {
        $pkg = Get-AppPackage
        if (-not $pkg) { Write-Host 'DOSBox Pure is not installed.' -ForegroundColor Yellow; break }
        $csrfArgs = Get-CsrfArgs
        $pfn = [Uri]::EscapeDataString($pkg.PackageFullName)
        $out = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -X DELETE "$base/api/app/packagemanager/package?package=$pfn") -join "`n"
        if ($out -notmatch 'HTTP_CODE:20[024]') { throw "Uninstall failed: $out" }
        Write-Host "Uninstalled: $($pkg.PackageFullName)" -ForegroundColor Green
    }
}
