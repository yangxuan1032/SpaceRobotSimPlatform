#requires -Version 5.1
<#
.SYNOPSIS
    Builds two plugin versions, installs both and verifies rollback keeps two.

.DESCRIPTION
    Used by integration.plugin_package_rollback: 0.1.0 then 0.1.1 installed,
    both version directories exist, installed.json records active/previous,
    and -Rollback swaps them.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PluginDir,
    [Parameter(Mandatory = $true)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$new = Join-Path $PSScriptRoot 'New-PluginPackage.ps1'
$check = Join-Path $PSScriptRoot 'Test-PluginPackage.ps1'
if (Test-Path -LiteralPath $OutDir) {
    Remove-Item -LiteralPath $OutDir -Recurse -Force
}
$root = Join-Path $OutDir 'install'
foreach ($version in @('0.1.0', '0.1.1')) {
    & $new -PluginDir $PluginDir -OutDir $OutDir -PackageVersion $version | Out-Null
    $package = Join-Path $OutDir ("org.srsp.examples.hello-{0}.srpkg" -f $version)
    & $check -Package $package -AllowUnsigned -InstallRoot $root | Out-Null
}
$versions = Get-ChildItem -LiteralPath (Join-Path $root 'org.srsp.examples.hello') -Directory |
    ForEach-Object { $_.Name } | Sort-Object
if (($versions -join ',') -ne '0.1.0,0.1.1') {
    throw "expected two version directories, got: $($versions -join ',')"
}
$state = Get-Content -LiteralPath (Join-Path $root 'installed.json') -Raw | ConvertFrom-Json
$entry = $state.'org.srsp.examples.hello'
if ($entry.active -ne '0.1.1' -or $entry.previous -ne '0.1.0') {
    throw "unexpected installed state: active=$($entry.active) previous=$($entry.previous)"
}
& $check -InstallRoot $root -Rollback org.srsp.examples.hello | Out-Null
$state = Get-Content -LiteralPath (Join-Path $root 'installed.json') -Raw | ConvertFrom-Json
$entry = $state.'org.srsp.examples.hello'
if ($entry.active -ne '0.1.0' -or $entry.previous -ne '0.1.1') {
    throw "rollback did not swap: active=$($entry.active) previous=$($entry.previous)"
}
Write-Host 'PASS: plugin rollback keeps two versions'
