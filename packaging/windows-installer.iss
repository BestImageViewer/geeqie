; SPDX-License-Identifier: GPL-2.0-or-later
; Payload and AppVersion are supplied by windows-portable.py.

[Setup]
AppId=org.geeqie.Geeqie
AppName=Geeqie
AppVersion={#AppVersion}
AppPublisher=Geeqie
AppPublisherURL=https://www.geeqie.org/
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DefaultDirName={localappdata}\Programs\Geeqie
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\bin\geeqie.exe
OutputBaseFilename=geeqie-windows-x86_64-setup
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{userprograms}\Geeqie"; Filename: "{app}\bin\geeqie.exe"; WorkingDir: "{userdocs}"
Name: "{userdesktop}\Geeqie"; Filename: "{app}\bin\geeqie.exe"; WorkingDir: "{userdocs}"; Tasks: desktopicon
