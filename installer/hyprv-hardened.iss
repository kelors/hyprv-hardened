; HyprV Hardnd installer (Inno Setup 6). Saved as UTF-8 with BOM (French texts). Built by CI:
;   iscc /DMyAppVersion=2.0.0.0 "/DSourceDir=..\dist\HyprV Hardnd" installer\hyprv-hardened.iss
; Installs into Program Files (only administrators can modify it, so an
; unelevated program can't swap a DLL that hyprv later loads elevated), adds a
; Start-menu shortcut (+ optional desktop one) and an uninstaller.
; Settings in %LOCALAPPDATA%\hyprv are left in place on uninstall.

#ifndef MyAppVersion
  #define MyAppVersion "0.0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\HyprV Hardnd"
#endif

#define MyAppName      "HyprV Hardnd"
#define MyAppPublisher "kelors (hardened fork of jxy-s/hyprv)"
#define MyAppURL       "https://github.com/kelors/hyprv-hardened"
#define MyAppExeName   "HyprV Hardnd.exe"

[Setup]
AppId={{5C7D2E3A-8B1F-4C6E-9A2D-7F3B1E5C9D40}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
UsePreviousAppDir=no
LicenseFile=..\LICENSE
OutputDir=..\dist
OutputBaseFilename=HyprV-Hardnd-Setup-x64
SetupIconFile=..\src\resources\hyprv.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "french";  MessagesFile: "compiler:Languages\French.isl"

[CustomMessages]
english.HvAdminsGroup=Hyper-V access:
english.HvAdminsTask=Add my account to the "Hyper-V Administrators" group (HyprV Hardnd then starts without an administrator prompt; recommended)
english.HvAdminsSignOut=Your account was added to the "Hyper-V Administrators" group. Sign out of Windows and sign back in once: from then on HyprV Hardnd starts without an administrator prompt.
french.HvAdminsGroup=Accès à Hyper-V :
french.HvAdminsTask=Ajouter mon compte au groupe « Administrateurs Hyper-V » (HyprV Hardnd se lance alors sans demande d'administrateur ; recommandé)
french.HvAdminsSignOut=Votre compte a été ajouté au groupe « Administrateurs Hyper-V ». Déconnectez-vous de Windows puis reconnectez-vous une fois : ensuite, HyprV Hardnd se lancera sans demande d'administrateur.

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
; Hyper-V lets members of the built-in "Hyper-V Administrators" group
; (SID S-1-5-32-578, name translated per Windows language) manage it without
; being elevated. HyprV Hardnd then runs unelevated: no UAC prompt at each
; start, and Windows drag-and-drop (moving / tearing out tabs) works, which it
; doesn't in an elevated WinUI app. Only offered when the group exists.
Name: "hvadmins"; Description: "{cm:HvAdminsTask}"; GroupDescription: "{cm:HvAdminsGroup}"; Check: HyperVAdminsGroupExists

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Registry]
; HyprV guest tools (clipboard sharing): the Hyper-V socket service the agents
; in the VMs connect to must be registered on the host (Microsoft: "Make your
; own integration services"). Same id as src\shared\GuestChannel.h.
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows NT\CurrentVersion\Virtualization\GuestCommunicationServices\000eb2da-9836-46c9-bce2-53f5f7779785"; ValueType: string; ValueName: "ElementName"; ValueData: "HyprV Hardnd guest tools"; Flags: uninsdeletekey

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}";  Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[InstallDelete]
; Leftovers of versions <= 1.2.0, installed as "hyprv-hardened" with hyprv.exe.
Type: files; Name: "{autoprograms}\hyprv-hardened.lnk"
Type: files; Name: "{autodesktop}\hyprv-hardened.lnk"

[Run]
; Start as the user who ran the installer (not elevated): hyprv asks for UAC
; itself only when the account isn't in "Hyper-V Administrators".
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent runasoriginaluser
; In-app update (HyprV Hardnd runs this installer with /SILENT /RELAUNCH):
; start the app again once the update is done.
Filename: "{app}\{#MyAppExeName}"; Flags: nowait runasoriginaluser; Check: RelaunchRequested

[Code]
const
  UninstKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{5C7D2E3A-8B1F-4C6E-9A2D-7F3B1E5C9D40}_is1';

function RelaunchRequested: Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/RELAUNCH') = 0 then
      Result := True;
end;

// ---- "Hyper-V Administrators" membership ----------------------------------
// All of it runs in Windows PowerShell 5.1 (present on every supported
// Windows), with ADSI and WMI only: no module that the 32-bit PowerShell
// lacks, and the group is found by its SID, not its translated name.
const
  HvKey = 'SOFTWARE\HyprV Hardnd';
  HvAddedValue = 'HyperVAdminsAddedSid';   // set only when the installer added the account
var
  HvAddedNow: Boolean;
  HvGroupChecked, HvGroupPresent: Boolean;

function PowerShellExe: String;
begin
  Result := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
end;

function RunPs(const Script: String; var Output: String): Integer;
var
  ResultCode: Integer;
  Res: TExecOutput;
  I: Integer;
begin
  Output := '';
  Result := -1;
  if ExecAndCaptureOutput(PowerShellExe,
       '-NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "' + Script + '"',
       '', SW_HIDE, ewWaitUntilTerminated, ResultCode, Res) then
  begin
    Result := ResultCode;
    for I := 0 to GetArrayLength(Res.StdOut) - 1 do
      Output := Output + Trim(Res.StdOut[I]);
  end;
  Log(Format('PowerShell exit %d, output "%s"', [Result, Output]));
end;

// The group exists once Hyper-V is installed.
function HyperVAdminsGroupExists: Boolean;
var
  Output: String;
begin
  if not HvGroupChecked then
  begin
    HvGroupPresent := RunPs('try { $n = (New-Object Security.Principal.SecurityIdentifier ''S-1-5-32-578'').Translate([Security.Principal.NTAccount]).Value; exit 0 } catch { exit 1 }', Output) = 0;
    HvGroupChecked := True;
  end;
  Result := HvGroupPresent;
end;

// The account to add: the owner of Explorer in this Windows session, i.e. the
// person signed in, even when someone else's administrator account elevated
// Setup ("over the shoulder"). No file is involved, so nothing an unelevated
// program could tamper with. Without Explorer (Server Core): Setup's own user.
// Exit codes: 0 added (prints the SID), 10 already a member, 2 no group, 3 no user, 1 error.
procedure AddToHyperVAdmins;
var
  Output: String;
  Code: Integer;
begin
  Code := RunPs(
    '$ErrorActionPreference = ''Stop''; ' +
    'try { $g = (New-Object Security.Principal.SecurityIdentifier ''S-1-5-32-578'').Translate([Security.Principal.NTAccount]).Value.Split(''\'')[-1] } catch { exit 2 }; ' +
    '$sess = (Get-Process -Id $PID).SessionId; ' +
    '$sid = $null; ' +
    'foreach ($e in @(Get-WmiObject Win32_Process -Filter (''Name=''''explorer.exe'''' AND SessionId='' + $sess))) { $o = $e.GetOwnerSid(); if ($o.ReturnValue -eq 0 -and $o.Sid) { $sid = $o.Sid; break } }; ' +
    'if (-not $sid) { $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value }; ' +
    'if (-not $sid) { exit 3 }; ' +
    '$grp = [ADSI](''WinNT://./'' + $g + '',group''); ' +
    // ADSI IsMember() answers False for a member named by SID: compare the
    // members' SIDs instead.
    '$m = @($grp.Invoke(''Members'') | ForEach-Object { (New-Object Security.Principal.SecurityIdentifier ([byte[]]$_.GetType().InvokeMember(''objectSid'', ''GetProperty'', $null, $_, $null)), 0).Value }); ' +
    'if ($m -contains $sid) { Write-Output $sid; exit 10 }; ' +
    'try { $grp.Add(''WinNT://'' + $sid) } catch { exit 1 }; ' +
    'Write-Output $sid; exit 0', Output);
  if Code = 0 then
  begin
    HvAddedNow := True;
    RegWriteStringValue(HKLM, HvKey, HvAddedValue, Output);
    Log('Added to Hyper-V Administrators: ' + Output);
  end
  else if Code = 10 then
    Log('Already in Hyper-V Administrators: ' + Output)
  else
    Log(Format('Could not add the account to Hyper-V Administrators (code %d).', [Code]));
