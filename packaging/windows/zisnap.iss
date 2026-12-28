#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef StageDir
  #define StageDir "..\..\build\windows-msvc\stage"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\build\packages"
#endif
#ifndef OutputBaseName
  #define OutputBaseName "Zi-Snap-windows-x64-setup"
#endif
#ifndef AppIcon
  #define AppIcon "..\..\src\app\resources\ZiSnap.ico"
#endif

[Setup]
AppId={{7E8B5F21-3C4A-4B9E-8F12-6A9D2C4E1B08}
AppName=Zi-Snap
AppVersion={#AppVersion}
AppVerName=Zi-Snap {#AppVersion}
AppPublisher=Zi-Snap
AppPublisherURL=https://github.com/zhang1253778/Zi-Snap
AppSupportURL=https://github.com/zhang1253778/Zi-Snap/issues
DefaultDirName={autopf}\Zi-Snap
DefaultGroupName=Zi-Snap
AllowNoIcons=yes
LicenseFile={#StageDir}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseName}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile={#AppIcon}
UninstallDisplayIcon={app}\bin\ZiSnap.exe
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Zi-Snap"; Filename: "{app}\bin\ZiSnap.exe"
Name: "{group}\{cm:UninstallProgram,Zi-Snap}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Zi-Snap"; Filename: "{app}\bin\ZiSnap.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\bin\ZiSnap.exe"; Description: "{cm:LaunchProgram,Zi-Snap}"; Flags: nowait postinstall skipifsilent
