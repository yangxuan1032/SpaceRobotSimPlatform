#requires -Version 5.1
<#
.SYNOPSIS
    Builds a relocatable SRSP package from a configured build tree.

.DESCRIPTION
    Copies the applications, plugins, examples and documentation into a staging
    directory, writes srsp-package.json with a SHA-256 per file, verifies every
    hash and optionally compresses the result.

    The package is relocatable: paths are relative to the staging root, so the
    archive can be unpacked anywhere. The Qt runtime is not bundled here; the
    installer stage adds it on Windows.

.PARAMETER BuildDir
    Configured build directory (the one containing bin/ and plugins/).

.PARAMETER OutDir
    Destination directory for the staging tree, manifest and archive.

.PARAMETER Version
    Version string written into the manifest and the archive name.

.PARAMETER Check
    Package, then verify every manifest hash before finishing.

.EXAMPLE
    pwsh -File tools/packaging/Pack-Srsp.ps1 -BuildDir build/win-ucrt64-release -OutDir dist -Version 0.1.0 -Check
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$Version = '0.1.0',
    [switch]$Check,
    [switch]$SkipQt,
    [string]$MsysBin = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$out = [System.IO.Path]::GetFullPath($OutDir)
$stage = Join-Path $out 'stage'

if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $stage | Out-Null

function Copy-Tree([string]$source, [string]$target) {
    if (-not (Test-Path -LiteralPath $source)) {
        return 0
    }
    New-Item -ItemType Directory -Force -Path $target | Out-Null
    $count = 0
    Get-ChildItem -LiteralPath $source -Recurse -File | ForEach-Object {
        $relative = $_.FullName.Substring($source.Length).TrimStart('\', '/')
        $destination = Join-Path $target $relative
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
        Copy-Item -LiteralPath $_.FullName -Destination $destination -Force
        $count++
    }
    return $count
}

$applications = @('srsp-cli.exe', 'srsp-studio.exe')
$bin = Join-Path $build 'bin'
foreach ($app in $applications) {
    $path = Join-Path $bin $app
    if (-not (Test-Path -LiteralPath $path)) {
        throw "missing application: $path"
    }
    Copy-Item -LiteralPath $path -Destination (Join-Path $stage $app) -Force
}

# Runtime: windeployqt copies the Qt libraries and plugins; the compiler runtime
# comes from the same prefix. Without it the staged studio cannot start.
$qtRuntime = 'skipped'
if (-not $MsysBin) {
    $MsysBin = 'C:\msys64\ucrt64\bin'
    $hasQtTool = (Test-Path -LiteralPath (Join-Path $MsysBin 'windeployqt.exe')) -or
                 (Test-Path -LiteralPath (Join-Path $MsysBin 'windeployqt6.exe'))
    if (-not $hasQtTool) {
        foreach ($probe in @('windeployqt.exe', 'windeployqt6.exe', 'gcc.exe', 'objdump.exe')) {
            $found = Get-Command $probe -ErrorAction SilentlyContinue
            if ($found) {
                $candidate = Split-Path -Parent $found.Source
                if ((Test-Path -LiteralPath (Join-Path $candidate 'windeployqt.exe')) -or
                    (Test-Path -LiteralPath (Join-Path $candidate 'windeployqt6.exe'))) {
                    $MsysBin = $candidate
                    break
                }
            }
        }
    }
}
$msysBin = $MsysBin
if (-not $SkipQt) {
    $windeploy = Join-Path $msysBin 'windeployqt.exe'
    if (-not (Test-Path -LiteralPath $windeploy)) {
        $windeploy = Join-Path $msysBin 'windeployqt6.exe'
    }
    if (Test-Path -LiteralPath $windeploy) {
        & $windeploy '--no-translations' '--no-system-d3d-compiler' '--no-opengl-sw' '--dir' $stage (Join-Path $stage 'srsp-studio.exe') | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw "windeployqt failed with exit code $LASTEXITCODE"
        }
        $qtRuntime = 'windeployqt'
    }
    foreach ($dll in @('libstdc++-6.dll', 'libgcc_s_seh-1.dll', 'libwinpthread-1.dll', 'libssp-0.dll', 'zlib1.dll')) {
        $source = Join-Path $msysBin $dll
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination $stage -Force
        }
    }
}

$pluginCount = Copy-Tree (Join-Path $build 'plugins') (Join-Path $stage 'plugins')

