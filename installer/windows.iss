#define Version "1.13.1"
[Setup]
AppId={{7C1B8E52-3C47-4C0B-9B7E-C1A551C11FE1}
AppName=Classic Live
AppVersion={#Version}
AppPublisher=Classic
DefaultDirName={autopf}\Classic Live
DefaultGroupName=Classic Live
OutputDir=..\dist
OutputBaseFilename=Classic-Live-{#Version}-Windows-Instalador
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes
Compression=lzma2
SolidCompression=yes
UninstallDisplayIcon={app}\Classic Live.exe
[Files]
Source: "..\build\ClassicLive_artefacts\Release\Classic Live.exe"; DestDir: "{app}"; Flags: ignoreversion
; ONNX Runtime (BPM) e o runtime do Visual C++ que ele usa
Source: "..\build\ClassicLive_artefacts\Release\*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\ClassicLive_artefacts\Release\onnxruntime-LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\ClassicLive_artefacts\Release\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\ClassicLive_artefacts\Release\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
[Icons]
Name: "{group}\Classic Live"; Filename: "{app}\Classic Live.exe"
Name: "{autodesktop}\Classic Live"; Filename: "{app}\Classic Live.exe"; Tasks: desktopicon
[Tasks]
Name: desktopicon; Description: "Criar atalho na Área de Trabalho"
[Registry]
Root: HKA; Subkey: "Software\Classes\.classiclive"; ValueType: string; ValueData: "ClassicLive.Concert"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\ClassicLive.Concert\shell\open\command"; ValueType: string; ValueData: """{app}\Classic Live.exe"" ""%1"""; Flags: uninsdeletekey
[Run]
Filename: "{app}\Classic Live.exe"; Description: "Abrir o Classic Live"; Flags: nowait postinstall skipifsilent
