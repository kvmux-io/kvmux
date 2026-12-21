; SPDX-License-Identifier: Apache-2.0
; The Windows installer of kvmux, for Inno Setup 6.7 or later: one installer for x64 and ARM64.
; It carries both builds and installs the one that matches the machine's processor. The
; installer itself is a 32-bit program, which both kinds of Windows run.
;
;   ISCC /DAppVersion=0.1.0 /DX64Dir=path\to\x64\bin /DArm64Dir=path\to\arm64\bin ^
;        /DOutputDir=out packaging\windows\kvmux.iss
;
; The two folders are builds as they come out of the build (programs and DLLs side by side).
; Version numbers with a suffix (0.1.0-rc1) are fine.

#ifndef AppVersion
  #error Give the version: /DAppVersion=0.1.0
#endif
#ifndef X64Dir
  #error Give the x64 build's folder: /DX64Dir=...
#endif
#ifndef Arm64Dir
  #error Give the ARM64 build's folder: /DArm64Dir=...
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif
#define Branding "..\..\branding"

[Setup]
; Never change the AppId: Windows knows an installed kvmux by it, and an update replaces it.
AppId={{18F7386D-E763-4BBE-BE03-7280CA4E19A1}
AppName=kvmux
AppVersion={#AppVersion}
AppVerName=kvmux {#AppVersion}
AppPublisher=kvmux
AppPublisherURL=https://github.com/kvmux-io/kvmux
AppSupportURL=https://github.com/kvmux-io/kvmux/issues
AppCopyright=Copyright 2026 Adam Haile. Apache License 2.0.
; 64-bit Windows only, on x64 or ARM64, and the programs go where 64-bit programs go.
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
DefaultDirName={autopf}\kvmux
DefaultGroupName=kvmux
DisableProgramGroupPage=yes
; For this user without a question from Windows, or for everyone when the person asks for that.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir={#OutputDir}
OutputBaseFilename=kvmux-{#AppVersion}-windows-setup
SetupIconFile={#Branding}\windows\kvmux.ico
UninstallDisplayIcon={app}\kvmux.exe
UninstallDisplayName=kvmux
WizardStyle=modern
WizardImageFile={#Branding}\installer\windows\wizard-side-164x314.png,{#Branding}\installer\windows\wizard-side-164x314@2x.png
WizardSmallImageFile={#Branding}\installer\windows\wizard-header-55x58.png,{#Branding}\installer\windows\wizard-header-55x58@2x.png
Compression=lzma2/max
SolidCompression=yes
CloseApplications=yes
VersionInfoProductName=kvmux
VersionInfoDescription=kvmux Setup
VersionInfoCopyright=Copyright 2026 Adam Haile

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; One of the two builds, by the machine's processor. An x64 Windows never has IsArm64.
Source: "{#X64Dir}\*"; DestDir: "{app}"; Excludes: "*.pdb,*.ilk"; Flags: ignoreversion recursesubdirs; Check: not IsArm64
Source: "{#Arm64Dir}\*"; DestDir: "{app}"; Excludes: "*.pdb,*.ilk"; Flags: ignoreversion recursesubdirs; Check: IsArm64
Source: "..\..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\..\NOTICE"; DestDir: "{app}"; DestName: "NOTICE.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\kvmux"; Filename: "{app}\kvmux.exe"
Name: "{autodesktop}\kvmux"; Filename: "{app}\kvmux.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\kvmux.exe"; Description: "{cm:LaunchProgram,kvmux}"; Flags: nowait postinstall skipifsilent
