#requires -Version 5.1
<#
.SYNOPSIS
    End-to-end signature check for .srpkg packages.

.DESCRIPTION
    Generates an Ed25519 key with OpenSSL, builds the hello plugin package,
    signs it, verifies with the public key, and asserts that a tampered package
    is rejected.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PluginDir,
    [Parameter(Mandatory = $true)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$openssl = 'C:\msys64\ucrt64\bin\openssl.exe'
if (-not (Test-Path -LiteralPath $openssl)) {
    $cmd = Get-Command openssl -ErrorAction SilentlyContinue
    if ($cmd) { $openssl = $cmd.Source } else { throw 'openssl is required' }
}
if (Test-Path -LiteralPath $OutDir) { Remove-Item -LiteralPath $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$key = Join-Path $OutDir 'key.pem'
& $openssl genpkey -algorithm ED25519 -out $key 2>$null | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'openssl key generation failed' }

$new = Join-Path $PSScriptRoot 'New-PluginPackage.ps1'
$check = Join-Path $PSScriptRoot 'Test-PluginPackage.ps1'
$sign = Join-Path $PSScriptRoot 'Sign-PluginPackage.ps1'
& $new -PluginDir $PluginDir -OutDir $OutDir | Out-Null
$package = Join-Path $OutDir 'org.srsp.examples.hello-0.1.0.srpkg'
$public = Join-Path $OutDir 'hello.pub'
& $sign -Package $package -KeyFile $key -KeyId '0102030405060708' -PublicKeyOut $public | Out-Null
& $check -Package $package -PublicKey $public | Out-Null

$tampered = Join-Path $OutDir 'tampered.srpkg'
Copy-Item -LiteralPath $package -Destination $tampered -Force
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($tampered, 'Update')
try {
    [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
        $zip, (Join-Path $PluginDir 'plugin.json'), 'extra.txt') | Out-Null
}
finally {
    $zip.Dispose()
}
$rejected = $false
try {
    & $check -Package $tampered -PublicKey $public | Out-Null
}
catch {
    $rejected = $true
}
if (-not $rejected) { throw 'a tampered package was accepted' }
Write-Host 'PASS: plugin signature verified and tampering rejected'
