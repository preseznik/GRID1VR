[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Stage,     # the staged package folder (artifacts\package\GRID1VR-<version>)
    [Parameter(Mandatory)][string]$Version,
    [string]$InnoCompiler = "$env:LOCALAPPDATA\Programs\Inno Setup 7\ISCC.exe"
)
# Installed-build check (package.ps1): builds Setup from installer\GRID1VR.iss with the same files but
# its own app id and name (TestInstall: the player's install and its uninstall entry are never touched),
# installs it silently into a temporary folder with its own data folder and a pretend game folder, and checks
#   - every staged file was installed, byte for byte, and the installed launcher runs;
#   - Clean up removes what the mod left and no longer needs, and keeps everything else;
#   - an update over it first puts back what an unfinished session left in the game folder, and stops
#     without changing anything when that is not possible or the launcher is open;
#   - uninstalling puts an unfinished session back too, removes every installed file, and leaves the
#     player's settings and the game folder's own files alone.
# Exit code 0 when all pass.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$Stage = [IO.Path]::GetFullPath($Stage)
if (Get-Process grid -ErrorAction SilentlyContinue) { 'Installed-build check: close GRID first (clean-up leaves everything alone while it runs).'; exit 1 }
$work = Join-Path ([IO.Path]::GetTempPath()) ("GRID1VR-install-check-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$app = Join-Path $work 'app'
$exe = Join-Path $app 'GRID1VR.exe'
$data = Join-Path $work 'data'; $game = Join-Path $work 'game'; $gone = Join-Path $work 'gone'
$updates = Join-Path $data 'updates'; $logs = Join-Path $data 'logs'; $sessions = Join-Path $data 'sessions'
New-Item -ItemType Directory -Force -Path $work, $updates, $logs, $sessions, (Join-Path $game 'system'), (Join-Path $logs 'screenshots') | Out-Null
$failed = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { "ok   $name" } else { "FAIL $name $detail"; $script:failed++ }
}
function Put([string]$path, [string]$text) { [IO.File]::WriteAllText($path, $text) }
function Sha([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }
function Run([string]$file, [string[]]$arguments) {
    # Waits for the program itself, not for what it leaves running.
    $process = Start-Process -FilePath $file -ArgumentList $arguments -PassThru
    if (!$process.WaitForExit(180000)) { $process.Kill(); return 'no end after 3 minutes' }
    $process.ExitCode
}
function Build-Setup([string]$packageVersion, [string]$name) {
    & $InnoCompiler /Qp /DTestInstall "/DStage=$Stage" "/DPackageVersion=$packageVersion" "/O$work" "/F$name" (Join-Path $root 'installer\GRID1VR.iss') | Out-Null
    if ($LASTEXITCODE) { throw 'Test installer build failed.' }
    Join-Path $work "$name.exe"
}
function Install([string]$setup) { Run $setup @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=`"$app`"", "/LOG=`"$setup.log`"") }
function JournalPath([string]$folder) {
    $key = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes([IO.Path]::GetFullPath($folder).TrimEnd('\').ToUpperInvariant()))).Substring(0, 16)
    Join-Path $sessions "$key.json"
}
# A session that never finished: the renderer in the game folder, and the record of it.
$proxy = Join-Path $game 'd3d9.dll'
function Leave-Session {
    Copy-Item -LiteralPath (Join-Path $Stage 'renderer\d3d9.dll') -Destination $proxy -Force
    Put (JournalPath $game) (@{ Game = $game; StartedUtc = '2026-01-01T00:00:00Z'; Vr = $true; LogFolder = (Join-Path $logs 'none')
        Files = @(@{ Relative = 'd3d9.dll'; Sha256 = Sha $proxy }); Settings = @{} } | ConvertTo-Json -Depth 4)
}
Put (Join-Path $game 'grid.exe') 'not the game'
Put (Join-Path $game 'system\hardware_settings_options.xml') '<hardware_settings_options/>'
foreach ($name in 'settings.json', 'seats.txt') { Put (Join-Path $data $name) '{}' }
$own = @{}
foreach ($file in (Join-Path $game 'grid.exe'), (Join-Path $game 'system\hardware_settings_options.xml'), (Join-Path $data 'settings.json'), (Join-Path $data 'seats.txt')) { $own[$file] = Sha $file }
function Check-Own([string]$when) {
    $changed = @($own.Keys | Where-Object { !(Test-Path -LiteralPath $_) -or (Sha $_) -ne $own[$_] })
    Check "$when the game's files and the player's settings are untouched" ($changed.Count -eq 0) "($($changed -join ', '))"
}

$env:GRID1VR_DATA_DIR = $data; $env:GRID1VR_CLEANUP_TEST_DELETE = '1'
$uninstalled = $false
try {
    $code = Install (Build-Setup $Version 'check-setup')
    Check 'installed' ($code -eq 0 -and (Test-Path -LiteralPath $exe)) "(Setup exit code $code, log $work\check-setup.exe.log)"
    $staged = @(Get-ChildItem -LiteralPath $Stage -Recurse -File)
    function Check-Files([string]$when) {
        $wrong = @($staged | Where-Object { $at = Join-Path $app $_.FullName.Substring($Stage.Length + 1); !(Test-Path -LiteralPath $at) -or (Sha $at) -ne (Sha $_.FullName) } | ForEach-Object Name)
        Check "$when all $($staged.Count) files are in place" ($wrong.Count -eq 0) "($($wrong -join ', '))"
    }
    Check-Files 'after installing'
    $listed = Join-Path $work 'runtimes.txt'
    $code = Run $exe @('--runtimes', "`"$listed`"")
    Check 'the installed launcher runs' ($code -eq 0 -and @(Get-Content -LiteralPath $listed -ErrorAction SilentlyContinue).Count -ge 4) "(exit code $code)"

    # Clean up: what the mod left and no longer needs goes; everything else stays.
    $old = Join-Path $updates 'GRID1VR-0.0.1-Setup.exe'; Put $old 'old installer'; Put "$old.sha256" "$(Sha $old) $((Get-Item $old).Length)"
    $edited = Join-Path $updates 'GRID1VR-0.0.2-Setup.exe'; Put $edited 'changed installer'; Put "$edited.sha256" "$('0' * 64) 17"
    $newer = Join-Path $updates 'GRID1VR-99.0.0-Setup.exe'; Put $newer 'newer installer'
    $part = Join-Path $updates ('GRID1VR-0.0.3-Setup.exe.' + ('a' * 32) + '.part'); Put $part 'partial'; (Get-Item $part).LastWriteTime = (Get-Date).AddHours(-2)
    $mine = Join-Path $updates 'notes.txt'; Put $mine 'the player''s file'
    $runs = 1..7 | ForEach-Object { Join-Path $logs ('2026010{0}-120000-vr' -f $_) }
    foreach ($run in $runs) { New-Item -ItemType Directory -Force -Path $run | Out-Null; Put (Join-Path $run 'proxy.log') 'log' }
    Put (Join-Path $runs[6] 'GRID-1234.dmp') 'dump'
    Copy-Item -LiteralPath (Join-Path $app 'renderer\d3d9.dll') -Destination $proxy
    Put (Join-Path $game 'GRID1VR_Session.env') 'left by a session'
    $planFile = Join-Path $work 'cleanup-plan.txt'
    $code = Run $exe @('--cleanup-plan', "`"$planFile`"", "`"$game`"")
    $plan = @(Get-Content -LiteralPath $planFile -ErrorAction SilentlyContinue)
    Check 'clean up lists what it would remove' ($code -eq 0 -and $plan.Count -gt 0)
    Check 'clean up lists the crash dump, not chosen' ([bool]($plan | Where-Object { $_ -like '  CrashDump *GRID-1234.dmp*' }))
    $runFile = Join-Path $work 'cleanup-run.txt'
    $code = Run $exe @('--cleanup-run', "`"$runFile`"", "`"$game`"")
    Check 'clean up runs' ($code -eq 0) "(exit code ${code}: $(Get-Content -LiteralPath $runFile -Tail 3 -ErrorAction SilentlyContinue))"
    foreach ($path in $old, "$old.sha256", $part, $runs[0], $runs[1], $proxy, (Join-Path $game 'GRID1VR_Session.env')) {
        Check "clean up removed $($path.Substring($work.Length + 1))" (!(Test-Path -LiteralPath $path))
    }
    foreach ($path in $edited, $newer, $mine, $runs[2], $runs[6], (Join-Path $runs[6] 'GRID-1234.dmp'), (Join-Path $logs 'screenshots')) {
        Check "clean up kept $($path.Substring($work.Length + 1))" (Test-Path -LiteralPath $path)
    }
    Check-Own 'after clean up'

    # Updates.
    $update = Build-Setup '99.0.0' 'check-update'
    Leave-Session
    Put (Join-Path $app 'README.md') 'as before the update'
    $held = [IO.File]::Open($proxy, 'Open', 'Read', 'Read') # in use, so it cannot be taken out
    try { $code = Install $update } finally { $held.Dispose() }
    Check 'an update stops when a session cannot be put back' ($code -ne 0 -and (Get-Content -LiteralPath (Join-Path $app 'README.md') -Raw) -eq 'as before the update') "(exit code $code)"
    Check 'and leaves the file and the record of it where they were' ((Test-Path -LiteralPath $proxy) -and (Test-Path -LiteralPath (JournalPath $game)))
    $mutex = [Threading.Mutex]::new($false, 'GRID1VR.Launcher')
    try { $code = Install $update } finally { $mutex.Dispose() }
    Check 'an update stops while the launcher is open' ($code -ne 0 -and (Get-Content -LiteralPath (Join-Path $app 'README.md') -Raw) -eq 'as before the update') "(exit code $code)"
    Leave-Session
    # And one in a folder that is gone since.
    Put (JournalPath $gone) (@{ Game = $gone; StartedUtc = '2026-01-01T00:00:00Z'; Vr = $true; LogFolder = ''; Files = @(@{ Relative = 'd3d9.dll'; Sha256 = '0' * 64 }); Settings = @{} } | ConvertTo-Json -Depth 4)
    $code = Install $update
    Check 'an update installs' ($code -eq 0) "(exit code $code)"
    Check 'and first puts unfinished sessions back' (!(Test-Path -LiteralPath $proxy) -and @(Get-ChildItem -LiteralPath $sessions -File).Count -eq 0)
    Check-Files 'after the update'
    Check-Own 'after the update'

    # The uninstaller's own clean-up, when the player asks for it.
    $code = Run $exe @('--cleanup-uninstall')
    Check 'the uninstaller''s clean up runs' ($code -eq 0) "(exit code $code)"
    Check 'it removes every session log' (@(Get-ChildItem -LiteralPath $logs -Directory | Where-Object Name -match '^\d{8}-\d{6}-(vr|flat)$').Count -eq 0)
    foreach ($path in $edited, $newer, $mine, (Join-Path $logs 'screenshots')) { Check "it kept $($path.Substring($work.Length + 1))" (Test-Path -LiteralPath $path) }

    # Uninstalling when the launcher is not there any more, or does not start.
    function Uninstall {
        $code = Run (Join-Path $app 'unins000.exe') @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART')
        for ($i = 0; $i -lt 60 -and (Test-Path -LiteralPath $app); $i++) { Start-Sleep -Milliseconds 250 } # it runs a copy of itself: wait for the folder
        $code
    }
    Remove-Item -LiteralPath $exe
    $code = Uninstall
    Check 'uninstalled without GRID1VR.exe' ($code -eq 0 -and !(Test-Path -LiteralPath $app)) "(exit code $code)"
    $code = Install (Join-Path $work 'check-setup.exe')
    Check 'installed again' ($code -eq 0 -and (Test-Path -LiteralPath $exe)) "(exit code $code)"

    # Uninstalling with a session unfinished.
    Leave-Session
    $code = Uninstall
    $uninstalled = !(Test-Path -LiteralPath $exe)
    Check 'uninstalled, with nothing left behind' ($code -eq 0 -and !(Test-Path -LiteralPath $app)) "(exit code $code; left: $((Get-ChildItem -LiteralPath $app -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object Name) -join ', '))"
    Check 'and first put an unfinished session back' (!(Test-Path -LiteralPath $proxy) -and !(Test-Path -LiteralPath (JournalPath $game)))
    Check-Own 'after uninstalling'
}
finally {
    Remove-Item Env:GRID1VR_DATA_DIR, Env:GRID1VR_CLEANUP_TEST_DELETE -ErrorAction SilentlyContinue
    if (!$uninstalled -and (Test-Path -LiteralPath (Join-Path $app 'unins000.exe'))) {
        Remove-Item -LiteralPath $sessions -Recurse -Force -ErrorAction SilentlyContinue
        $env:GRID1VR_DATA_DIR = $data
        Run (Join-Path $app 'unins000.exe') @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') | Out-Null
        Remove-Item Env:GRID1VR_DATA_DIR -ErrorAction SilentlyContinue
        for ($i = 0; $i -lt 40 -and (Test-Path -LiteralPath $app); $i++) { Start-Sleep -Milliseconds 250 }
    }
    if ($failed) { "     kept for a look: $work" } else { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($failed) { "Installed-build check: $failed failed."; exit 1 }
'Installed-build check passed.'
exit 0