# Resolve the import closure of every staged binary. Copying only the compiler
# runtime misses project DLLs (libsrsp_core) and third-party ones (gRPC,
# protobuf, abseil); this walks imports and copies what the build or the MSYS2
# prefix provides. Anything else is assumed to be a Windows system DLL.
$objdump = Join-Path $msysBin 'objdump.exe'
if (Test-Path -LiteralPath $objdump) {
    $searchDirs = @($bin, $msysBin)
    $pending = New-Object System.Collections.Generic.Queue[string]
    $seen = @{}
    Get-ChildItem -LiteralPath $stage -Recurse -File | Where-Object { $_.Extension -eq '.exe' -or $_.Extension -eq '.dll' } | ForEach-Object {
        $pending.Enqueue($_.FullName)
    }
    while ($pending.Count -gt 0) {
        $current = $pending.Dequeue()
        if ($seen.ContainsKey($current)) { continue }
        $seen[$current] = $true
        $lines = & cmd /c "`"$objdump`" -p `"$current`" 2>nul"
        foreach ($line in $lines) {
            if ($line -notmatch 'DLL Name:\s*(.+)$') { continue }
            $name = $Matches[1].Trim()
            $target = Join-Path $stage $name
            if (Test-Path -LiteralPath $target) { continue }
            foreach ($dir in $searchDirs) {
                $candidate = Join-Path $dir $name
                if (Test-Path -LiteralPath $candidate) {
                    Copy-Item -LiteralPath $candidate -Destination $target -Force
                    $pending.Enqueue($target)
                    break
                }
            }
        }
    }
} else {
    Write-Host 'warning: objdump not found; dependency closure skipped' -ForegroundColor Yellow
}
$modelCount = Copy-Tree (Join-Path $root 'examples/models') (Join-Path $stage 'examples/models')
# Explicit project DLL: the import walk normally copies it from the build,
# but keep this guard so a closure miss cannot leave the CLI unrunnable.
$coreDll = Join-Path $bin 'libsrsp_core.dll'
if ((Test-Path -LiteralPath $coreDll) -and -not (Test-Path -LiteralPath (Join-Path $stage 'libsrsp_core.dll'))) {
    Copy-Item -LiteralPath $coreDll -Destination $stage -Force
}
$componentCount = Copy-Tree (Join-Path $root 'examples/components') (Join-Path $stage 'examples/components')

foreach ($doc in @('README.md', 'LICENSE')) {
    $source = Join-Path $root $doc
    if (Test-Path -LiteralPath $source) {
        Copy-Item -LiteralPath $source -Destination (Join-Path $stage $doc) -Force
    }
}
$docCount = Copy-Tree (Join-Path $root 'docs') (Join-Path $stage 'docs')

$commit = ''
try {
    $commit = (& git -C $root rev-parse --short HEAD 2>$null)
} catch {
    $commit = 'unknown'
}

$files = @()
Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName | ForEach-Object {
    $relative = $_.FullName.Substring($stage.Length).TrimStart('\', '/') -replace '\\', '/'
    $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $files += [pscustomobject]@{ path = $relative; sha256 = $hash; bytes = $_.Length }
}

$manifest = [pscustomobject]@{
    schema  = 'srsp.package/1'
    version = $Version
    commit  = $commit.Trim()
    platform = 'windows-x86_64'
    qt_runtime = $qtRuntime
    files   = $files
}
$manifestPath = Join-Path $stage 'srsp-package.json'
$manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $manifestPath -Encoding UTF8

$failures = @()
if ($Check) {
    $loaded = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    foreach ($entry in $loaded.files) {
        $target = Join-Path $stage ($entry.path -replace '/', [System.IO.Path]::DirectorySeparatorChar)
        if (-not (Test-Path -LiteralPath $target)) {
            $failures += "missing: $($entry.path)"
            continue
        }
        $actual = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual -ne $entry.sha256) {
            $failures += "hash mismatch: $($entry.path)"
        }
    }
    if ($failures.Count -gt 0) {
        $failures | ForEach-Object { Write-Host $_ -ForegroundColor Red }
        throw "package self-check failed"
    }
}

$archive = Join-Path $out ("srsp-{0}-win64.zip" -f $Version)
if (Test-Path -LiteralPath $archive) {
    Remove-Item -LiteralPath $archive -Force
}
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $archive -CompressionLevel Optimal

Write-Host ("package: {0}" -f $archive)
Write-Host ("files: {0} plugins: {1} models: {2} components: {3} docs: {4}" -f $files.Count, $pluginCount, $modelCount, $componentCount, $docCount)
Write-Host ("commit: {0} version: {1} runtime: {2}" -f $manifest.commit, $Version, $qtRuntime)
if ($Check) {
    Write-Host 'self-check: passed'
}
