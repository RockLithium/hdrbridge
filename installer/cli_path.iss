const
  PathStateKey = 'Software\HDR Bridge\Installer';

function EnvironmentKey(): string;
begin
  if IsAdminInstallMode then
    Result := 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
  else
    Result := 'Environment';
end;

function SameDirectory(A, B: string): Boolean;
begin
  A := RemoveBackslashUnlessRoot(RemoveQuotes(Trim(A)));
  B := RemoveBackslashUnlessRoot(RemoveQuotes(Trim(B)));
  Result := CompareText(A, B) = 0;
end;

{ Keep the original spelling, order and unexpanded variables of unrelated entries. }
function FindEntry(var Value: string; Entry: string; Remove: Boolean): Boolean;
var
  Start, I: Integer;
begin
  Result := False;
  Start := 1;
  for I := 1 to Length(Value) + 1 do
    if (I > Length(Value)) or (Value[I] = ';') then
    begin
      if SameDirectory(Copy(Value, Start, I - Start), Entry) then
      begin
        if Remove then
        begin
          if Start > 1 then Delete(Value, Start - 1, I - Start + 1)
          else Delete(Value, Start, I);
        end;
        Result := True;
        Exit;
      end;
      Start := I + 1;
    end;
end;

function GetFileAttributes(Path: string): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function CliPathError(Bin: string): string;
begin
  Result := '';
  if Pos(';', Bin) <> 0 then
    Result := 'Choose a directory without semicolons or uncheck Add HDR Bridge CLI to PATH.';
end;

function QueryRegistryType(Root: Integer; Key, Name: string; Flags: Cardinal;
  var Kind: Cardinal; Data, Size: THandle): Integer;
  external 'RegGetValueW@advapi32.dll stdcall';

function WritePath(Key, Value: string): Boolean;
var
  Kind: Cardinal;
  Root: Integer;
begin
  if IsAdminInstallMode then Root := HKLM else Root := HKCU;
  if RegValueExists(Root, Key, 'Path') then
  begin
    { RRF_NOEXPAND keeps an existing REG_EXPAND_SZ distinguishable from REG_SZ. }
    if QueryRegistryType(Root, Key, 'Path', $10000006, Kind, 0, 0) <> 0 then
    begin
      Result := False;
      Exit;
    end;
    if Kind = 1 then
    begin
      Result := RegWriteStringValue(Root, Key, 'Path', Value);
      Exit;
    end;
  end;
  Result := RegWriteExpandStringValue(Root, Key, 'Path', Value);
end;

procedure ApplyCliPath(Uninstalling: Boolean);
var
  Bin, Owned, Value, Original, Key, Problem: string;
  Selected, Present: Boolean;
begin
  Bin := ExpandConstant('{app}\bin');
  Key := EnvironmentKey();
  RegQueryStringValue(HKA, PathStateKey, 'OwnedBin', Owned);
  if Uninstalling and not SameDirectory(Owned, Bin) then Exit;
  if RegValueExists(HKA, Key, 'Path') and
     not RegQueryStringValue(HKA, Key, 'Path', Value) then
    RaiseException('Cannot read PATH.');
  Original := Value;
  Selected := False;
  if not Uninstalling then
  begin
    Selected := WizardIsTaskSelected('addtopath');
    if WizardSilent and Selected and RegValueExists(HKA, PathStateKey, 'Removed') then Exit;
    if Selected then
    begin
      Problem := CliPathError(Bin);
      if Problem <> '' then
      begin
        Log('Skipping CLI PATH registration: ' + Problem);
        Selected := False;
      end;
    end;
    RegDeleteValue(HKA, PathStateKey, 'Removed');
  end;
  if Owned <> '' then
  begin
    Present := FindEntry(Value, Owned, False);
    if Selected and SameDirectory(Owned, Bin) and Present then Exit;
    { Do not undo a manual removal on an unattended upgrade. }
    if Selected and not Present and WizardSilent then
    begin
      RegDeleteValue(HKA, PathStateKey, 'OwnedBin');
      RegWriteStringValue(HKA, PathStateKey, 'Removed', '1');
      Exit;
    end;
    if Present then FindEntry(Value, Owned, True);
    Owned := '';
  end;
  if Selected and not FindEntry(Value, Bin, False) then
  begin
    if (Value <> '') and (Value[Length(Value)] <> ';') then Value := Value + ';';
    Value := Value + Bin;
    Owned := Bin;
  end;
  if Value <> Original then
    if not WritePath(Key, Value) then
      RaiseException('Cannot update PATH.');
  if Owned = '' then
  begin
    RegDeleteValue(HKA, PathStateKey, 'OwnedBin');
    RegDeleteKeyIfEmpty(HKA, PathStateKey);
  end
  else if not RegWriteStringValue(HKA, PathStateKey, 'OwnedBin', Owned) then
    RaiseException('Cannot save the HDR Bridge PATH setting.');
