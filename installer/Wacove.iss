; Wacove Windows Desktop Installer (Inno Setup 6 / 7)
; Fixed secure install path ({autopf}\Wacove) + auto-trusted public certificate enables
; Windows Kernel Band 2 (uiAccess=true / ZBID_UIACCESS) out-of-the-box on any Windows 10/11 x64 PC.

#ifndef MyAppVersion
  #define MyAppVersion "1.2.0"
#endif

#ifndef StageDir
  #define StageDir "..\build-installer-stage"
#endif

#ifndef OutDir
  #define OutDir "..\dist"
#endif

#define MyAppName "Wacove"
#define MyAppPublisher "Wacove"
#define MyAppExeName "Wacove.exe"
#define MyAppCertName "WacoveLocal.cer"
#define MyAppDesc "macOS 风格 Windows 灵动刘海"

[Setup]
; Stable AppId GUID enables seamless in-place upgrades without uninstalling or losing user config.
AppId={{7B6E8C94-3F2A-4D1B-9C8E-5A4F1E2D3C01}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
VersionInfoVersion={#MyAppVersion}.0
VersionInfoDescription={#MyAppName} 安装程序
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}

; Windows AppInfo mandates uiAccess=true binaries reside inside system Program Files.
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UsedUserAreasWarning=no
DefaultDirName={autopf}\{#MyAppName}
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
DefaultGroupName={#MyAppName}

OutputDir={#OutDir}
OutputBaseFilename=Wacove-Setup-{#MyAppVersion}
SetupIconFile=..\res\icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName}

Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
DisableWelcomePage=no
ShowLanguageDialog=no

CloseApplications=yes
RestartApplications=no

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
chinesesimplified.WelcomeLabel2=本向导将在您的电脑上安装 [name/ver]（{#MyAppDesc}）。%n%n为启用系统最高置顶层（Band 2 / UIAccess，防止与任务栏或 MyFinder 抢焦点），程序将自动安装到 C:\Program Files\Wacove（仅占约 1 MB），并自动配置本机安全签名证书。%n%n如您此前使用旧版 YLand，所有个人设置与提醒事项将自动无损迁移。

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加选项:"
Name: "autostart"; Description: "开机自动启动 Wacove（推荐）"; GroupDescription: "附加选项:"

[Files]
Source: "{#StageDir}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\WacoveDropHelper.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\{#MyAppCertName}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Comment: "{#MyAppDesc}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Comment: "{#MyAppDesc}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "{#MyAppName}"; ValueData: """{app}\{#MyAppExeName}"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
; Auto-trust the public code-signing certificate so Windows AppInfo grants Kernel Band 2 (uiAccess=true)
Filename: "{sys}\certutil.exe"; Parameters: "-addstore -f Root ""{app}\{#MyAppCertName}"""; StatusMsg: "正在配置系统置顶安全证书..."; Flags: runhidden waituntilterminated
Filename: "{sys}\certutil.exe"; Parameters: "-addstore -f TrustedPublisher ""{app}\{#MyAppCertName}"""; StatusMsg: "正在信任发布者签名..."; Flags: runhidden waituntilterminated

; Launch through desktop Explorer under the original non-elevated user token => Medium + TokenUIAccess (Band 2)
Filename: "{win}\explorer.exe"; Parameters: """{app}\{#MyAppExeName}"""; Description: "立即启动 {#MyAppName}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[Code]
procedure StopRunningInstances();
var
  ResultCode: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM WacoveDropHelper.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM {#MyAppExeName}', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM YLand.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  // Clean legacy YLand autostart entry so both apps never launch simultaneously
  RegDeleteValue(HKEY_CURRENT_USER, 'Software\Microsoft\Windows\CurrentVersion\Run', 'YLand');
  Sleep(350);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  StopRunningInstances();
  Result := '';
end;

function InitializeUninstall(): Boolean;
begin
  StopRunningInstances();
  Result := True;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  RoamingDir, LocalDir: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    RegDeleteValue(HKEY_CURRENT_USER, 'Software\Microsoft\Windows\CurrentVersion\Run', '{#MyAppName}');
    RegDeleteValue(HKEY_CURRENT_USER, 'Software\Microsoft\Windows\CurrentVersion\Run', 'YLand');

    RoamingDir := ExpandConstant('{userappdata}\{#MyAppName}');
    LocalDir := ExpandConstant('{localappdata}\{#MyAppName}');
    if DirExists(RoamingDir) or DirExists(LocalDir) then
    begin
      if MsgBox('是否同时清理 Wacove 的个人配置文件与日志？' + #13#10 + '(如果计划稍后重新安装，建议点击“否”保留设置)', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      begin
        if DirExists(RoamingDir) then
          DelTree(RoamingDir, True, True, True);
        if DirExists(LocalDir) then
          DelTree(LocalDir, True, True, True);
      end;
    end;
  end;
end;
