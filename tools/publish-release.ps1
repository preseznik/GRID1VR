[CmdletBinding()]
param(
    [switch]$Experimental,   # a GitHub pre-release: offered only to players who chose Experimental updates
    [switch]$Publish,        # without it the script only shows what it would do
    [string]$Repo = 'preseznik/GRID1VR'
)
# Makes the GitHub release the launcher's update check reads (Updates.cs): tag v<version>, the
# release notes from that version's CHANGELOG section, and the assets GRID1VR-<version>-Setup.exe,
# GRID1VR-<version>.zip and SHA256SUMS-<version>.txt (GitHub records each asset's SHA-256 digest,
# which the launcher checks). Run tools\package.ps1 first; it verifies the package. Publishing is
# outward-facing: run with -Publish only when the owner has said to.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$version = ([xml](Get-Content -LiteralPath (Join-Path $root 'launcher\GRID1VR.csproj'))).Project.PropertyGroup.Version | Where-Object { $_ } | Select-Object -First 1
$out = Join-Path $root 'artifacts\package'
$assets = "GRID1VR-$version-Setup.exe", "GRID1VR-$version.zip", "SHA256SUMS-$version.txt" | ForEach-Object { Join-Path $out $_ }
foreach ($asset in $assets) { if (!(Test-Path -LiteralPath $asset)) { throw "Missing $asset (run tools\package.ps1)." } }
& (Join-Path $PSScriptRoot 'verify-package.ps1') -OutDir $out | Out-Null
if ($LASTEXITCODE) { throw 'The package does not verify; run tools\package.ps1 again.' }

$changelog = Get-Content -LiteralPath (Join-Path $root 'CHANGELOG.md') -Raw
$section = [regex]::Match($changelog, "(?ms)^## $([regex]::Escape($version))\s*\r?\n(.*?)(?=^## |\z)")
if (!$section.Success) { throw "CHANGELOG.md has no finished section '## $version'." }
$notes = Join-Path $out "release-notes-$version.md"
Set-Content -LiteralPath $notes -Value $section.Groups[1].Value.Trim() -Encoding utf8

$head = (git -C $root rev-parse HEAD).Trim()
$dirty = (git -C $root status --porcelain) -ne $null
$tag = "v$version"
Write-Output "Release $tag of $Repo at $head$(if ($Experimental) { ' (pre-release: Experimental channel)' } else { ' (Stable)' })"
if ($dirty) { Write-Output 'Warning: the working tree has uncommitted changes; the package may not match the tag.' }
$assets | ForEach-Object { Write-Output "  asset $(Split-Path $_ -Leaf)" }
Write-Output "  notes $notes"
if (!$Publish) { Write-Output 'Dry run: add -Publish to create the release.'; return }

$arguments = @('release', 'create', $tag, '--repo', $Repo, '--target', $head, '--title', "GRID 1 VR $version", '--notes-file', $notes)
if ($Experimental) { $arguments += '--prerelease' }
& gh @arguments @assets
if ($LASTEXITCODE) { throw 'gh release create failed.' }
Write-Output "Published $tag."
