#requires -Version 5.1
<#
.SYNOPSIS
    Covers srsp-cli plugin install with unsigned and signed packages.

.DESCRIPTION
    Builds two packages (0.1.0 unsigned, 0.1.1 signed), checks that the unsigned
    package needs --allow-unsigned, installs both, and verifies list shows the
    active/previous versions.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Cli,
    [Parameter(Mandatory = $true)][string]$PluginDir,
    [Parameter(Mandatory = $true)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath 'C:\msys64\ucrt64\bin') {
    $env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
}
Set-StrictMode -Version Latest

if (Test-Path -LiteralPath $OutDir) { Remove-Item -LiteralPath $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$root = Join-Path $OutDir 'root'
$new = Join-Path $PSScriptRoot 'New-PluginPackage.ps1'
$sign = Join-Path $PSScriptRoot 'Sign-PluginPackage.ps1'

& $new -PluginDir $PluginDir -OutDir $OutDir | Out-Null
$unsigned = Join-Path $OutDir 'org.srsp.examples.hello-0.1.0.srpkg'

# Unsigned without --allow-unsigned must fail.
$failed = $false
try {
    & $Cli plugin install $unsigned --install-root $root 2>$null | Out-Null
}
catch {
    $failed = $true
}
if ($LASTEXITCODE -eq 0) { $failed = $true }
if (-not $failed) { throw 'unsigned package was accepted without --allow-unsigned' }

& $Cli plugin install $unsigned --allow-unsigned --install-root $root | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $root 'org.srsp.examples.hello/0.1.0/plugin.json'))) {
    throw 'unsigned install with --allow-unsigned failed'
}

& $new -PluginDir $PluginDir -OutDir $OutDir -PackageVersion 0.1.1 | Out-Null
$signed = Join-Path $OutDir 'org.srsp.examples.hello-0.1.1.srpkg'
$key = Join-Path $OutDir 'key.pem'
$openssl = 'C:\msys64\ucrt64\bin\openssl.exe'
if (-not (Test-Path -LiteralPath $openssl)) {
    $found = Get-Command openssl -ErrorAction SilentlyContinue
    if ($found) { $openssl = $found.Source } else { throw 'openssl is required' }
}
& $openssl genpkey -algorithm ED25519 -out $key 2>$null | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'openssl key generation failed' }
$public = Join-Path $OutDir 'hello.pub'
& $sign -Package $signed -KeyFile $key -KeyId '0102030405060708' -PublicKeyOut $public | Out-Null

# Signed without a public key must fail; with the key it installs.
try {
    & $Cli plugin install $signed --install-root $root 2>$null | Out-Null
}
catch {
}
if ($LASTEXITCODE -eq 0) { throw 'signed package was accepted without a public key' }
& $Cli plugin install $signed --public-key $public --install-root $root | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'signed install failed' }

$list = (& $Cli plugin list --install-root $root 2>&1) -join "`n"
if ($list -notmatch 'plugin org\.srsp\.examples\.hello active=0\.1\.1 previous=0\.1\.0') {
    throw "unexpected list output after install: $list"
}
Write-Host 'PASS: cli plugin install verifies and switches versions'
