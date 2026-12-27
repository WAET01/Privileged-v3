[Setup]
AppId=PrivilegedVST3
AppName=PRIVILEGED
AppVersion=2.0.0
AppPublisher=Cheena
DefaultDirName={autopf}\PRIVILEGED
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=dist
OutputBaseFilename=PRIVILEGED-Setup
Compression=lzma2
SolidCompression=yes

[InstallDelete]
; the previous FET-76 build has the same plugin ID
Type: filesandordirs; Name: "{commoncf64}\VST3\FET-76.vst3"

[Files]
Source: "build\Privileged_artefacts\Release\VST3\PRIVILEGED.vst3\*"; DestDir: "{commoncf64}\VST3\PRIVILEGED.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs
