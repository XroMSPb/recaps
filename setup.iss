; Inno Setup 6 script for Recaps.
; Build it with: iscc setup.iss
; (build.bat does this for you)

#ifndef MyAppVersion
  #define MyAppVersion "0.14"
#endif
#define MyAppName "Recaps"
#define MyAppPublisher "gooli.org"
#define MyAppExeName "recaps.exe"

[Setup]
AppId={{D3E743A3-E0F9-47F5-956A-CD15C6548789}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
VersionInfoVersion={#MyAppVersion}
DefaultDirName={autopf}\Recaps
DisableDirPage=auto
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
SetupIconFile=recaps.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
OutputDir=Output
OutputBaseFilename=recaps-{#MyAppVersion}-setup
; Refuse to install over a running copy
AppMutex=recaps-D3E743A3-E0F9-47f5-956A-CD15C6548789
CloseApplications=force
RestartApplications=no
; Install per user by default, so no UAC prompt is needed. The wizard still
; lets the user pick an all-users install. ("poweruser" was removed from
; Windows after XP and is no longer a meaningful value here.)
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
MinVersion=10.0
ArchitecturesInstallIn64BitMode=x64compatible arm64

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"

[CustomMessages]
english.CloseRecapsError=Setup could not close the running Recaps process. Please close Recaps before continuing.
russian.CloseRecapsError=Не удалось завершить работу Recaps. Закройте приложение, чтобы продолжить установку.

[Tasks]
Name: "startup"; Description: "{cm:AutoStartProgram,{#MyAppName}}"; GroupDescription: "{cm:AutoStartProgramGroupDescription}"

[Files]
; On ARM64 Windows the x64 build is installed and runs under emulation; an
; ARM64-native build can be produced from the project if you prefer one.
Source: "bin\x64\Release\{#MyAppExeName}";   DestDir: "{app}"; Flags: ignoreversion; Check: Is64BitInstallMode
Source: "bin\Win32\Release\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion; Check: not Is64BitInstallMode
Source: "README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "LICENSE";   DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"

[Registry]
; Start with Windows through a Run value rather than a Startup-folder shortcut:
; a Run value shows up in Settings > Apps > Startup, where the user expects it,
; and needs no administrator rights.
Root: HKA; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Recaps"; ValueData: """{app}\{#MyAppExeName}"""; Flags: uninsdeletevalue; Tasks: startup
Root: HKCU; Subkey: "Software\Recaps"; Flags: uninsdeletekey

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent

[Code]
const
  WM_CLOSE = $0010;
  RECAPS_MUTEX = 'recaps-D3E743A3-E0F9-47f5-956A-CD15C6548789';

function FindWindow(lpClassName, lpWindowName: String): HWND;
external 'FindWindowW@user32.dll stdcall';

function PostMessage(hWnd: HWND; Msg: Cardinal; wParam, lParam: Longint): Boolean;
external 'PostMessageW@user32.dll stdcall';

function StopRecaps(): Boolean;
var
  Wnd: HWND;
  I, ResultCode: Integer;
begin
  Result := True;
  if not CheckForMutexes(RECAPS_MUTEX) then
    Exit;

  // 1. Try graceful exit by sending WM_CLOSE to Recaps message window
  Wnd := FindWindow('RECAPS', 'Recaps');
  if Wnd = 0 then
    Wnd := FindWindow('RECAPS', '');
  if Wnd <> 0 then
  begin
    PostMessage(Wnd, WM_CLOSE, 0, 0);
    for I := 0 to 15 do
    begin
      Sleep(100);
      if not CheckForMutexes(RECAPS_MUTEX) then
        Exit;
    end;
  end;

  // 2. Forcefully kill recaps.exe using system taskkill
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM recaps.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  for I := 0 to 10 do
  begin
    Sleep(100);
    if not CheckForMutexes(RECAPS_MUTEX) then
      Exit;
  end;

  // 3. If still running (e.g. elevated process), try elevated taskkill
  if CheckForMutexes(RECAPS_MUTEX) then
  begin
    ShellExec('runas', ExpandConstant('{sys}\taskkill.exe'), '/F /IM recaps.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    for I := 0 to 15 do
    begin
      Sleep(100);
      if not CheckForMutexes(RECAPS_MUTEX) then
        Exit;
    end;
  end;

  Result := not CheckForMutexes(RECAPS_MUTEX);
end;

function InitializeSetup(): Boolean;
begin
  StopRecaps();
  Result := True;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if not StopRecaps() then
    Result := ExpandConstant('{cm:CloseRecapsError}')
  else
    Result := '';
end;

function InitializeUninstall(): Boolean;
begin
  StopRecaps();
  Result := True;
end;
