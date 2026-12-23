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
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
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
  if FileExists(ExpandConstant('{app}\GRID1VR.exe')) then
    if not Exec(ExpandConstant('{app}\GRID1VR.exe'), '--recover-all', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) or (ResultCode <> 0) then
      Result := 'An unfinished GRID 1 VR session left files in the game folder that could not be put back. Open GRID 1 VR and click Restore original files, then run Setup again.';
end;

// Before removing the launcher, put back anything an unfinished session left in a game folder
// (the renderer's d3d9.dll, the session's settings file, the game's graphics settings).
function InitializeUninstall(): Boolean;
var
  ResultCode: Integer;
begin
  Result := False;
  if CheckForMutexes('GRID1VR.Launcher') then
  begin
    SuppressibleMsgBox('Close GRID 1 VR (and the game) before uninstalling.', mbError, MB_OK, IDOK);
    exit;
  end;
  if not Exec(ExpandConstant('{app}\GRID1VR.exe'), '--recover-all', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) or (ResultCode <> 0) then
  begin
    SuppressibleMsgBox('GRID 1 VR could not restore the files of an unfinished session. Open GRID 1 VR and click Restore original files, then uninstall again.', mbError, MB_OK, IDOK);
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
