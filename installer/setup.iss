[Setup]
AppName=METREAL EQ
AppVersion=0.1.0
AppPublisher=Metreal
DefaultDirName={autopf}\METREAL EQ
DefaultGroupName=METREAL EQ
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
OutputDir=Output
OutputBaseFilename=METREAL-EQ-Setup

[Files]
Source: "..\build\MetrealEQ_artefacts\Release\Standalone\METREAL EQ.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\MetrealEQ_artefacts\Release\VST3\METREAL EQ.vst3\*"; DestDir: "{commoncf64}\VST3\METREAL EQ.vst3"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{group}\METREAL EQ"; Filename: "{app}\METREAL EQ.exe"
