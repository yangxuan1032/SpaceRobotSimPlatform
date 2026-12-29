#requires -Version 5.1
<#
.SYNOPSIS
    Covers srsp-cli plugin list / rollback with a fresh install root each run.

.DESCRIPTION
    Writes installed.json, runs list, rollback and list again, asserting the
    printed lines. The fixture is rewritten on every run so the test is
    idempotent.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Cli,
    [Parameter(Mandatory = $true)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (Test-Path -LiteralPath $OutDir) { Remove-Item -LiteralPath $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $OutDir 'org.srsp.examples.hello/0.1.0') | Out-Null
$state = '{"org.srsp.examples.hello":{"active":"0.1.1","previous":"0.1.0"}}'
Set-Content -LiteralPath (Join-Path $OutDir 'installed.json') -Value $state -Encoding ASCII

$list1 = (& $Cli plugin list --install-root $OutDir 2>&1) -join "`n"
if ($list1 -notmatch 'plugin org\.srsp\.examples\.hello active=0\.1\.1 previous=0\.1\.0') {
    throw "unexpected list output: $list1"
}
$rollback = (& $Cli plugin rollback org.srsp.examples.hello --install-root $OutDir 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $rollback -notmatch 'rolled back: org\.srsp\.examples\.hello 0\.1\.1 -> 0\.1\.0') {
    throw "unexpected rollback output: $rollback"
}
$list2 = (& $Cli plugin list --install-root $OutDir 2>&1) -join "`n"
if ($list2 -notmatch 'plugin org\.srsp\.examples\.hello active=0\.1\.0 previous=0\.1\.1') {
    throw "unexpected list output after rollback: $list2"
}
New-Item -ItemType Directory -Force -Path (Join-Path $OutDir 'org.srsp.examples.hello/0.1.2') | Out-Null
$enable = (& $Cli plugin enable org.srsp.examples.hello 0.1.2 --install-root $OutDir 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $enable -notmatch 'enabled: org\.srsp\.examples\.hello 0\.1\.2') {
    throw "unexpected enable output: $enable"
}
$list3 = (& $Cli plugin list --install-root $OutDir 2>&1) -join "`n"
if ($list3 -notmatch 'plugin org\.srsp\.examples\.hello active=0\.1\.2 previous=0\.1\.0') {
    throw "unexpected list output after enable: $list3"
}
Write-Host 'PASS: cli plugin list, rollback and enable'
