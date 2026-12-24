[CmdletBinding()]
param([string]$OutDir)
# Checks a release made by tools\package.ps1. The zip holds exactly the launcher, the renderer, the
# docs and the licences: no debug, game or other files. The renderer is a 32-bit Release build without
# the test hooks, both programs carry the version, no text in them names a folder of the PC they were
# built on, and SHA256SUMS matches the zip and Setup. Exit code 0 when everything holds.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (!$OutDir) { $OutDir = Join-Path $root 'artifacts\package' }
$version = ([xml](Get-Content -LiteralPath (Join-Path $root 'launcher\GRID1VR.csproj') -Raw)).Project.PropertyGroup.Version | Where-Object { $_ } | Select-Object -First 1
$zip = Join-Path $OutDir "GRID1VR-$version.zip"
$setup = Join-Path $OutDir "GRID1VR-$version-Setup.exe"
$sums = Join-Path $OutDir "SHA256SUMS-$version.txt"
$failures = @()
function Fail($text) { $script:failures += $text; Write-Output "FAIL $text" }
function Pass($text) { Write-Output "ok   $text" }

foreach ($file in $zip, $setup, $sums) { if (Test-Path -LiteralPath $file) { Pass "found $(Split-Path $file -Leaf)" } else { Fail "missing $file" } }
if ($failures) { exit 1 }

# Every file a package may hold.
$expected = @('GRID1VR.exe', 'driving_input.dll', 'renderer/d3d9.dll', 'README.md', 'CHANGELOG.md') +
    @(Get-ChildItem -LiteralPath (Join-Path $root 'licenses') -File | ForEach-Object { "licenses/$($_.Name)" })
$needed = 'THIRD-PARTY-NOTICES.txt', 'MinHook-LICENSE.txt', 'OpenXR-SDK-LICENSE-Apache-2.0.txt', 'jsoncpp-LICENSE.txt', 'dotnet-LICENSE.txt', 'dotnet-THIRD-PARTY-NOTICES.txt'
foreach ($name in $needed) { if ($expected -notcontains "licenses/$name") { Fail "licenses lacks $name" } }

# This PC's folders, which no shipped program may name. Forward and back slashes, narrow and wide text.
$places = @($root, $env:USERPROFILE) | ForEach-Object { $_, $_.Replace('\', '/') } | Select-Object -Unique
function Named([byte[]]$bytes) {
    $narrow = [Text.Encoding]::Latin1.GetString($bytes)
    $wide = [Text.Encoding]::Unicode.GetString($bytes)
    $shifted = [Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1)
    foreach ($place in $places) {
        foreach ($text in $narrow, $wide, $shifted) { if ($text.Contains($place, [StringComparison]::OrdinalIgnoreCase)) { return $place } }
    }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    $files = @{}
    foreach ($entry in $archive.Entries) { if ($entry.Name) { $files[($entry.FullName -replace '\\', '/' -replace '^[^/]+/', '')] = $entry } }
    foreach ($name in $expected) { if ($files.ContainsKey($name)) { Pass "zip has $name" } else { Fail "zip lacks $name" } }
    foreach ($name in $files.Keys) { if ($expected -notcontains $name) { Fail "zip has $name, which does not belong in it" } }
    function Bytes($entry) { $stream = $entry.Open(); $memory = [IO.MemoryStream]::new(); $stream.CopyTo($memory); $stream.Dispose(); , $memory.ToArray() }
    if ($files['renderer/d3d9.dll']) {
        $bytes = Bytes $files['renderer/d3d9.dll']
        $narrow = [Text.Encoding]::Latin1.GetString($bytes)
        $wide = [Text.Encoding]::Unicode.GetString($bytes)
        # The test hooks' settings, which only a test build reads.
        $hooks = @('GRID1VR_TEST_', 'GRID1VR_PROBE', 'test pad:') | Where-Object { $narrow.Contains($_) -or $wide.Contains($_) }
        if ($hooks) { Fail "the renderer has the test hooks ($($hooks -join ', '))" } else { Pass 'renderer has no test hooks' }
        if ([BitConverter]::ToUInt16($bytes, [BitConverter]::ToInt32($bytes, 0x3C) + 4) -eq 0x14C) { Pass 'renderer is 32-bit' } else { Fail 'renderer is not 32-bit' }
        if ($narrow -match "GRID1VR renderer %s" -and $narrow.Contains($version)) { Pass "renderer is $version" } else { Fail "renderer does not say it is $version" }
        if ($place = Named $bytes) { Fail "the renderer names $place" } else { Pass "renderer names no folder of this PC" }
    }
    if ($files['driving_input.dll']) {
        $bytes = Bytes $files['driving_input.dll']
        if ([BitConverter]::ToUInt16($bytes, [BitConverter]::ToInt32($bytes, 0x3C) + 4) -eq 0x8664) { Pass 'driving_input.dll is 64-bit, as the launcher' } else { Fail 'driving_input.dll is not 64-bit' }
        if ($place = Named $bytes) { Fail "driving_input.dll names $place" } else { Pass 'driving_input.dll names no folder of this PC' }
    }
    if ($files['CHANGELOG.md']) {
        $text = [Text.Encoding]::UTF8.GetString((Bytes $files['CHANGELOG.md']))
        if ($text -match "(?m)^## $([regex]::Escape($version))\b") { Pass "CHANGELOG has $version" } else { Fail "CHANGELOG has no section for $version" }
    }
} finally { $archive.Dispose() }

# The launcher's own code is compressed inside GRID1VR.exe: the assemblies that went into it.
foreach ($assembly in 'launcher\obj\Release\net10.0-windows\win-x64\GRID1VR.dll', 'launcher\Core\obj\Release\net10.0-windows\win-x64\GRID1VR.Core.dll') {
    $path = Join-Path $root $assembly
    if (!(Test-Path -LiteralPath $path)) { Fail "not found: $assembly"; continue }
    if ($place = Named ([IO.File]::ReadAllBytes($path))) { Fail "$(Split-Path $path -Leaf) names $place" } else { Pass "$(Split-Path $path -Leaf) names no folder of this PC" }
}
$stage = Join-Path $OutDir "GRID1VR-$version"
foreach ($program in 'GRID1VR.exe', 'renderer\d3d9.dll') {
    $path = Join-Path $stage $program
    if (!(Test-Path -LiteralPath $path)) { Fail "not staged: $program"; continue }
    $said = [Diagnostics.FileVersionInfo]::GetVersionInfo($path).ProductVersion
    if ($said -match "^$([regex]::Escape($version))\b") { Pass "$program says $said" } else { Fail "$program says '$said', not $version" }
}

foreach ($line in Get-Content -LiteralPath $sums) {
    if ($line -notmatch '^([0-9a-f]{64})  (.+)$') { continue }
    $file = Join-Path $OutDir $Matches[2]
    if (!(Test-Path -LiteralPath $file)) { Fail "SHA256SUMS names a missing $($Matches[2])"; continue }
    $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hash -eq $Matches[1]) { Pass "sha256 $($Matches[2])" } else { Fail "sha256 differs for $($Matches[2])" }
}
if ($failures) { Write-Output "$($failures.Count) check(s) failed"; exit 1 }
Write-Output "Package $version verified."
exit 0
