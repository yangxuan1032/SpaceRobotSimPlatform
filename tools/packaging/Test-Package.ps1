#requires -Version 5.1
<#
.SYNOPSIS
    Exercises an unpacked SRSP package with a sanitised environment.

.DESCRIPTION
    Approximates a clean machine: child processes run with PATH limited to
    System32, so any dependency on the build host (MSYS2, Qt prefix) surfaces as
    a start failure. Checks the runtime files, the CLI and a headless studio
    snapshot.

    This is not a substitute for a real clean VM: it cannot prove that a fresh
    Windows install lacks a component, only that the package does not rely on
    this machine's PATH.

.PARAMETER StageDir
    Unpacked package root (the directory holding srsp-cli.exe).

.PARAMETER OutDir
    Directory for the snapshot written by the studio check.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$StageDir,
    [Parameter(Mandatory = $true)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$stage = (Resolve-Path -LiteralPath $StageDir).Path
Set-Location $stage
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$out = (Resolve-Path -LiteralPath $OutDir).Path

$failures = New-Object System.Collections.Generic.List[string]
function Check([string]$name, [scriptblock]$test) {
    Write-Host ("== {0}" -f $name)
    if (-not (& $test)) {
        $failures.Add($name)
        Write-Host ("FAILED: {0}" -f $name) -ForegroundColor Red
    }
}

$required = @(
    'srsp-cli.exe', 'srsp-studio.exe', 'libsrsp_core.dll',
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll',
    'platforms\qwindows.dll',
    'libstdc++-6.dll', 'libgcc_s_seh-1.dll', 'libwinpthread-1.dll'
)
Check 'runtime files' {
    $missing = @()
    foreach ($file in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $stage $file))) {
            $missing += $file
        }
    }
    if ($missing.Count -gt 0) {
        Write-Host ("missing: {0}" -f ($missing -join ', ')) -ForegroundColor Red
        return $false
    }
    return $true
}

# Child processes see only System32; the package must supply everything else.
$cleanPath = "$env:SystemRoot\System32;$env:SystemRoot"

# Diagnostics: list imports of the staged binaries that are neither staged nor system DLLs.
  $objdump = Get-Command objdump.exe -ErrorAction SilentlyContinue
  if ($objdump) {
      $stageNames = @{}
      Get-ChildItem -LiteralPath $stage -File | ForEach-Object { $stageNames[$_.Name.ToLowerInvariant()] = $true }
      foreach ($binary in @('srsp-cli.exe', 'srsp-studio.exe')) {
          $imports = & $objdump.Source -p (Join-Path $stage $binary)
          $missingImports = @()
          foreach ($line in $imports) {
              if ($line -match 'DLL Name:\s*(.+)$') {
                  $name = $Matches[1].Trim()
                  if ($stageNames.ContainsKey($name.ToLowerInvariant())) { continue }
                  if (Test-Path -LiteralPath (Join-Path "$env:SystemRoot\System32" $name)) { continue }
                  $missingImports += $name
              }
          }
          Write-Host ("  missing imports for {0}: {1}" -f $binary, $(if ($missingImports.Count) { $missingImports -join ', ' } else { 'none' }))
      }
  }
  else {
      Write-Host '  objdump not available for import diagnostics'
  }

  function Invoke-Clean([string]$exe, [string[]]$arguments) {
      $savedPath = $env:PATH
      $savedError = $ErrorActionPreference
      try {
          $env:PATH = $cleanPath
          $ErrorActionPreference = 'Continue'
          $global:LASTEXITCODE = 0
          $output = & $exe @arguments 2>&1
          $code = $LASTEXITCODE
      }
      finally {
          $env:PATH = $savedPath
          $ErrorActionPreference = $savedError
      }
      return @{ Output = ($output -join ' '); Code = $code }
  }

  $cli = Join-Path $stage 'srsp-cli.exe'
  Check 'cli starts without the build PATH' {
      $result = Invoke-Clean $cli @('version')
      Write-Host ("  {0}" -f $result.Output)
      return ($result.Code -eq 0) -and ($result.Output -match 'srsp')
  }

  Check 'cli steps an assembly without the build PATH' {
      $model = Join-Path $stage 'examples/models/arm6.srm.json'
      $result = Invoke-Clean $cli @('world', '--model', $model, '--steps', '3', '--law', 'pid', '--target', '0.2')
      Write-Host ("  {0}" -f $result.Output)
      return ($result.Code -eq 0) -and ($result.Output -match 'world steps=3')
  }

  Check 'studio renders a snapshot without the build PATH' {
      $png = Join-Path $out 'package-snapshot.png'
      if (Test-Path -LiteralPath $png) { Remove-Item -LiteralPath $png -Force }
      $studio = Join-Path $stage 'srsp-studio.exe'
      $savedQpa = $env:QT_QPA_PLATFORM
      try {
          $env:QT_QPA_PLATFORM = 'offscreen'
          $result = Invoke-Clean $studio @('--snapshot', $png, '--renderer', 'qt')
      }
      finally {
          if ($null -eq $savedQpa) { Remove-Item Env:QT_QPA_PLATFORM -ErrorAction SilentlyContinue }
          else { $env:QT_QPA_PLATFORM = $savedQpa }
      }
      Write-Host ("  {0}" -f $result.Output)
      return ($result.Code -eq 0) -and (Test-Path -LiteralPath $png) -and ((Get-Item $png).Length -gt 0)
  }
Write-Host ''
if ($failures.Count -gt 0) {
    Write-Host ("runtime checks FAILED: {0}" -f ($failures -join ', ')) -ForegroundColor Red
    exit 1
}
Write-Host 'runtime checks passed' -ForegroundColor Green
Write-Host ("snapshot: {0}" -f (Join-Path $out 'package-snapshot.png'))
exit 0
