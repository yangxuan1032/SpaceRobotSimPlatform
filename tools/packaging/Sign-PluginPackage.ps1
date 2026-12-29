#requires -Version 5.1
<#
.SYNOPSIS
    Signs an .srpkg package's checksums.json in minisign-compatible format.

.DESCRIPTION
    An Ed25519 private key is read from a PEM file (OpenSSL). The signature file
    META-INF/signature.minisig contains two signatures, matching minisign:
      line 1: untrusted comment
      line 2: base64(algorithm "Ed" + key id + Ed25519(checksums.json))
      line 3: trusted comment
      line 4: base64(Ed25519(signature64 + trusted comment))
    -KeyId is the 16-hex-digit key id stored in the public key and signature;
    -PublicKeyOut writes the matching minisign public key file.

.PARAMETER Package
    The .srpkg file to sign (modified in place).

.PARAMETER KeyFile
    PEM Ed25519 private key.

.PARAMETER KeyId
    Hex key id (16 characters).

.PARAMETER PublicKeyOut
    Optional path for the minisign-format public key.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [Parameter(Mandatory = $true)][string]$KeyFile,
    [Parameter(Mandatory = $true)][string]$KeyId,
    [string]$PublicKeyOut = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$openssl = 'C:\msys64\ucrt64\bin\openssl.exe'
if (-not (Test-Path -LiteralPath $openssl)) {
    $cmd = Get-Command openssl -ErrorAction SilentlyContinue
    if ($cmd) { $openssl = $cmd.Source } else { throw 'openssl is required' }
}
$keyIdText = $KeyId.Trim()
if ($keyIdText.Length -ne 16) { throw 'KeyId must be 16 hex characters' }
$keyIdBytes = [byte[]]::new(8)
for ($i = 0; $i -lt 8; $i++) {
    $keyIdBytes[$i] = [Convert]::ToByte($keyIdText.Substring($i * 2, 2), 16)
}

$archive = (Resolve-Path -LiteralPath $Package).Path
$temp = Join-Path ([System.IO.Path]::GetTempPath()) ("srsp-sign-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($archive, $temp)
    $checksums = Join-Path $temp 'META-INF/checksums.json'
    if (-not (Test-Path -LiteralPath $checksums)) { throw 'META-INF/checksums.json is missing' }
    # Scratch files live outside the extracted package so they are not rezipped.
    $work = $temp + '-sign'
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $sigFile = Join-Path $work 'sig.bin'
    & $openssl pkeyutl -sign -rawin -inkey $KeyFile -in $checksums -out $sigFile 2>$null
    if ($LASTEXITCODE -ne 0) { throw 'openssl signing failed' }
    $signature = [System.IO.File]::ReadAllBytes($sigFile)
    if ($signature.Length -ne 64) { throw 'Ed25519 signature must be 64 bytes' }

    $trusted = 'file:META-INF/checksums.json'
    $globalInput = Join-Path $work 'global.bin'
    $globalSig = Join-Path $work 'global.sig'
    $combined = [byte[]]::new(64 + [System.Text.Encoding]::UTF8.GetByteCount($trusted))
    [System.Array]::Copy($signature, 0, $combined, 0, 64)
    [System.Text.Encoding]::UTF8.GetBytes($trusted).CopyTo($combined, 64)
    [System.IO.File]::WriteAllBytes($globalInput, $combined)
    & $openssl pkeyutl -sign -rawin -inkey $KeyFile -in $globalInput -out $globalSig 2>$null
    if ($LASTEXITCODE -ne 0) { throw 'openssl global signing failed' }
    $globalBytes = [System.IO.File]::ReadAllBytes($globalSig)

    $line2 = [byte[]]::new(2 + 8 + 64)
    $line2[0] = [byte][char]'E'; $line2[1] = [byte][char]'d'
    [System.Array]::Copy($keyIdBytes, 0, $line2, 2, 8)
    [System.Array]::Copy($signature, 0, $line2, 10, 64)
    $lines = @(
        'untrusted comment: signature from srsp package signer',
        [Convert]::ToBase64String($line2),
        ("trusted comment: " + $trusted),
        [Convert]::ToBase64String($globalBytes)
    )
    Set-Content -LiteralPath (Join-Path $temp 'META-INF/signature.minisig') -Value $lines -Encoding ASCII

    if ($PublicKeyOut) {
        $pubDer = Join-Path $work 'pub.der'
        & $openssl pkey -in $KeyFile -pubout -outform DER -out $pubDer 2>$null
        if ($LASTEXITCODE -ne 0) { throw 'openssl public key extraction failed' }
        $der = [System.IO.File]::ReadAllBytes($pubDer)
        $raw = $der[($der.Length - 32)..($der.Length - 1)]
        $pubLine = [byte[]]::new(2 + 8 + 32)
        $pubLine[0] = [byte][char]'E'; $pubLine[1] = [byte][char]'d'
        [System.Array]::Copy($keyIdBytes, 0, $pubLine, 2, 8)
        [System.Array]::Copy([byte[]]$raw, 0, $pubLine, 10, 32)
        $pubLines = @(
            ("untrusted comment: minisign public key " + $keyIdText.ToUpperInvariant()),
            [Convert]::ToBase64String($pubLine)
        )
        Set-Content -LiteralPath $PublicKeyOut -Value $pubLines -Encoding ASCII
    }

    $zipTemp = $archive + '.tmp.zip'
    if (Test-Path -LiteralPath $zipTemp) { Remove-Item -LiteralPath $zipTemp -Force }
    Compress-Archive -Path (Join-Path $temp '*') -DestinationPath $zipTemp -CompressionLevel Optimal
    Move-Item -LiteralPath $zipTemp -Destination $archive -Force
    Write-Host ("signed: {0} key={1}" -f $archive, $keyIdText.ToLowerInvariant())
}
finally {
    foreach ($path in @($temp, ($temp + '-sign'))) {
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}