end;

procedure UpdateCliPath(Uninstalling: Boolean);
begin
  try
    ApplyCliPath(Uninstalling);
  except
    Log('CLI PATH update failed: ' + GetExceptionMessage);
  end;
end;

{ On a move, only retire files recorded by this installer and still unchanged. }
var
  PackageFiles: string;

procedure RecordFile(Path: string);
begin
  if FileExists(Path) then
    PackageFiles := PackageFiles + GetSHA256OfFile(Path) + Path + #10;
end;

procedure RecordPackageFile();
begin
  RecordFile(ExpandConstant(CurrentFileName));
end;

function PlainDirectory(Path: string): Boolean;
begin
  Result := False;
  if Copy(Path, 2, 2) <> ':\' then Exit;
  while Length(Path) > 3 do
  begin
    if (GetFileAttributes(Path) and $400) <> 0 then Exit;
    Path := ExtractFileDir(Path);
  end;
  Result := True;
end;

procedure RetirePreviousFiles(OldDir, Files: string);
var
  Entries: TStringList;
  I: Integer;
  Path, Dir, Hash, Prefix: string;
begin
  Prefix := AddBackslash(OldDir);
  Entries := TStringList.Create;
  try
    Entries.Text := Files;
    for I := 0 to Entries.Count - 1 do
    begin
      Hash := Copy(Entries[I], 1, 64);
      Path := Copy(Entries[I], 65, MaxInt);
      Dir := ExtractFileDir(Path);
      if (CompareText(Copy(Path, 1, Length(Prefix)), Prefix) <> 0) or not FileExists(Path) or
         not PlainDirectory(Dir) then Continue;
      try
        if (GetSHA256OfFile(Path) = Hash) and DeleteFile(Path) then
          while not SameDirectory(Dir, OldDir) and RemoveDir(Dir) do
            Dir := ExtractFileDir(Dir);
      except
        Log('Kept old file: ' + Path);
      end;
    end;
  finally
    Entries.Free;
  end;
  RemoveDir(OldDir);
end;

{ An 8.3 path or a substituted drive can point back to the active installation. }
function GetTempFileName(Dir, Prefix: string; Unique: Cardinal; Buffer: string): Cardinal;
  external 'GetTempFileNameW@kernel32.dll stdcall';

function DistinctDirectories(OldDir, AppDir: string): Boolean;
var
  Probe: string;
begin
  Result := False;
  if (OldDir = '') or SameDirectory(OldDir, AppDir) or not DirExists(OldDir) or
     (Pos(Lowercase(AddBackslash(OldDir)), Lowercase(AddBackslash(AppDir))) = 1) or
     (Pos(Lowercase(AddBackslash(AppDir)), Lowercase(AddBackslash(OldDir))) = 1) or
     not PlainDirectory(AppDir) or not PlainDirectory(OldDir) then Exit;
  SetLength(Probe, 260);
  if GetTempFileName(AppDir, 'hbu', 0, Probe) = 0 then Exit;
  SetLength(Probe, Pos(#0, Probe) - 1);
  try
    Result := not FileExists(AddBackslash(OldDir) + ExtractFileName(Probe));
  finally
    DeleteFile(Probe);
  end;
end;

procedure CommitPackage();
var
  OldDir, OldFiles, AppDir, Uninstaller: string;
begin
  AppDir := ExpandConstant('{app}');
  Uninstaller := ExpandConstant('{uninstallexe}');
  RecordFile(AppDir + '\installed.dat');
  RecordFile(Uninstaller);
  RecordFile(ChangeFileExt(Uninstaller, '.dat'));
  RegQueryStringValue(HKA, PathStateKey, 'Directory', OldDir);
  RegQueryStringValue(HKA, PathStateKey, 'Files', OldFiles);
  if RegWriteStringValue(HKA, PathStateKey, 'Directory', AppDir) and
     RegWriteStringValue(HKA, PathStateKey, 'Files', PackageFiles) and
     DistinctDirectories(OldDir, AppDir) then
    RetirePreviousFiles(OldDir, OldFiles);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then UpdateCliPath(False);
  if CurStep = ssDone then CommitPackage();
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Dir: string;
begin
  if CurUninstallStep = usUninstall then UpdateCliPath(True);
  if (CurUninstallStep = usPostUninstall) and
     RegQueryStringValue(HKA, PathStateKey, 'Directory', Dir) and
     SameDirectory(Dir, ExpandConstant('{app}')) then
  begin
    RegDeleteValue(HKA, PathStateKey, 'Directory');
    RegDeleteValue(HKA, PathStateKey, 'Removed');
    RegDeleteValue(HKA, PathStateKey, 'Files');
    RegDeleteKeyIfEmpty(HKA, PathStateKey);
  end;
end;
