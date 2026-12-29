#ifndef AppVersion
  #define AppVersion "0.4.0"
#endif

#ifndef RepoRoot
  #define RepoRoot ".."
#endif

#ifndef OutputDir
  #define OutputDir "..\dist"
#endif

[Setup]
AppId={{7B6F5C4D-9A2E-4E8B-B1D3-8C4F2A1E9D60}
AppName=LumenWall
AppVersion={#AppVersion}
AppVerName=LumenWall {#AppVersion}
AppPublisher=Amesguine Abderrahmane
AppPublisherURL=https://github.com/abderrahmane-amesguine/LumenWall
AppSupportURL=https://github.com/abderrahmane-amesguine/LumenWall/issues
AppUpdatesURL=https://github.com/abderrahmane-amesguine/LumenWall/releases
DefaultDirName={localappdata}\Programs\LumenWall
DefaultGroupName=LumenWall
AllowNoIcons=yes
LicenseFile={#RepoRoot}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=LumenWall-Setup-v{#AppVersion}-win64
SetupIconFile={#RepoRoot}\assets\branding\LumenWall.ico
UninstallDisplayIcon={app}\LumenWall.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
AppMutex=Local\LumenWallSingleInstanceMutex
CloseApplications=yes
CloseApplicationsFilter=LumenWall.exe
RestartApplications=yes
VersionInfoVersion={#AppVersion}.0

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "startup"; Description: "Launch LumenWall automatically when Windows starts"; GroupDescription: "Startup:"

[Files]
Source: "{#RepoRoot}\target\release\LumenWall.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RepoRoot}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RepoRoot}\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\LumenWall"; Filename: "{app}\LumenWall.exe"
Name: "{group}\Uninstall LumenWall"; Filename: "{uninstallexe}"
Name: "{autodesktop}\LumenWall"; Filename: "{app}\LumenWall.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "LumenWall"; ValueData: """{app}\LumenWall.exe"""; Flags: uninsdeletevalue; Tasks: startup

[Run]
Filename: "{app}\LumenWall.exe"; Description: "{cm:LaunchProgram,LumenWall}"; Flags: nowait postinstall skipifsilent
