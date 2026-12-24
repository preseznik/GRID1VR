; GRID 1 VR installer (Inno Setup 7). Built by tools/package.ps1, which passes Stage and
; PackageVersion. Installs the launcher for the current user; the launcher finds the GRID folder
; itself and puts the renderer into it only while a session runs, so setup never touches the game.
#ifndef Stage
  #error Stage must point to the staged package
#endif
#ifndef PackageVersion
  #error PackageVersion must be supplied by tools/package.ps1
#endif
[Setup]
#ifdef TestInstall
; The package check's own install (a temporary folder): another app id, name and mutex, so it never
; touches the player's installed GRID 1 VR or its uninstall entry.
AppId={{6645D577-BC05-44B6-899C-BC9CFAA155D1}
AppName=GRID 1 VR package check
#else
AppId={{28E29C2A-901C-4775-AE52-03C9868A02AA}
AppName=GRID 1 VR
#endif
AppVersion={#PackageVersion}
AppPublisher=preseznik
AppPublisherURL=https://github.com/preseznik/GRID1VR
DefaultDirName={autopf}\GRID1VR
DisableProgramGroupPage=yes
; For the player who runs it, never with another account's rights: the settings, and what an unfinished session
; changed, are in the player's own folders.
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Stage}\..
OutputBaseFilename=GRID1VR-{#PackageVersion}-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\launcher\assets\GRID1VR.ico
VersionInfoVersion={#PackageVersion}
CloseApplications=no
AppMutex=GRID1VR.Launcher
SetupLogging=yes
UninstallDisplayIcon={app}\GRID1VR.exe

[Files]
; Everything tools/package.ps1 staged (the launcher, the renderer, docs, licences): the package check
; installs Setup into a folder and compares it with the stage, so nothing the launcher needs is left out.
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; Flags: unchecked

#ifndef TestInstall
[Icons]
Name: "{autoprograms}\GRID 1 VR"; Filename: "{app}\GRID1VR.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\GRID 1 VR"; Filename: "{app}\GRID1VR.exe"; WorkingDir: "{app}"; Tasks: desktopicon
#endif

[Run]
Filename: "{app}\GRID1VR.exe"; Description: "Open GRID 1 VR"; Flags: nowait postinstall skipifsilent

[Code]
// Before an update or reinstall overwrites the launcher: it must be closed, and an unfinished
// session's files must be put back (the old launcher does that), or Setup stops.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
begin
  Result := '';
  if CheckForMutexes('GRID1VR.Launcher') then
  begin
    Result := 'Close GRID 1 VR (and the game), then run Setup again.';
    exit;
  end;
  // One that does not start (removed or damaged) is what this Setup repairs: the new one puts everything back before
  // its first launch. So it is with what a session left on a drive that is not connected (4).
  if FileExists(ExpandConstant('{app}\GRID1VR.exe')) and
     Exec(ExpandConstant('{app}\GRID1VR.exe'), '--recover-all', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
  begin
    if ResultCode = 1 then
      Result := 'An unfinished GRID 1 VR session changed something that could not be put back. Open GRID 1 VR and click Restore original files to see what, then run Setup again.';
    if ResultCode = 2 then
      Result := 'Close the game, then run Setup again.';
  end;
end;

// Before removing the launcher, put back anything an unfinished session changed (the renderer's d3d9.dll
// and the session's settings file in the game folder, the game's graphics settings). What cannot be put back
// is the player's to decide: the launcher can always be removed.
function InitializeUninstall(): Boolean;
var
  ResultCode, Silently: Integer;
  Why: String;
begin
  Result := False;
  if CheckForMutexes('GRID1VR.Launcher') then
  begin
    SuppressibleMsgBox('Close GRID 1 VR (and the game) before uninstalling.', mbError, MB_OK, IDOK);
    exit;
  end;
  if not Exec(ExpandConstant('{app}\GRID1VR.exe'), '--recover-all', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    ResultCode := -1;
  if ResultCode = 2 then
  begin
    SuppressibleMsgBox('Close the game before uninstalling GRID 1 VR.', mbError, MB_OK, IDOK);
    exit;
  end;
  if ResultCode <> 0 then
  begin
    Silently := IDYES;
    case ResultCode of
      1:
        begin
          Why := 'An unfinished GRID 1 VR session changed something that could not be put back. Open GRID 1 VR and click Restore original files to see what.';
          Silently := IDNO;
        end;
      4: Why := 'What an unfinished GRID 1 VR session changed is on a drive that is not connected, so it stays. The game runs with it too, without VR.';
    else
      Why := 'GRID1VR.exe is missing or does not start. If a GRID 1 VR session did not finish, d3d9.dll and GRID1VR_Session.env may still be in the game folder. You can delete them there.';
    end;
    if SuppressibleMsgBox(Why + #13#10#13#10 + 'Uninstall GRID 1 VR now?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, Silently) <> IDYES then
      exit;
  end;
  // Asked, never assumed (a silent uninstall keeps everything): the session logs and downloaded
  // installers go to the Recycle Bin. Settings, seat positions, settings profiles and the careers kept
  // by the launcher always stay, for a reinstall.
  if not UninstallSilent then
    if MsgBox('Also move GRID 1 VR''s session logs and downloaded installers to the Recycle Bin?' + #13#10#13#10 +
              'Your GRID 1 VR settings, seat positions, settings profiles and careers are kept either way, and GRID''s own save and settings are never touched.',
              mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      Exec(ExpandConstant('{app}\GRID1VR.exe'), '--cleanup-uninstall', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := True;
end;
