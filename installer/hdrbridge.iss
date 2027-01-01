#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #error SourceDir must point to the prepared portable directory
#endif
#ifndef OutputDir
  #error OutputDir must point to the installer output directory
#endif
#ifndef RepoRoot
  #error RepoRoot must point to the repository root
#endif
#ifndef SetupBaseName
  #define SetupBaseName "HDRBridge-v" + AppVersion + "-Windows-x64-Setup"
#endif

[Setup]
AppId={{9CE72A91-8875-47E1-A03A-643ED99AD78B}
AppName=HDR Bridge
AppVersion={#AppVersion}
AppVerName=HDR Bridge {#AppVersion}
AppPublisher=HDR Bridge
AppPublisherURL=https://github.com/RockLithium/hdrbridge
AppSupportURL=https://github.com/RockLithium/hdrbridge/issues
AppUpdatesURL=https://github.com/RockLithium/hdrbridge/releases
DefaultDirName={autopf}\HDR Bridge
DefaultGroupName=HDR Bridge
DisableProgramGroupPage=yes
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename={#SetupBaseName}
SetupIconFile={#RepoRoot}\desktop\assets\hdrbridge.ico
UninstallDisplayIcon={app}\hdrbridge.exe
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
SetupLogging=yes
UsePreviousAppDir=yes
UsePreviousGroup=yes
UsePreviousTasks=yes
DisableDirPage=no
ChangesEnvironment=yes
ChangesAssociations=yes
VersionInfoVersion={#AppVersion}.0
VersionInfoCompany=HDR Bridge
VersionInfoDescription=HDR Bridge Windows x64 Installer
VersionInfoProductName=HDR Bridge
VersionInfoProductVersion={#AppVersion}
VersionInfoTextVersion={#AppVersion}
InfoBeforeFile={#SourceDir}\licenses\HDRBridge-Source.txt

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
LastErrorMessage=%1.%nError %2: %3
SetupAppRunningError=Setup has detected that %1 is currently running.%nPlease close all instances of it now, then click OK to continue, or Cancel to exit.
UninstallAppRunningError=Uninstall has detected that %1 is currently running.%nPlease close all instances of it now, then click OK to continue, or Cancel to exit.
ExitSetupMessage=Setup is not complete. If you exit now, the program will not be installed.%nYou may run Setup again at another time to complete the installation.%nExit Setup?
InvalidPath=You must enter a full path with drive letter; for example:%nC:\APP%nor a UNC path in the form:%n\\server\share
DiskSpaceWarning=Setup requires at least %1 KB of free space to install, but the selected drive only has %2 KB available.%nDo you want to continue anyway?
BadDirName32=Folder names cannot include any of the following characters:%n%1
DirExists=The folder:%n%1%nalready exists. Would you like to install to that folder anyway?
DirDoesntExist=The folder:%n%1%ndoes not exist. Would you like the folder to be created?
PreviousInstallNotCompleted=The installation/removal of a previous program was not completed. You will need to restart your computer to complete that installation.%nAfter restarting your computer, run Setup again to complete the installation of [name].
PrepareToInstallNeedsRestart=Setup must restart your computer. After restarting your computer, run Setup again to complete the installation of [name].%nWould you like to restart now?
FinishedRestartMessage=To complete the installation of [name], Setup must restart your computer.%nWould you like to restart now?
SetupAborted=Setup was not completed.%nPlease correct the problem and run Setup again.
UninstalledMost=%1 uninstall complete.%nSome elements could not be removed. These can be removed manually.
UninstalledAndNeedsRestart=To complete the uninstallation of %1, your computer must be restarted.%nWould you like to restart now?

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked
Name: "addtopath"; Description: "Add HDR Bridge CLI to PATH"; Flags: unchecked

[InstallDelete]
Type: files; Name: "{app}\docs\COMPATIBILITY_MATRIX.md"
Type: files; Name: "{app}\docs\METADATA.md"
Type: files; Name: "{app}\docs\CONVERSION_FIDELITY.md"
Type: dirifempty; Name: "{app}\docs"
Type: files; Name: "{app}\assets\frame-logos\LICENSE-yiyin.txt"
Type: files; Name: "{app}\assets\frame-logos\songdian-w.svg"
Type: files; Name: "{app}\LICENSE.txt"

[INI]
Filename: "{app}\installed.dat"; Section: "Install"; Key: "CurrentUser"; String: "0"; Check: IsAdminInstallMode
Filename: "{app}\installed.dat"; Section: "Install"; Key: "CurrentUser"; String: "1"; Check: not IsAdminInstallMode

[UninstallDelete]
Type: files; Name: "{app}\installed.dat"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "hdrbridge-cli.exe"; Flags: ignoreversion recursesubdirs createallsubdirs; AfterInstall: RecordPackageFile

[Registry]
; Offer Open with for individual photos. Windows retains the user's default handler.
Root: HKA; Subkey: "Software\Classes\HDRBridge.Photo"; ValueType: string; ValueData: "HDR Bridge"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\HDRBridge.Photo\DefaultIcon"; ValueType: string; ValueData: """{app}\hdrbridge.exe"",0"
Root: HKA; Subkey: "Software\Classes\HDRBridge.Photo\shell\open"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Document"
Root: HKA; Subkey: "Software\Classes\HDRBridge.Photo\shell\open\command"; ValueType: string; ValueData: """{app}\hdrbridge.exe"" ""%1"""
#dim PhotoTypes[20] {"avif", "bmp", "exr", "gif", "heif", "heic", "hif", "hsp", "jpg", "jpeg", "jpe", "jfif", "jxl", "jxr", "wdp", "hdp", "png", "tif", "tiff", "webp"}
#define PhotoIndex
#sub RegisterPhoto
Root: HKA; Subkey: "Software\Classes\.{#PhotoTypes[PhotoIndex]}\OpenWithProgids"; ValueType: string; ValueName: "HDRBridge.Photo"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty
#endsub
#for {PhotoIndex = 0; PhotoIndex < DimOf(PhotoTypes); PhotoIndex++} RegisterPhoto

[Icons]
Name: "{group}\HDR Bridge"; Filename: "{app}\hdrbridge.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\HDR Bridge"; Filename: "{app}\hdrbridge.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\hdrbridge.exe"; Parameters: "--post-install"; Description: "{cm:LaunchProgram,HDR Bridge}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\hdrbridge.exe"; Parameters: "--post-install"; Flags: nowait runasoriginaluser skipifnotsilent; Check: IsAppUpdate

[Code]
const
  WM_CLOSE = $0010;

function FindNextWindow(Parent, After: HWND; ClassName, Title: Longint): HWND;
  external 'FindWindowExW@user32.dll stdcall';
function WindowMarker(Window: HWND; Name: string): THandle;
  external 'GetPropW@user32.dll stdcall';
function WindowCaption(Window: HWND; Text: string; MaxCount: Integer): Integer;
  external 'GetWindowTextW@user32.dll stdcall';
function WindowProcess(Window: HWND; var PID: Cardinal): Cardinal;
  external 'GetWindowThreadProcessId@user32.dll stdcall';
function ProcessPath(Process: THandle; Flags: Cardinal; Path: string; var Size: Cardinal): Boolean;
  external 'QueryFullProcessImageNameW@kernel32.dll stdcall';
function PostMessage(hWnd: HWND; Msg: UINT; wParam, lParam: Longint): Boolean;
  external 'PostMessageW@user32.dll stdcall';

function OpenEvent(Access: Cardinal; Inherit: Boolean; Name: string): THandle;
  external 'OpenEventW@kernel32.dll stdcall';
function SignalEvent(Event: THandle): Boolean;
  external 'SetEvent@kernel32.dll stdcall';
function OpenProcess(Access: Cardinal; Inherit: Boolean; PID: Cardinal): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function WaitForSingleObject(Handle: THandle; Timeout: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';

function IsAppUpdate(): Boolean;
begin
  Result := ExpandConstant('{param:UPDATEPID|}') <> '';
end;

#include "cli_path.iss"

function CanReplace(Path: string): Boolean;
var
  Stream: TFileStream;
begin
  Result := False;
  try
    Stream := TFileStream.Create(Path, fmOpenReadWrite or fmShareExclusive);
    Stream.Free;
    Result := True;
  except
  end;
end;

function WaitUntilReplaceable(Path: string; var Retries: Integer): Boolean;
begin
  Result := not FileExists(Path) or CanReplace(Path);
  while not Result and (Retries > 0) do
  begin
    Dec(Retries);
    Sleep(100);
    Result := not FileExists(Path) or CanReplace(Path);
  end;
end;

var
  AppClosed: Boolean;

function PrepareToInstall(var NeedsRestart: Boolean): string;
var
  PID: string;
  AppDir: string;
  Process, Ready: THandle;
  Retries, Attempts: Integer;
begin
  Result := '';
  AppDir := ExpandConstant('{app}');
  if WizardIsTaskSelected('addtopath') then
  begin
    Result := CliPathError(AppDir + '\bin');
    if Result <> '' then
    begin
      if not IsAppUpdate() then Exit;
      Log('CLI PATH preflight: ' + Result);
      Result := '';
    end;
  end;
  if not IsAppUpdate() then Exit;
  if (CompareText(AppDir, ExpandConstant('{param:UPDATEPATH|}')) <> 0) or
     not FileExists(AppDir + '\installed.dat') then
  begin
    Result := 'The installation directory has changed. Run Setup manually.';
    Exit;
  end;
  { Share two seconds of retries across the CLI preflight and all file checks. }
  Retries := 20;
  if not WaitUntilReplaceable(AppDir + '\bin\hdrbridge.exe', Retries) or
     not WaitUntilReplaceable(AppDir + '\hdrbridge-console.dll', Retries) then
  begin
    Result := 'Close all HDR Bridge CLI instances before updating.';
    Exit;
  end;
  if not AppClosed then
  begin
    PID := ExpandConstant('{param:UPDATEPID|}');
    Result := 'Could not close HDR Bridge. Close it and run Setup manually.';
    Process := OpenProcess($00100000, False, StrToIntDef(PID, 0));
    if Process = 0 then Exit;
    try
      Ready := OpenEvent($00100002, False, 'Local\HDRBridgeUpdate-' + PID);
      if Ready = 0 then Exit;
      try
        if not SignalEvent(Ready) then Exit;
        { The initiator resets Ready if another instance cannot safely close. }
        for Attempts := 1 to 300 do
        begin
          if WaitForSingleObject(Process, 100) = 0 then Break;
          if WaitForSingleObject(Ready, 0) <> 0 then
          begin
            Result := 'Close all other HDR Bridge and CLI instances before updating.';
            Exit;
          end;
        end;
        if WaitForSingleObject(Process, 0) <> 0 then Exit;
        AppClosed := True;
        Result := '';
      finally
        CloseHandle(Ready);
      end;
    finally
      CloseHandle(Process);
    end;
  end;
  if not WaitUntilReplaceable(AppDir + '\hdrbridge.exe', Retries) or
     not WaitUntilReplaceable(AppDir + '\bin\hdrbridge.exe', Retries) or
     not WaitUntilReplaceable(AppDir + '\hdrbridge-console.dll', Retries) then
    Result := 'Close all other HDR Bridge and CLI instances before updating.';
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Caption: string;
begin
  if CurPageID = wpPreparing then
  begin
    Caption := WizardForm.PreparingLabel.Caption;
    while StringChangeEx(Caption, #13#10#13#10, #13#10, True) > 0 do;
    WizardForm.PreparingLabel.Caption := Caption;
  end;
end;

{ The marker also covers viewer and single-photo windows. Older versions and
  builds without the update service may only have a caption. }
function IsBridgeWindow(Window: HWND): Boolean;
var
  Caption: string;
  Count: Integer;
  Suffix: string;
begin
  Result := WindowMarker(Window, 'HDRBridgeUpdateWindow') <> 0;
  if Result then Exit;
  SetLength(Caption, 512);
  Count := WindowCaption(Window, Caption, 512);
  SetLength(Caption, Count);
  Suffix := ' ' + #8212 + ' HDR Bridge';
  Result := (Caption = 'HDR Bridge') or (Copy(Caption, Count - Length(Suffix) + 1, Length(Suffix)) = Suffix);
end;

{ Keep portable builds and parallel installations running. }
function InstalledWindow(After: HWND): HWND;
var
  PID, Size: Cardinal;
  Process: THandle;
  Path: string;
begin
  Result := After;
  while True do
  begin
    Result := FindNextWindow(0, Result, 0, 0);
    if Result = 0 then Exit;
    if WindowProcess(Result, PID) <> 0 then
    begin
      Process := OpenProcess($1000, False, PID);
      if Process <> 0 then
      try
        Size := 32768;
        SetLength(Path, Size);
        if ProcessPath(Process, 0, Path, Size) then
          if CompareText(Copy(Path, 1, Size), ExpandConstant('{app}\hdrbridge.exe')) = 0 then
            if IsBridgeWindow(Result) then Exit;
      finally
        CloseHandle(Process);
      end;
    end;
  end;
end;

function InitializeUninstall(): Boolean;
var
  AppWindow, NextWindow: HWND;
  Attempts: Integer;
begin
  Result := True;
  AppWindow := InstalledWindow(0);
  if AppWindow = 0 then
    Exit;

  if MsgBox(
       'HDR Bridge is currently running.' + #13#10 +
       'Close it now and continue uninstalling?',
       mbConfirmation, MB_YESNO) <> IDYES then
  begin
    Result := False;
    Exit;
  end;

  while AppWindow <> 0 do
  begin
    NextWindow := InstalledWindow(AppWindow);
    PostMessage(AppWindow, WM_CLOSE, 0, 0);
    AppWindow := NextWindow;
  end;
  for Attempts := 1 to 50 do
  begin
    Sleep(100);
    if InstalledWindow(0) = 0 then
      Exit;
  end;

  MsgBox(
    'HDR Bridge could not be closed. Finish or cancel any active conversion, '
    + 'close the application, and run the uninstaller again.',
    mbError, MB_OK);
  Result := False;
end;
