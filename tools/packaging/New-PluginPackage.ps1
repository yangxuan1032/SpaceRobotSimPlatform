#requires -Version 5.1
<#
.SYNOPSIS
    Builds an .srpkg plugin archive from a plugin directory.

.DESCRIPTION
    Wraps the plugin directory (plugin.json + binaries) into a zip container with
    META-INF/checksums.json holding a SHA-256 per file. Signing (minisign) is not
    implemented yet; Test-PluginPackage.ps1 requires -AllowUnsigned.

.PARAMETER PluginDir
    Directory holding plugin.json (the build's plugins/<id> folder).

.PARAMETER OutDir
    Destination directory for the .srpkg.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PluginDir,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$PackageVersion = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$source = (Resolve-Path -LiteralPath $PluginDir).Path
$manifest = Join-Path $source 'plugin.json'
if (-not (Test-Path -LiteralPath $manifest)) {
    throw "plugin.json is missing in $source"
}
$document = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
$id = [string]$document.id
$version = [string]$document.version
if (-not $id -or -not $version) {
    throw "plugin.json needs id and version"
}
if ($PackageVersion) {
    $version = $PackageVersion
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$out = [System.IO.Path]::GetFullPath($OutDir)
$stage = Join-Path $out 'plugin-stage'
if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $stage | Out-Null

Get-ChildItem -LiteralPath $source -Recurse -File | ForEach-Object {
    $relative = $_.FullName.Substring($source.Length).TrimStart('\', '/')
    $target = Join-Path $stage $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath $_.FullName -Destination $target -Force
}
if ($PackageVersion) {
    # Rewrite the staged manifest so the archive is self-consistent.
    $document.version = $version
    $document | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $stage 'plugin.json') -Encoding UTF8
}
$meta = Join-Path $stage 'META-INF'
New-Item -ItemType Directory -Force -Path $meta | Out-Null
$files = @()
Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName | ForEach-Object {
    $relative = $_.FullName.Substring($stage.Length).TrimStart('\', '/') -replace '\\', '/'
    $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $files += [pscustomobject]@{ path = $relative; sha256 = $hash; bytes = $_.Length }
}
[pscustomobject]@{ schema = 'srsp.checksums/1'; files = $files } |
    ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $meta 'checksums.json') -Encoding UTF8

$archive = Join-Path $out ("{0}-{1}.srpkg" -f $id, $version)
if (Test-Path -LiteralPath $archive) {
    Remove-Item -LiteralPath $archive -Force
}
# Compress-Archive (Windows PowerShell 5.1) rejects non-zip extensions, so
# compress to a temporary .zip and rename it to .srpkg.
$zipTemp = $archive + '.zip'
if (Test-Path -LiteralPath $zipTemp) {
    Remove-Item -LiteralPath $zipTemp -Force
}
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zipTemp -CompressionLevel Optimal
Move-Item -LiteralPath $zipTemp -Destination $archive -Force
Write-Host ("plugin package: {0}" -f $archive)
Write-Host ("id={0} version={1} files={2}" -f $id, $version, $files.Count)
