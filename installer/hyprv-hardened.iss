; hyprv-hardened installer (Inno Setup 6). Built by CI:
;   iscc /DMyAppVersion=1.2.0.0 /DSourceDir=..\dist\hyprv-hardened installer\hyprv-hardened.iss
; Installs into Program Files (only administrators can modify it, so an
; unelevated program can't swap a DLL that hyprv later loads elevated), adds a
; Start-menu shortcut (+ optional desktop one) and an uninstaller.
; Settings in %LOCALAPPDATA%\hyprv are left in place on uninstall.

#ifndef MyAppVersion
  #define MyAppVersion "0.0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\hyprv-hardened"
#endif

#define MyAppName      "hyprv-hardened"
#define MyAppPublisher "kelors (hardened fork of jxy-s/hyprv)"
#define MyAppURL       "https://github.com/kelors/hyprv-hardened"
#define MyAppExeName   "hyprv.exe"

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
LicenseFile=..\LICENSE
OutputDir=..\dist
OutputBaseFilename=hyprv-hardened-setup-x64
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

[Run]
; Start as the user who ran the installer (not elevated): hyprv asks for UAC
; itself only when the account isn't in "Hyper-V Administrators".
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent runasoriginaluser
