[CmdletBinding()]
param([switch]$NativeOnly, [switch]$LauncherOnly, [switch]$TestHooks,
      [ValidateSet('Release', 'RelWithDebInfo', 'Debug')][string]$Config = 'RelWithDebInfo', [string]$BuildDir)
# Builds the 32-bit renderer (the d3d9.dll proxy) and the launcher.
#   -TestHooks builds the renderer with its test-only hooks into build\test, never into a release.
#   -BuildDir (default build\native) keeps a Release build apart from the development build.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (!$BuildDir) { $BuildDir = Join-Path $root ($(if ($TestHooks) { 'build\test' } else { 'build\native' })) }
$testFlag = if ($TestHooks) { 'ON' } else { 'OFF' }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)

function Invoke-Native([string]$Source, [string]$Output, [string]$Vcvars, [string[]]$Options, [string]$Target) {
    New-Item -ItemType Directory -Force -Path (Split-Path $Output -Parent) | Out-Null
    # A fixed batch file imports MSVC's environment. It does not manipulate files.
    $batch = @"
@echo off
call "$vs\VC\Auxiliary\Build\$Vcvars" >nul
if errorlevel 1 exit /b 1
"$cmake" -S "$Source" -B "$Output" -G Ninja -DCMAKE_MAKE_PROGRAM="$ninja" $($Options -join ' ')
if errorlevel 1 exit /b 1
"$cmake" --build "$Output" --parallel 8 $(if ($Target) { "--target $Target" })
exit /b %errorlevel%
"@
    $path = Join-Path (Split-Path $Output -Parent) ((Split-Path $Output -Leaf) + '-build.cmd')
    [IO.File]::WriteAllText($path, $batch, [Text.Encoding]::ASCII)
    & $env:ComSpec /d /c $path
    if ($LASTEXITCODE) { throw "Native build failed: $Source" }
}

if (!$LauncherOnly) {
    # The renderer carries the launcher's version and the commit, as the launcher does.
    $version = ([xml](Get-Content -LiteralPath (Join-Path $root 'launcher\GRID1VR.csproj') -Raw)).Project.PropertyGroup.Version | Where-Object { $_ } | Select-Object -First 1
    $commit = "$(git -C $root rev-parse --short=12 HEAD 2>$null)".Trim()
    if ($commit -notmatch '^[0-9a-f]{12}$') { $commit = '' } # no commit yet, or not a checkout
    elseif (git -C $root status --porcelain) { $commit += '+' }
    & "$PSScriptRoot/bootstrap.ps1"
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'Visual Studio C++ x86 build tools are required.' }
    $cmake = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    $ninja = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe'
    $python = (Get-Command python -ErrorAction Stop).Source
    if (!(Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
    if (!(Test-Path -LiteralPath $ninja)) { $ninja = (Get-Command ninja -ErrorAction Stop).Source }
    Invoke-Native $root $BuildDir 'vcvars32.bat' @("-DCMAKE_BUILD_TYPE=$Config", "-DPython3_EXECUTABLE=`"$python`"", "-DGRID1VR_TEST_HOOKS=$testFlag", "-DRENDERER_VERSION=$version", "-DRENDERER_COMMIT=$commit")
    # The launcher's controller capture helper (Driving controls): 64-bit, like the launcher.
    $driving = Join-Path $root 'tools\driving-input'
    if (!$TestHooks -and (Test-Path -LiteralPath $driving)) {
        $inputBuild = Join-Path (Split-Path $BuildDir -Parent) 'driving-input-x64'
        Invoke-Native $driving $inputBuild 'vcvars64.bat' @('-DCMAKE_BUILD_TYPE=Release') 'driving_input'
        Copy-Item -LiteralPath (Join-Path $inputBuild 'driving_input.dll') -Destination (Join-Path $BuildDir 'bin') -Force
    }
}

$launcher = Join-Path $root 'launcher/GRID1VR.csproj'
if (!$NativeOnly -and !$TestHooks -and (Test-Path -LiteralPath $launcher)) {
    & dotnet build $launcher -c Release --nologo "-p:NativeBin=$BuildDir\bin"
    if ($LASTEXITCODE) { throw 'Launcher build failed.' }
}
