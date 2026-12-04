[Setup]
AppId={{6AF07E31-B386-45CE-A741-640A3B12191B}
AppName=OpenBooth
AppVersion={#ReleaseVersion}
VersionInfoVersion={#ReleaseVersion}
VersionInfoCompany=OpenBooth
VersionInfoDescription=OpenBooth Setup
AppPublisher=OpenBooth
AppPublisherURL=https://github.com/ughhlarpers/openbooth
DefaultDirName={localappdata}\Programs\OpenBooth
DefaultGroupName=OpenBooth
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0
OutputBaseFilename={#OutputName}
SetupIconFile={#ProductIcon}
UninstallDisplayIcon={app}\OpenBooth.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
CloseApplications=no
RestartApplications=no
#ifdef ReleaseSigning
SignTool=OpenBooth
SignedUninstaller=yes
#endif

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\OpenBooth"; Filename: "{app}\OpenBooth.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\OpenBooth"; Filename: "{app}\OpenBooth.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\OpenBooth.exe"; Description: "Start OpenBooth"; Flags: postinstall nowait skipifsilent unchecked
