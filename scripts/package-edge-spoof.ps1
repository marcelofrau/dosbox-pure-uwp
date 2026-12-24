<#
.SYNOPSIS
  Repack an existing DOSBox Pure UWP MSIX under a different package Identity
  Name (and optional Publisher) for the Xbox mouse allowlist experiment.

.DESCRIPTION
  Takes a built MSIX (default: newest under AppPackages), rewrites the Identity
  Name/Publisher in its AppxManifest.xml, repacks, signs with a self-signed
  code-signing cert matching the Publisher, and verifies the produced MSIX by
  unpacking it and reading back its Identity.

  The cert is generated once per package identity and cached at
  certs\edge-spoof-<identity>.pfx (password = -PfxPassword, default dev).

  Default identity: Microsoft.MicrosoftEdge.DOSBoxPure
    - Distinct from real Microsoft Edge (which is Microsoft.MicrosoftEdge),
      Microsoft Edge Beta (Microsoft.MicrosoftEdge.Beta), etc.
    - Same Publisher string as Microsoft packages (required to keep the
      PublisherId suffix 8wekyb3d8bbwe; PublisherId is a hash of Publisher).
  If the allowlist insists on the exact Edge PFN, pass:
    -IdentityName Microsoft.MicrosoftEdge -OutputName dosbox-pure-uwp-edge-exact.msix
  WARNING: that exact PFN collides with the preinstalled Edge package. Do not
  install it on the console without checking how WDP resolves same-name packages.

  Installing the spoofed build will NOT replace your normal-identity package
  (different Name => different PFN, separate LocalState). Remove it with its
  own PackageFullName. Never target RetroArch.

  Requires: MakeAppx.exe + signtool.exe (Windows 10/11 SDK).
#>
[CmdletBinding()]
param(
    [string]$SourceMsix = '',
    [string]$IdentityName = 'Microsoft.MicrosoftEdge.DOSBoxPure',
    [string]$Publisher = 'CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, S=Washington, C=US',
    [string]$PfxPath = '',
    [string]$PfxPassword = 'dev',
    [string]$OutDir = '',
    [string]$OutputName = 'dosbox-pure-uwp-edge-spoof.msix'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent

if (-not $SourceMsix) {
    $candidate = Get-ChildItem (Join-Path $repo 'AppPackages') -Recurse -Filter '*.msix' -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $candidate) { throw "No .msix under $repo\AppPackages; build the package first or pass -SourceMsix." }
    $SourceMsix = $candidate.FullName
}
$SourceMsix = (Resolve-Path -LiteralPath $SourceMsix).Path

$sdkRoot = 'C:\Program Files (x86)\Windows Kits\10\bin'
$sdk = Get-ChildItem $sdkRoot -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $sdk) { throw "Windows SDK bin folder not found under $sdkRoot" }
$makeAppx = Join-Path $sdk.FullName 'x64\MakeAppx.exe'
$signtool = Join-Path $sdk.FullName 'x64\signtool.exe'
if (-not (Test-Path $makeAppx)) { throw "MakeAppx not found: $makeAppx" }
if (-not (Test-Path $signtool)) { throw "signtool not found: $signtool" }

$safeId = $IdentityName -replace '[^A-Za-z0-9._-]', '_'
if (-not $PfxPath) { $PfxPath = Join-Path $repo "certs\edge-spoof-$safeId.pfx" }
$cerPath = [IO.Path]::ChangeExtension($PfxPath, '.cer')
if (-not $OutDir) { $OutDir = Join-Path $repo 'dist\edge-spoof' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path $PfxPath -Parent) | Out-Null

