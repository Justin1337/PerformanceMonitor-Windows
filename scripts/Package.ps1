#requires -Version 7.0
# Package the exact release binaries that passed validation.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tag,
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-Fa-f]{40}$')][string]$SigningThumbprint,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\artifacts')
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$header = Get-Content -LiteralPath "$root\Version.h" -Raw
$parts = foreach ($key in 'MAJOR','MINOR','PATCH') {
    $field = [regex]::Matches($header, "(?m)^#define LM_$key (0|[1-9][0-9]{0,4})\s*$")
    if ($field.Count -ne 1 -or [int]$field[0].Groups[1].Value -gt 65535) { throw "Invalid version field $key." }
    $field[0].Groups[1].Value
}
$version = $parts -join '.'
if ($Tag -cne "v$version") { throw 'The tag must match Version.h.' }
$folder = Join-Path $OutputDirectory $Tag
if (Test-Path -LiteralPath $folder) { throw "Output folder already exists at $folder." }

# Windows CNG stores the RSA public exponent and modulus after a six-DWORD header.
function Get-ReleasePublicKey([Security.Cryptography.RSA]$Key) {
    if (!$Key -or $Key.KeySize -lt 3072) { throw 'An RSA key of at least 3072 bits is required.' }
    $pub = $Key.ExportParameters($false)
    [byte[]]$blob = @()
    foreach ($n in @(0x31415352,$Key.KeySize,$pub.Exponent.Length,$pub.Modulus.Length,0,0)) {
        $blob += [BitConverter]::GetBytes([int]$n)
    }
    return [Convert]::ToBase64String($blob + $pub.Exponent + $pub.Modulus)
}

$cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$SigningThumbprint"
$rsa = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($cert)
try {
    $pin = Get-ReleasePublicKey $rsa
    if ((Get-Content "$root\UpdateKey.h") -cnotcontains ('#define LM_RELEASE_KEY "' + $pin + '"')) {
        throw 'The certificate does not match the public key in UpdateKey.h.'
    }
    $padding = [Security.Cryptography.RSASignaturePadding]::Pkcs1
    $assets = @{}
    foreach ($platform in 'x64','x86') {
        $x64 = $platform -eq 'x64'
        $bin = if ($x64) { "$root\x64\Release\Monitoring.exe" } else { "$root\Release\Monitoring.exe" }
        $file = Get-Item -LiteralPath $bin
        $info = $file.VersionInfo
        if ($info.ProductName -cne 'PerformanceMonitor-Windows' -or $info.FileVersion -cne $version -or
            $info.ProductVersion -cne $version -or $info.IsDebug) { throw "Unexpected product or version in $bin." }
        $bytes = [IO.File]::ReadAllBytes($bin)
        $offset = [BitConverter]::ToInt32($bytes,60)
        $machine = if ($x64) { 0x8664 } else { 0x14c }
        if ([BitConverter]::ToUInt16($bytes,$offset+4) -ne $machine -or $bytes.Length -gt 64MB -or
            ![Text.Encoding]::ASCII.GetString($bytes).Contains($pin)) { throw "Unexpected architecture, size or key in $bin." }

        $name = "PerformanceMonitor-Windows-$Tag-win-$platform.exe"
        $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
        # The updater expects seven ASCII lines including a final LF.
        $manifest = [Text.Encoding]::ASCII.GetBytes((@('LM1','PerformanceMonitor-Windows',$Tag,$platform,
            $name,$bytes.Length,$hash,'') -join [char]10))
        $signature = $rsa.SignData($manifest,'SHA256',$padding)
        if (!$rsa.VerifyData($manifest,$signature,'SHA256',$padding)) { throw 'Manifest verification failed.' }
        $assets[$name] = $bytes
        $assets["$name.manifest.txt"] = $manifest
        $assets["$name.sig"] = $signature
        "$hash  $name"
    }
    New-Item -ItemType Directory -Path $folder | Out-Null
    foreach ($name in $assets.Keys) { [IO.File]::WriteAllBytes((Join-Path $folder $name),$assets[$name]) }
} finally {
    if ($rsa) { $rsa.Dispose() }
    $cert.Dispose()
}
