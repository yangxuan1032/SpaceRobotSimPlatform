#requires -Version 5.1
<#
.SYNOPSIS
    Verifies, installs, or rolls back an .srpkg plugin archive.

.DESCRIPTION
    Without -Rollback: extracts the archive to a temporary directory, checks
    plugin.json, verifies every META-INF/checksums.json entry and that the
    archive holds no extra files, then optionally installs to
    <InstallRoot>/<id>/<version>. The install keeps the active and previous
    version directories (two in total) and records them in installed.json.

    With -Rollback <id>: swaps the active and previous versions recorded in
    installed.json.

    Signatures are not implemented: an unsigned package is accepted only with
    -AllowUnsigned.

.PARAMETER Package
    The .srpkg file (required unless -Rollback is used).

.PARAMETER InstallRoot
    Install root; holds <id>/<version>/ directories and installed.json.

.PARAMETER AllowUnsigned
    Accepts a package without a META-INF/signature.minisig.

.PARAMETER Rollback
    Plugin id whose active and previous versions are swapped.
#>
[CmdletBinding()]
param(
    [string]$Package = '',
    [string]$InstallRoot = '',
    [switch]$AllowUnsigned,
    [string]$PublicKey = '',
    [string]$Rollback = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($Rollback) {
    if (-not $InstallRoot) {
        throw "-Rollback needs -InstallRoot"
    }
    $installedPath = Join-Path ([System.IO.Path]::GetFullPath($InstallRoot)) 'installed.json'
    if (-not (Test-Path -LiteralPath $installedPath)) {
        throw "installed.json is missing in $InstallRoot"
    }
    $installed = @{}
    $existing = Get-Content -LiteralPath $installedPath -Raw | ConvertFrom-Json
    foreach ($property in $existing.PSObject.Properties) {
        $installed[$property.Name] = $property.Value
    }
    if (-not $installed.ContainsKey($Rollback)) {
        throw "plugin $Rollback is not installed"
    }
    $entry = $installed[$Rollback]
    if ($entry -is [string]) {
        throw "plugin $Rollback has no previous version"
    }
    $active = [string]$entry.active
    $previous = [string]$entry.previous
    if (-not $previous) {
        throw "plugin $Rollback has no previous version"
    }
    $root = [System.IO.Path]::GetFullPath($InstallRoot)
    if (-not (Test-Path -LiteralPath (Join-Path $root (Join-Path $Rollback $previous)))) {
        throw "previous version directory is missing: $Rollback $previous"
    }
    $installed[$Rollback] = [pscustomobject]@{ active = $previous; previous = $active }
    $installed | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $installedPath -Encoding UTF8
    Write-Host ("rolled back: {0} {1} -> {2}" -f $Rollback, $active, $previous)
    exit 0
}

if (-not $Package) {
    throw "-Package is required"
}
$archive = (Resolve-Path -LiteralPath $Package).Path
$temp = Join-Path ([System.IO.Path]::GetTempPath()) ("srsp-pkg-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try {
    # Expand-Archive rejects non-.zip extensions; use the zip API directly.
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($archive, $temp)
    $manifestPath = Join-Path $temp 'plugin.json'
    if (-not (Test-Path -LiteralPath $manifestPath)) {
        throw "plugin.json is missing in the package"
    }
    $document = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $id = [string]$document.id
    $version = [string]$document.version
    if (-not $id -or -not $version) {
        throw "plugin.json needs id and version"
    }

    $signature = Join-Path $temp 'META-INF/signature.minisig'
    if (-not (Test-Path -LiteralPath $signature)) {
        if (-not $AllowUnsigned) {
            throw "package is unsigned; pass -AllowUnsigned to accept it"
        }
    } else {
        if (-not $PublicKey) {
            throw "signed package needs -PublicKey <minisign.pub>"
        }
        $openssl = 'C:\msys64\ucrt64\bin\openssl.exe'
        if (-not (Test-Path -LiteralPath $openssl)) {
            $cmd = Get-Command openssl -ErrorAction SilentlyContinue
            if ($cmd) { $openssl = $cmd.Source } else { throw 'openssl is required to verify signatures' }
        }
        $pubLines = Get-Content -LiteralPath $PublicKey
        if ($pubLines.Count -lt 2) { throw "public key file is malformed" }
        $pubBytes = [Convert]::FromBase64String($pubLines[1].Trim())
        if ($pubBytes.Length -ne 42 -or $pubBytes[0] -ne [byte][char]'E' -or $pubBytes[1] -ne [byte][char]'d') {
            throw "public key is not minisign Ed25519"
        }
        $keyId = [byte[]]$pubBytes[2..9]
        $pubRaw = [byte[]]$pubBytes[10..41]
        $sigLines = Get-Content -LiteralPath $signature
        if ($sigLines.Count -lt 4) { throw "signature.minisig is malformed" }
        $sigBytes = [Convert]::FromBase64String($sigLines[1].Trim())
        if ($sigBytes.Length -ne 74 -or $sigBytes[0] -ne [byte][char]'E' -or $sigBytes[1] -ne [byte][char]'d') {
            throw "signature is not minisign Ed25519"
        }
        for ($i = 0; $i -lt 8; $i++) {
            if ($sigBytes[2 + $i] -ne $keyId[$i]) { throw "signature key id does not match the public key" }
        }
        $prefix = [byte[]](0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x03, 0x21, 0x00)
        $der = [byte[]]::new(44)
        [System.Array]::Copy($prefix, 0, $der, 0, 12)
        [System.Array]::Copy($pubRaw, 0, $der, 12, 32)
        # Keep verification scratch files outside the extracted package so the
        # unlisted-file check does not see them.
        $work = $temp + '-verify'
        New-Item -ItemType Directory -Force -Path $work | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $work 'pub.der'), $der)
        [byte[]]$sigRaw = $sigBytes[10..73]
        [System.IO.File]::WriteAllBytes((Join-Path $work 'sig.bin'), $sigRaw)
        & $openssl pkeyutl -verify -pubin -inkey (Join-Path $work 'pub.der') -keyform DER -rawin -in (Join-Path $temp 'META-INF/checksums.json') -sigfile (Join-Path $work 'sig.bin') 2>$null | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "signature verification failed" }
        $commentLine = $sigLines[2]
        if (-not $commentLine.StartsWith('trusted comment: ')) { throw "trusted comment is malformed" }
        $trusted = $commentLine.Substring('trusted comment: '.Length)
        $globalSig = [Convert]::FromBase64String($sigLines[3].Trim())
        if ($globalSig.Length -ne 64) { throw "trusted signature is malformed" }
        $combined = [byte[]]::new(64 + [System.Text.Encoding]::UTF8.GetByteCount($trusted))
        [System.Array]::Copy($sigRaw, 0, $combined, 0, 64)
        [System.Text.Encoding]::UTF8.GetBytes($trusted).CopyTo($combined, 64)
        [System.IO.File]::WriteAllBytes((Join-Path $work 'global.bin'), $combined)
        [System.IO.File]::WriteAllBytes((Join-Path $work 'global.sig'), [byte[]]$globalSig)
        & $openssl pkeyutl -verify -pubin -inkey (Join-Path $work 'pub.der') -keyform DER -rawin -in (Join-Path $work 'global.bin') -sigfile (Join-Path $work 'global.sig') 2>$null | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "trusted comment signature verification failed" }
        Write-Host "signature verified"
    }

    $checksums = Join-Path $temp 'META-INF/checksums.json'
    if (-not (Test-Path -LiteralPath $checksums)) {
        throw "META-INF/checksums.json is missing"
    }
    $listed = Get-Content -LiteralPath $checksums -Raw | ConvertFrom-Json
    $expected = @{}
    foreach ($entry in $listed.files) {
        $expected[([string]$entry.path -replace '\\', '/')] = [string]$entry.sha256
    }
    $actual = @{}
    Get-ChildItem -LiteralPath $temp -Recurse -File | ForEach-Object {
        $relative = $_.FullName.Substring($temp.Length).TrimStart('\', '/') -replace '\\', '/'
        if ($relative -eq 'META-INF/checksums.json' -or $relative -eq 'META-INF/signature.minisig') { return }
        $actual[$relative] = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    foreach ($name in $expected.Keys) {
        if (-not $actual.ContainsKey($name)) {
            throw "checksums lists a missing file: $name"
        }
        if ($actual[$name] -ne $expected[$name]) {
            throw "checksum mismatch: $name"
        }
    }
    foreach ($name in $actual.Keys) {
        if (-not $expected.ContainsKey($name)) {
            throw "package contains an unlisted file: $name"
        }
    }

    if ($InstallRoot) {
        $root = [System.IO.Path]::GetFullPath($InstallRoot)
        $target = Join-Path $root (Join-Path $id $version)
        $installedPath = Join-Path $root 'installed.json'
        $installed = @{}
        $previous = ''
        if (Test-Path -LiteralPath $installedPath) {
            $existing = Get-Content -LiteralPath $installedPath -Raw | ConvertFrom-Json
            foreach ($property in $existing.PSObject.Properties) {
                $installed[$property.Name] = $property.Value
            }
            if ($installed.ContainsKey($id)) {
                $entry = $installed[$id]
                if ($entry -is [string]) {
                    $previous = [string]$entry
                } else {
                    $previous = [string]$entry.active
                }
            }
        }
        if ($previous -eq $version) {
            $previous = ''
        }
        if (Test-Path -LiteralPath $target) {
            Remove-Item -LiteralPath $target -Recurse -Force
        }
        New-Item -ItemType Directory -Force -Path $target | Out-Null
        Copy-Item -Path (Join-Path $temp '*') -Destination $target -Recurse -Force
        $installed[$id] = [pscustomobject]@{ active = $version; previous = $previous }
        $installed | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $installedPath -Encoding UTF8
        # Keep only the active and previous version directories.
        Get-ChildItem -LiteralPath (Join-Path $root $id) -Directory | ForEach-Object {
            if ($_.Name -ne $version -and $_.Name -ne $previous) {
                Remove-Item -LiteralPath $_.FullName -Recurse -Force
            }
        }
        Write-Host ("installed: {0} {1} -> {2}" -f $id, $version, $target)
    }

    Write-Host ("PASS: plugin package {0} {1} ({2} files)" -f $id, $version, $expected.Count)
}
finally {
    foreach ($path in @($temp, ($temp + '-verify'))) {
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}
