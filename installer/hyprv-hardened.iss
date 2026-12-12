; HyprV Hardnd installer (Inno Setup 6). Built by CI:
;   iscc /DMyAppVersion=1.9.0.0 "/DSourceDir=..\dist\HyprV Hardnd" installer\hyprv-hardened.iss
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

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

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
  if not RegQueryStringValue(HKLM, UninstKey, 'UninstallString', UninstallString) then
    Exit;
  if not RegQueryStringValue(HKLM, UninstKey, 'InstallLocation', OldDir) then
    OldDir := '';
  Log('Removing the previous version: ' + UninstallString);
  if not Exec(RemoveQuotes(UninstallString), '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART', '',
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