end;

// ---- Guest tools disc held by VMs ------------------------------------------
// A VM with the HYPRV_TOOLS disc in its DVD drive keeps HyprV-Guest-Tools.iso
// open: the update could not replace it. So before installing, the disc is
// taken out of every VM that has it (allowed while a VM runs, like ejecting a
// disc), and after installing, the new disc is put back in the same drives.
// Hyper-V's PowerShell module (64-bit PowerShell; Setup runs in 64-bit mode).
var
  GuestDiscDrives: String;   // "vmId,controller,location;..." taken out before installing

function PsQuoted(const S: String): String;
begin
  Result := S;
  StringChangeEx(Result, '''', '''''', True);   // ' -> '' inside a PowerShell '...' string
end;

function OnlyDriveListChars(const S: String): Boolean;
var
  I: Integer;
begin
  Result := True;
  for I := 1 to Length(S) do
    if Pos(S[I], '0123456789abcdefABCDEF-,;') = 0 then
    begin
      Result := False;
      Exit;
    end;
end;

// Takes the disc (any of these paths) out of every VM. Returns the drives emptied.
function EjectGuestToolsDisc(const Iso1, Iso2: String): String;
var
  Output: String;
begin
  Result := '';
  if RunPs(
    'try { Import-Module Hyper-V -ErrorAction Stop } catch { exit 2 }; ' +
    '$isos = @(''' + PsQuoted(Iso1) + ''', ''' + PsQuoted(Iso2) + '''); $out = @(); ' +
    'foreach ($d in @(Get-VM | Get-VMDvdDrive)) { if ($d.Path -and ($isos -contains $d.Path)) { ' +
    'try { Set-VMDvdDrive -VMDvdDrive $d -Path $null -ErrorAction Stop; $out += ($d.VMId.ToString() + '','' + $d.ControllerNumber + '','' + $d.ControllerLocation) } catch { } } }; ' +
    'Write-Output ($out -join '';''); exit 0', Output) = 0 then
  begin
    if OnlyDriveListChars(Output) then
      Result := Output;
  end;
  Log('Guest tools disc taken out of: "' + Result + '"');
end;

procedure ReinsertGuestToolsDisc(const Drives, Iso: String);
var
  Output: String;
begin
  if (Drives = '') or not OnlyDriveListChars(Drives) then
    Exit;
  RunPs(
    'try { Import-Module Hyper-V -ErrorAction Stop } catch { exit 2 }; ' +
    'foreach ($e in ''' + Drives + '''.Split('';'')) { $p = $e.Split('',''); if ($p.Count -ne 3) { continue }; ' +
    'try { $vm = Get-VM -Id $p[0] -ErrorAction Stop; ' +
    'Get-VMDvdDrive -VM $vm -ControllerNumber $p[1] -ControllerLocation $p[2] -ErrorAction Stop | Set-VMDvdDrive -Path ''' + PsQuoted(Iso) + ''' -ErrorAction Stop; ' +
    'Write-Output (''put back in '' + $p[0] + ''. '') } catch { Write-Output (''not put back in '' + $p[0] + '': '' + $_.Exception.Message + ''. '') } }; exit 0', Output);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if (CurStep = ssPostInstall) and WizardIsTaskSelected('hvadmins') then
    AddToHyperVAdmins;
  if CurStep = ssPostInstall then
    ReinsertGuestToolsDisc(GuestDiscDrives, AddBackslash(ExpandConstant('{app}')) + 'HyprV-Guest-Tools.iso');
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpFinished) and HvAddedNow then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
      CustomMessage('HvAdminsSignOut');
end;

function UninstallKeepsHvAdmins: Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/KEEPHVADMINS') = 0 then
      Result := True;
end;

// Uninstall: take the account out of the group only if this installer put it
// there (not if it was already a member), and not during an update (the new
// version's setup runs the old uninstaller with /KEEPHVADMINS).
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Sid: String;
  ResultCode: Integer;
begin
  // Uninstall: the disc must leave the VMs, or its file can't be deleted.
  if CurUninstallStep = usUninstall then
    EjectGuestToolsDisc(AddBackslash(ExpandConstant('{app}')) + 'HyprV-Guest-Tools.iso', '');
  if (CurUninstallStep <> usPostUninstall) or UninstallKeepsHvAdmins then
    Exit;
  if not RegQueryStringValue(HKLM, HvKey, HvAddedValue, Sid) then
    Exit;
  // Only a SID (S-1-...) is ever passed on.
  if (Length(Sid) < 8) or (Copy(Sid, 1, 4) <> 'S-1-') or (Pos('''', Sid) > 0) or (Pos('"', Sid) > 0) or (Pos(' ', Sid) > 0) then
    Exit;
  // Output (member before / after) goes to the uninstall log.
  ExecAndLogOutput(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
    '-NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "' +
    'try { $g = (New-Object Security.Principal.SecurityIdentifier ''S-1-5-32-578'').Translate([Security.Principal.NTAccount]).Value.Split(''\'')[-1]; ' +
    'function Has { @(([ADSI](''WinNT://./'' + $g + '',group'')).Invoke(''Members'') | ForEach-Object { (New-Object Security.Principal.SecurityIdentifier ([byte[]]$_.GetType().InvokeMember(''objectSid'', ''GetProperty'', $null, $_, $null)), 0).Value }) -contains ''' + Sid + ''' }; ' +
    '$m = Has; Write-Output (''group='' + $g + '' member before='' + $m); ' +
    'if ($m) { ([ADSI](''WinNT://./'' + $g + '',group'')).Remove(''WinNT://' + Sid + ''') }; ' +
    'Write-Output (''member after='' + (Has)) } catch { Write-Output $_.Exception.Message; exit 1 }"',
    '', SW_HIDE, ewWaitUntilTerminated, ResultCode, nil);
  Log(Format('Removed from Hyper-V Administrators (exit %d): %s', [ResultCode, Sid]));
  if not RegDeleteValue(HKLM, HvKey, HvAddedValue) then
    Log('Could not delete the registry note ' + HvKey + '\' + HvAddedValue);
  RegDeleteKeyIfEmpty(HKLM, HvKey);
end;

// Clean update: before installing, silently run the uninstaller of the version
// already installed (same AppId, whatever its folder). It removes exactly the
// files that version installed, so files the new version no longer ships
// (e.g. an old Windows App SDK DLL) don't stay behind. Settings in
// %LOCALAPPDATA%\hyprv are not touched by the uninstaller.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  UninstallString, OldDir: String;
  ResultCode, Waited: Integer;
begin
  Result := '';
  if not RegQueryStringValue(HKLM, UninstKey, 'InstallLocation', OldDir) then
    OldDir := '';
  // Before anything else: VMs must let go of the guest tools disc (see above).
  if OldDir <> '' then
    GuestDiscDrives := EjectGuestToolsDisc(AddBackslash(ExpandConstant('{app}')) + 'HyprV-Guest-Tools.iso',
                                           AddBackslash(RemoveBackslashUnlessRoot(OldDir)) + 'HyprV-Guest-Tools.iso')
  else
    GuestDiscDrives := EjectGuestToolsDisc(AddBackslash(ExpandConstant('{app}')) + 'HyprV-Guest-Tools.iso', '');
  if not RegQueryStringValue(HKLM, UninstKey, 'UninstallString', UninstallString) then
    Exit;
  Log('Removing the previous version: ' + UninstallString);
  // /KEEPHVADMINS: an update must not take the account out of "Hyper-V
  // Administrators" (uninstallers that don't know the switch ignore it).
  if not Exec(RemoveQuotes(UninstallString), '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /KEEPHVADMINS', '',
              SW_HIDE, ewWaitUntilTerminated, ResultCode) then
  begin
    Log('Previous uninstaller could not be started; installing over it.');
    Exit;
  end;
  // The uninstaller finishes its work in a second process and deletes its
  // own unins000.dat / unins000.exe LAST. Wait (max 60 s) until both are gone:
  // otherwise its late cleanup would delete the NEW version's uninstaller.
  Waited := 0;
  while (OldDir <> '') and (Waited < 60000) and
        (FileExists(AddBackslash(OldDir) + 'unins000.dat') or
         FileExists(AddBackslash(OldDir) + 'unins000.exe')) do
  begin
    Sleep(250);
    Waited := Waited + 250;
  end;
  Sleep(500);
  Log(Format('Previous version removed (exit code %d, waited %d ms).', [ResultCode, Waited]));
end;
