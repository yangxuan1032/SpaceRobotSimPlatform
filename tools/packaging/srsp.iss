; Inno Setup 6 template for the SRSP Windows installer.
;
; The staging tree is produced by tools/packaging/Pack-Srsp.ps1:
;   pwsh -File tools/packaging/Pack-Srsp.ps1 -BuildDir <release> -OutDir dist -Version 0.1.0 -Check
;
; Then build the installer with:
;   iscc tools/packaging/srsp.iss /DStageDir=dist\stage /DVersion=0.1.0
;
; This template is not exercised by CI: the build machines have no Inno Setup.
; Treat a manual run as required before shipping an installer.

#ifndef StageDir
  #define StageDir "..\..\dist\stage"
#endif
#ifndef Version
  #define Version "0.1.0"
#endif
#define AppName "SRSP"
#define AppPublisher "SRSP contributors"
#define AppExe "srsp-studio.exe"

[Setup]
AppId={{8D0B3C2A-5E7B-4A1F-9C3D-6F2E1A4B7C90}
AppName={#AppName}
AppVersion={#Version}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\SRSP
DefaultGroupName={#AppName}
UninstallDisplayIcon={app}\{#AppExe}
Compression=lzma2
SolidCompression=yes
ArchitecturesAllowed=x64compatible
OutputDir=..\..\dist
#ifdef PerUser
OutputBaseFilename=srsp-{#Version}-win64-user-setup
#else
OutputBaseFilename=srsp-{#Version}-win64-setup
#endif
WizardStyle=modern
; Default is a machine-wide install; -PerUser builds a per-user variant that
; needs no elevation (used by the automated install/uninstall check).
#ifdef PerUser
PrivilegesRequired=lowest
#else
PrivilegesRequired=admin
#endif
PrivilegesRequiredOverridesAllowed=commandline

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional icons:"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{group}\SRSP Studio"; Filename: "{app}\{#AppExe}"
Name: "{group}\SRSP CLI"; Filename: "{app}\srsp-cli.exe"
Name: "{autodesktop}\SRSP Studio"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "Launch SRSP Studio"; Flags: nowait postinstall skipifsilent
