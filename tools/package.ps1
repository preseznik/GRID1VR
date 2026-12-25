[CmdletBinding()]
param([string]$InnoCompiler = "$env:LOCALAPPDATA\Programs\Inno Setup 7\ISCC.exe", [string]$OutDir)
# Builds a release package: the portable zip GRID1VR-<version>.zip and the installer
# GRID1VR-<version>-Setup.exe, from a Release build without the test hooks, then checks both
# (verify-package.ps1) and tries the installer in a temporary folder (install-check.ps1).
# The version is the launcher's <Version> in launcher/GRID1VR.csproj.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (!$OutDir) { $OutDir = Join-Path $root 'artifacts\package' }
$OutDir = [IO.Path]::GetFullPath($OutDir)
[xml]$project = Get-Content -LiteralPath (Join-Path $root 'launcher\GRID1VR.csproj') -Raw
$version = ($project.Project.PropertyGroup | ForEach-Object { $_.Version } | Where-Object { $_ } | Select-Object -First 1)
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "No plain major.minor.patch <Version> in the launcher project: '$version'" }
if (!(Test-Path -LiteralPath $InnoCompiler)) { throw "Inno Setup 7 (ISCC.exe) not found at $InnoCompiler" }

$native = Join-Path $root 'build\release'
& "$PSScriptRoot\build.ps1" -NativeOnly -Config Release -BuildDir $native

# Both programs carry the commit they were built from: say when the sources differ from it.
if (!(git -C $root rev-parse --verify -q HEAD)) { Write-Warning 'Nothing is committed yet: the package does not name a commit.' }
elseif (git -C $root status --porcelain) { Write-Warning 'Uncommitted changes: the package names the last commit but contains them.' }
$stage = Join-Path $OutDir "GRID1VR-$version"
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
& dotnet publish (Join-Path $root 'launcher\GRID1VR.csproj') -c Release --nologo -o $stage "-p:NativeBin=$native\bin"
if ($LASTEXITCODE) { throw 'Launcher publish failed.' }
Get-ChildItem -LiteralPath $stage -Filter *.pdb | Remove-Item
Copy-Item -LiteralPath (Join-Path $root 'README.md'), (Join-Path $root 'CHANGELOG.md') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'licenses') -Destination (Join-Path $stage 'licenses') -Recurse

$zip = Join-Path $OutDir "GRID1VR-$version.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)

& $InnoCompiler /Qp "/DStage=$stage" "/DPackageVersion=$version" (Join-Path $root 'installer\GRID1VR.iss')
if ($LASTEXITCODE) { throw 'Installer build failed.' }
$setup = Join-Path $OutDir "GRID1VR-$version-Setup.exe"
if (!(Test-Path -LiteralPath $setup)) { throw "Installer not found: $setup" }

$sums = @()
foreach ($file in $zip, $setup) {
    $item = Get-Item -LiteralPath $file
    $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    $sums += "$hash  $($item.Name)"
    '{0}  {1:N0} bytes  sha256 {2}' -f $item.Name, $item.Length, $hash
}
[IO.File]::WriteAllText((Join-Path $OutDir "SHA256SUMS-$version.txt"), ($sums -join "`n") + "`n", [Text.Encoding]::ASCII) # sha256sum -c refuses CR LF
& (Join-Path $PSScriptRoot 'verify-package.ps1') -OutDir $OutDir
if ($LASTEXITCODE) { throw 'Package verification failed.' }
& (Join-Path $PSScriptRoot 'install-check.ps1') -Stage $stage -Version $version -InnoCompiler $InnoCompiler
if ($LASTEXITCODE) { throw 'Installed-build check failed.' }