if (-not (Test-Path $PfxPath)) {
    Write-Host "Generating self-signed cert for: $Publisher"
    $tmpCert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $Publisher `
        -KeyExportPolicy Exportable -NotAfter (Get-Date).AddYears(10) -CertStoreLocation Cert:\CurrentUser\My
    try {
        $sec = ConvertTo-SecureString -String $PfxPassword -Force -AsPlainText
        Export-PfxCertificate -Cert "Cert:\CurrentUser\My\$($tmpCert.Thumbprint)" -FilePath $PfxPath -Password $sec | Out-Null
        Export-Certificate -Cert "Cert:\CurrentUser\My\$($tmpCert.Thumbprint)" -FilePath $cerPath | Out-Null
        Write-Host "Cert cached: $PfxPath"
    }
    finally {
        Remove-Item "Cert:\CurrentUser\My\$($tmpCert.Thumbprint)" -Force -ErrorAction SilentlyContinue
    }
}

$cert = [System.Security.Cryptography.X509Certificates.X509Certificate2]::new(
    $PfxPath, $PfxPassword, [System.Security.Cryptography.X509Certificates.X509KeyStorageFlags]::EphemeralKeySet)
$certSubject = $cert.Subject
# Manifest Publisher must exactly match cert Subject for signtool/OS binding.
$pubEsc = $certSubject.Replace('&', '&amp;').Replace('"', '&quot;')
$nameEsc = $IdentityName.Replace('&', '&amp;').Replace('"', '&quot;')

$work = Join-Path $env:TEMP ("edge-spoof-" + [guid]::NewGuid().ToString('N'))
$unpacked = Join-Path $work 'unpacked'
try {
    New-Item -ItemType Directory -Force -Path $unpacked | Out-Null

    Write-Host "Unpacking $SourceMsix"
    & $makeAppx unpack /p $SourceMsix /d $unpacked /o | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "MakeAppx unpack failed ($LASTEXITCODE)" }

    $manifestPath = Join-Path $unpacked 'AppxManifest.xml'
    $xml = [IO.File]::ReadAllText($manifestPath)
    $identityMatch = [regex]::Match($xml, '(?s)<Identity\b[^>]*>')
    if (-not $identityMatch.Success) { throw "No <Identity> element in AppxManifest.xml" }
    $identityTag = $identityMatch.Value
    $newIdentityTag = [regex]::Replace($identityTag, '(?i)(\bName\s*=\s*)"[^"]*"', { param($m) $m.Groups[1].Value + '"' + $nameEsc + '"' })
    $newIdentityTag = [regex]::Replace($newIdentityTag, '(?i)(\bPublisher\s*=\s*)"[^"]*"', { param($m) $m.Groups[1].Value + '"' + $pubEsc + '"' })
    $newXml = $xml.Substring(0, $identityMatch.Index) + $newIdentityTag + $xml.Substring($identityMatch.Index + $identityMatch.Length)
    [IO.File]::WriteAllText($manifestPath, $newXml, [Text.UTF8Encoding]::new($false))

    $packed = Join-Path $work 'packed.msix'
    Write-Host "Packing with Identity Name=$IdentityName Publisher=$certSubject"
    & $makeAppx pack /d $unpacked /p $packed /o | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "MakeAppx pack failed ($LASTEXITCODE)" }

    & $signtool sign /fd SHA256 /f $PfxPath /p $PfxPassword $packed | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "signtool sign failed ($LASTEXITCODE)" }

    # Verify the signed artifact: signature identifies cert + manifest carries the new Identity.
    $verifyOut = (& $signtool verify /pa /v $packed 2>&1 | Out-String)
    $issued = ($verifyOut -split "`r?`n" | Where-Object { $_ -match 'Issued to:' } | Select-Object -First 1)
    Write-Host "Signature: $($issued -replace '^\s+', '')"

    $verifyDir = Join-Path $work 'verify'
    & $makeAppx unpack /p $packed /d $verifyDir /o | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "MakeAppx verify-unpack failed ($LASTEXITCODE)" }
    $vxml = [IO.File]::ReadAllText((Join-Path $verifyDir 'AppxManifest.xml'))
    $vId = [regex]::Match($vxml, '(?s)<Identity\b[^>]*>').Value
    if ($vId -notmatch ('\bName\s*=\s*"' + [regex]::Escape($nameEsc) + '"')) { throw "Verify failed: Identity Name not patched. Got: $vId" }
    if ($vId -notmatch ('\bPublisher\s*=\s*"' + [regex]::Escape($pubEsc) + '"')) { throw "Verify failed: Identity Publisher not patched. Got: $vId" }
    Write-Host "Verified unpacked manifest: $($vId -replace '\s+', ' ')"

    $outPath = Join-Path $OutDir $OutputName
    Copy-Item -Force $packed $outPath
    $outCer = Join-Path $OutDir ([IO.Path]::GetFileNameWithoutExtension($OutputName) + '.cer')
    if (Test-Path $cerPath) { Copy-Item -Force $cerPath $outCer }

    Write-Host ""
    Write-Host "Spoof MSIX : $outPath"
    Write-Host "PFX        : $PfxPath"
    Write-Host "CER        : $outCer"
    Write-Host "Cert SHA1  : $($cert.Thumbprint)"
    Write-Host "Install trust cert on Xbox first (CertMgr/Device Portal), then install via WDP."
}
finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
