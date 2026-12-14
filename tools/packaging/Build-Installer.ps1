#requires -Version 5.1
<#
.SYNOPSIS
    Builds the Windows installer from a staged package.

.DESCRIPTION
    Wraps Inno Setup so the installer step is one command once the tool exists.
    The script validates the staging tree, locates iscc (PATH or ISCC_PATH),
    compiles srsp.iss and reports the produced executable.

    Exit codes: 0 success, 1 invalid stage, 2 Inno Setup missing, 3 compile
    failure. Missing tooling is a distinct code so CI can tell "not installed"
    from "broken".

.PARAMETER StageDir
    Staging root produced by Pack-Srsp.ps1 (holds srsp-cli.exe).

.PARAMETER Version
    Version string passed to the installer.

.PARAMETER OutDir
    Destination for the setup executable.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$StageDir,
    [string]$Version = '0.1.0',
    [string]$OutDir = '',
    [switch]$PerUser
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$stage = (Resolve-Path -LiteralPath $StageDir).Path
if (-not $OutDir) {
    $OutDir = Join-Path $root 'dist'
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

foreach ($required in @('srsp-cli.exe', 'srsp-studio.exe', 'srsp-package.json')) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $required))) {
        Write-Host ("invalid stage: missing {0}" -f $required) -ForegroundColor Red
        exit 1
    }
}

$candidates = @()
if ($env:ISCC_PATH) { $candidates += $env:ISCC_PATH }
$candidates += @(
    (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
    (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe'),
    (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe')
)
$iscc = $candidates | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if (-not $iscc) {
    Write-Host 'Inno Setup 6 is not installed.' -ForegroundColor Yellow
    Write-Host '  install: winget install JRSoftware.InnoSetup'
    Write-Host '  or set ISCC_PATH to ISCC.exe'
    exit 2
}

$script = Join-Path $PSScriptRoot 'srsp.iss'
$arguments = @(
    "/DStageDir=$stage",
    "/DVersion=$Version",
    "/O$OutDir"
)
if ($PerUser) {
    $arguments += '/DPerUser=1'
}
& $iscc @arguments $script
if ($LASTEXITCODE -ne 0) {
    Write-Host ("iscc failed with exit code {0}" -f $LASTEXITCODE) -ForegroundColor Red
    exit 3
}

$suffix = if ($PerUser) { 'user-setup' } else { 'setup' }
$setup = Join-Path $OutDir ("srsp-{0}-win64-{1}.exe" -f $Version, $suffix)
if (-not (Test-Path -LiteralPath $setup)) {
    Write-Host ("iscc succeeded but {0} is missing" -f $setup) -ForegroundColor Red
    exit 3
}
Write-Host ("installer: {0}" -f $setup)
