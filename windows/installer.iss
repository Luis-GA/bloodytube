[Setup]
AppId={{6E0B7C52-3E1D-4B7B-9C55-0B7A2D9F4E11}
AppName=BloodyTube
AppVersion={#Version}
AppPublisher=harshabuddala
AppPublisherURL=https://github.com/harshabuddala/bloodytube
DefaultDirName={localappdata}\Programs\BloodyTube
DisableProgramGroupPage=yes
DisableDirPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\out\windows
OutputBaseFilename=BloodyTube-Setup
SetupIconFile=..\packages\gui\bloodytube.ico
UninstallDisplayIcon={app}\bin\BloodyTube.exe
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
CloseApplications=yes

[Tasks]
Name: desktopicon; Description: "Put BloodyTube on the desktop"

[Files]
Source: "..\out\windows\BloodyTube\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{autoprograms}\BloodyTube"; Filename: "{app}\bin\BloodyTube.exe"
Name: "{autodesktop}\BloodyTube"; Filename: "{app}\bin\BloodyTube.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\bin\BloodyTube.exe"; Description: "Open BloodyTube"; Flags: nowait postinstall skipifsilent
