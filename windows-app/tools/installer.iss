; Inno Setup script for the CineLens installer. Built by tools\package.ps1, which stages the files first:
;   ISCC /DAppVersion=0.1.0 /DStageDir=...\dist\CineLens-0.1.0-win64 /DOutputDir=...\dist installer.iss
#ifndef AppVersion
  #error Pass /DAppVersion=x.y.z
#endif
#ifndef StageDir
  #error Pass /DStageDir=<folder with the staged program>
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

[Setup]
; A fixed AppId lets a newer installer upgrade an older install in place. Never change it.
AppId={{6B0E4D52-3C1A-4E7B-9A5F-C1E0A7D93B21}
AppName=CineLens
AppVersion={#AppVersion}
AppVerName=CineLens {#AppVersion}
AppPublisher=Dyumant Labs
AppPublisherURL=https://lab.dyumant.com
AppSupportURL=https://lab.dyumant.com
VersionInfoVersion={#AppVersion}.0
VersionInfoCompany=Dyumant Technology and Solutions LLP
VersionInfoDescription=CineLens installer
VersionInfoProductName=CineLens
DefaultDirName={autopf}\CineLens
DefaultGroupName=CineLens
DisableProgramGroupPage=yes
; Per-user by default (no administrator prompt); the wizard offers an all-users install.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile={#StageDir}\LICENSE
SetupIconFile=..\resources\cinelens.ico
UninstallDisplayIcon={app}\CineLens.exe
UninstallDisplayName=CineLens
OutputDir={#OutputDir}
OutputBaseFilename=CineLens-{#AppVersion}-win64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked
Name: "associate"; Description: "Open CineLens project files (.cinelens) with CineLens"; GroupDescription: "File types:"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\CineLens"; Filename: "{app}\CineLens.exe"
Name: "{group}\Uninstall CineLens"; Filename: "{uninstallexe}"
Name: "{autodesktop}\CineLens"; Filename: "{app}\CineLens.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\.cinelens"; ValueType: string; ValueName: ""; ValueData: "CineLens.Project"; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: associate
Root: HKA; Subkey: "Software\Classes\CineLens.Project"; ValueType: string; ValueName: ""; ValueData: "CineLens project"; Flags: uninsdeletekey; Tasks: associate
Root: HKA; Subkey: "Software\Classes\CineLens.Project\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\CineLens.exe,0"; Tasks: associate
Root: HKA; Subkey: "Software\Classes\CineLens.Project\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\CineLens.exe"" ""%1"""; Tasks: associate

[Run]
Filename: "{app}\CineLens.exe"; Description: "Start CineLens"; Flags: nowait postinstall skipifsilent

; Settings, autosave and recovery files live in the user's profile and are deliberately left alone on uninstall.
