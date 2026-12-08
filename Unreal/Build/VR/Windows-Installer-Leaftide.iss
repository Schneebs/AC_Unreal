; AC:Unreal (Leaftide): Thwargle's AC:Unreal with the Leaftide additions, installed beside
; the stock client (own AppId and folder). Built by Build-WindowsInstaller.ps1 -Leaftide.
; The setup file keeps the stock name AC-Unreal-Setup-v<number>.exe because the in-game
; updater only accepts that name.
#ifndef PayloadDir
  #error PayloadDir must point to the verified, extracted Windows release
#endif
[Setup]
AppId={{0D1A32D9-72C7-482B-AE29-FB3D03B4557E}
AppName=AC:Unreal (Leaftide)
AppVersion={#ProductVersion}
AppPublisher=Schneebs, based on AC:Unreal by Thwargle
AppPublisherURL=https://github.com/Schneebs/AC_Unreal
AppSupportURL=https://github.com/Schneebs/AC_Unreal/issues
AppUpdatesURL=https://github.com/Schneebs/AC_Unreal/releases/latest
DefaultDirName={localappdata}\Programs\ACUnreal-Leaftide
DefaultGroupName=AC Unreal (Leaftide)
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
DisableProgramGroupPage=yes
WizardStyle=modern
WizardImageFile={#BrandWizard}
WizardSmallImageFile={#BrandMark}
WizardImageBackColor=$00181B11
SetupIconFile={#BrandIcon}
UninstallDisplayIcon={app}\AC-Icon.ico
Uninstallable=not IsPortableUpdate
CreateUninstallRegKey=not IsPortableUpdate
OutputDir={#ReleaseDir}
OutputBaseFilename=AC-Unreal-Setup-v{#ReleaseNumber}
Compression=lzma2/fast
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
LicenseFile={#PayloadDir}\LICENSE
InfoBeforeFile={#PayloadDir}\README-WINDOWS.txt
VersionInfoVersion={#ProductVersion}
VersionInfoProductName=AC:Unreal (Leaftide)
VersionInfoDescription=AC:Unreal (Leaftide) Setup

[Tasks]
Name: desktopicon; Description: "Create an AC:Unreal (Leaftide) desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: checkedonce
Name: vrdesktopicon; Description: "Create an AC:VR (Leaftide, SteamVR) desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked

[Files]
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#BrandIcon}"; DestDir: "{app}"; DestName: "AC-Icon.ico"; Flags: ignoreversion
Source: "{#Prerequisites}"; DestDir: "{app}\Prerequisites"; Flags: ignoreversion
Source: "{#GameInput}"; DestDir: "{app}\Prerequisites"; Flags: ignoreversion
Source: "{#SourcePath}..\..\..\tools\ilt\Copy-ACUnrealProfile.ps1"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\AC Unreal (Leaftide)"; Filename: "{app}\ACUnreal.exe"; Parameters: "-nohmd"; Check: not IsPortableUpdate; WorkingDir: "{app}"; IconFilename: "{app}\AC-Icon.ico"
Name: "{group}\AC VR (Leaftide, SteamVR)"; Filename: "{app}\AC-VR.bat"; Check: not IsPortableUpdate; WorkingDir: "{app}"; IconFilename: "{app}\AC-Icon.ico"
Name: "{group}\Copy settings from AC:Unreal"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\Copy-ACUnrealProfile.ps1"" -Pause"; Check: not IsPortableUpdate; WorkingDir: "{app}"; IconFilename: "{app}\AC-Icon.ico"
Name: "{group}\Setup guide (Thwargle)"; Filename: "https://thwargle.com/unreal/"; Check: not IsPortableUpdate
Name: "{autodesktop}\AC Unreal (Leaftide)"; Filename: "{app}\ACUnreal.exe"; Parameters: "-nohmd"; Check: not IsPortableUpdate; WorkingDir: "{app}"; IconFilename: "{app}\AC-Icon.ico"; Tasks: desktopicon
Name: "{autodesktop}\AC VR (Leaftide, SteamVR)"; Filename: "{app}\AC-VR.bat"; Check: not IsPortableUpdate; WorkingDir: "{app}"; IconFilename: "{app}\AC-Icon.ico"; Tasks: vrdesktopicon

[Run]
Filename: "{app}\Prerequisites\vc_redist.x64.exe"; Parameters: "/install /norestart"; Description: "Install or update Microsoft Visual C++ runtime (required)"; Check: NeedsVisualCppRuntime; Flags: postinstall shellexec skipifsilent waituntilterminated
Filename: "{app}\Prerequisites\GameInputRedist.msi"; Description: "Install or update Microsoft GameInput (required)"; Check: NeedsGameInputRuntime; Flags: postinstall shellexec skipifsilent waituntilterminated
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\Copy-ACUnrealProfile.ps1"" -Yes -Pause"; Description: "Copy my settings, saved logins and plugins from AC:Unreal"; Check: ShouldOfferProfileCopy; WorkingDir: "{app}"; Flags: postinstall skipifsilent waituntilterminated
Filename: "{app}\ACUnreal.exe"; Parameters: "-nohmd"; Description: "Open AC:Unreal (Leaftide)"; WorkingDir: "{app}"; Flags: postinstall nowait skipifsilent unchecked

[Messages]
WelcomeLabel2=This installs AC:Unreal (Leaftide): Thwargle's AC:Unreal desktop client and AC:VR for SteamVR, with the Leaftide additions. It installs beside the standard AC:Unreal and does not replace it.%n%nThe new graphics stay off until you turn on Enhanced world under Graphics Options.%n%nYou will need your own updated Asheron's Call DAT files and a community server account. Thwargle's setup guide is at thwargle.com/unreal.

[Code]
#include "Windows-Prerequisites.iss"

procedure CurStepChanged(CurStep: TSetupStep);
var
  ProjectDir: String;
begin
  ProjectDir := ExpandConstant('{app}\ACUnreal');
  if (CurStep = ssInstall) and FileExists(ExpandConstant('{app}\ACUnreal.exe'))
     and not FileExists(ProjectDir + '\catalog-client.txt') then begin
    ForceDirectories(ProjectDir);
    SaveStringToFile(ProjectDir + '\legacy-client-install.txt', 'upgrade', False);
  end;
  if CurStep = ssPostInstall then
    SaveStringToFile(ProjectDir + '\catalog-client.txt', '1', False);
end;

function IsPortableUpdate(): Boolean;
begin
  Result := ExpandConstant('{param:ACPORTABLE|0}') = '1';
end;

// The standard AC:Unreal's profile folder (it keeps its profile inside its own install).
function StockProfileDir(): String;
var
  Location: String;
begin
  if not RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{1A8CDD07-D4C5-4F9E-9788-08636A6D7C31}_is1', 'InstallLocation', Location) then
    Location := ExpandConstant('{localappdata}\Programs\ACUnreal');
  Result := RemoveBackslashUnlessRoot(Location) + '\ACUnreal\Saved';
end;

// Offered on a fresh install only: the standard client has a profile and this install has none yet.
function ShouldOfferProfileCopy(): Boolean;
begin
  Result := (not IsPortableUpdate()) and DirExists(StockProfileDir())
    and (CompareText(StockProfileDir(), ExpandConstant('{app}\ACUnreal\Saved')) <> 0)
    and (not DirExists(ExpandConstant('{app}\ACUnreal\Saved\Login')))
    and (not DirExists(ExpandConstant('{app}\ACUnreal\Saved\ClientPlugins')));
end;
