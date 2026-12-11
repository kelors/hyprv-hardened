; HyprV Hardnd installer (Inno Setup 6). Built by CI:
;   iscc /DMyAppVersion=1.4.0.0 "/DSourceDir=..\dist\HyprV Hardnd" installer\hyprv-hardened.iss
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

[Code]
// Versions <= 1.2.0 installed into "Program Files\hyprv-hardened" under the same
// AppId. Uninstall that copy silently first, so the rename doesn't leave an old
// folder / exe behind (settings in %LOCALAPPDATA%\hyprv are kept).
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  UninstallString: String;
  ResultCode: Integer;
  OldDir: String;
begin
  Result := '';
  if RegQueryStringValue(HKLM, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{5C7D2E3A-8B1F-4C6E-9A2D-7F3B1E5C9D40}_is1',
       'InstallLocation', OldDir) then
  begin
    if (CompareText(RemoveBackslashUnlessRoot(OldDir), RemoveBackslashUnlessRoot(ExpandConstant('{app}'))) <> 0) and
       RegQueryStringValue(HKLM, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{5C7D2E3A-8B1F-4C6E-9A2D-7F3B1E5C9D40}_is1',
       'UninstallString', UninstallString) then
    begin
      Exec(RemoveQuotes(UninstallString), '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART', '',
           SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end;
end;
