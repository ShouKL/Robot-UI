; Robot-UI Windows installer
; Build:
;   ISCC.exe installer\Robot-UI.iss
;   (optional overrides: /DMyPayload="path\to\dist" /DMyOutputDir="path\to\out")

#define MyAppName "Robot-UI"
#define MyAppVersion "3.0.1"
#define MyAppPublisher "Robot-UI"
#define MyAppDir "bin\Dist-windows-x86_64\Robot-UI"
#define MyAppExe "Robot-UI.exe"
#define MySimDir "tools\rov_simulator"
#define MySimExe "rov_simulator.exe"
#define RepoRoot SourcePath + "\.."
#ifndef MyPayload
  #define MyPayload RepoRoot + "\..\Robot-UI-" + MyAppVersion + "-windows-x86_64\Robot-UI-" + MyAppVersion + "-windows-x86_64"
#endif
#ifndef MyOutputDir
  #define MyOutputDir RepoRoot + "\.."
#endif
#define MyArtDir SourcePath + "\assets"

[Setup]
AppId={{BA57AEBD-8CBA-4824-8ABF-6F0A7CA7C6E9}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppComments=机器人配置、控制、仿真与监控一体化平台
AppCopyright=Copyright (C) Robot-UI
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppName} {#MyAppVersion} Windows 安装向导
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}.0
VersionInfoVersion={#MyAppVersion}.0
DefaultDirName={autopf}\Robot-UI
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
DisableDirPage=no
DisableWelcomePage=no
AllowNoIcons=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=commandline
CloseApplications=yes
RestartApplications=no
LicenseFile={#RepoRoot}\LICENSE.txt
OutputDir={#MyOutputDir}
OutputBaseFilename=Robot-UI-{#MyAppVersion}-Setup
SetupIconFile={#RepoRoot}\asset\picture\Kernel.ico
WizardImageFile={#MyArtDir}\wizard-large.png
WizardSmallImageFile={#MyArtDir}\wizard-small.png
UninstallDisplayName={#MyAppName} {#MyAppVersion}
UninstallDisplayIcon={app}\{#MyAppDir}\{#MyAppExe}
WizardStyle=modern dynamic
Compression=lzma2/max
SolidCompression=yes
LZMANumBlockThreads=4
SetupLogging=yes
UsePreviousAppDir=yes
ShowLanguageDialog=no

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
chinesesimplified.SetupWindowTitle=Robot-UI {#MyAppVersion} 安装向导
chinesesimplified.WelcomeLabel2=即将安装 [name/ver]。%n%n主程序、10 个扩展插件、示例工程和独立 ROV Simulator 将一并安装。
chinesesimplified.FinishedLabel=Robot-UI 已成功安装。%n%n点击“完成”退出安装向导，或选择下方选项立即运行程序。
english.SetupWindowTitle=Robot-UI {#MyAppVersion} Setup

[Tasks]
Name: "desktopicon"; Description: "创建 Robot-UI 桌面快捷方式(&D)"; GroupDescription: "附加任务:"
Name: "desktopiconsim"; Description: "创建 ROV Simulator 桌面快捷方式(&S)"; GroupDescription: "附加任务:"

[Dirs]
; Robot-UI writes logs, imgui.ini, thumbnail cache, plugin data and default.kernel
; next to the installed files. Permit standard users to update those files so the
; app does not require "Run as administrator" after installation.
Name: "{app}"; Permissions: users-modify

[Files]
; Keep the two preflight helpers first and uncompressed: they are extracted
; before the wizard becomes visible. Putting them inside the solid payload
; made Windows show the wizard only after a multi-second decompression, which
; also caused the wizard to open behind other windows.
Source: "{#MyArtDir}\VulkanProbe.exe"; Flags: dontcopy nocompression
Source: "{#MyPayload}\bin\Dist-windows-x86_64\Robot-UI\vulkan-1.dll"; Flags: dontcopy nocompression
; Main application, sample projects, plugins and the standalone simulator.
; Excludes runtime logs from any previous test run; the app creates them as needed.
Source: "{#MyPayload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#RepoRoot}\LICENSE.txt"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{group}\Robot-UI"; Filename: "{app}\{#MyAppDir}\{#MyAppExe}"; WorkingDir: "{app}\{#MyAppDir}"; Comment: "Robot-UI {#MyAppVersion}"
Name: "{group}\ROV Simulator"; Filename: "{app}\{#MySimDir}\bin\Dist-windows-x86_64\{#MySimExe}"; WorkingDir: "{app}\{#MySimDir}"; Comment: "ROV Simulator (MuJoCo)"
Name: "{group}\卸载 Robot-UI"; Filename: "{uninstallexe}"; Comment: "卸载 Robot-UI"
Name: "{autodesktop}\Robot-UI"; Filename: "{app}\{#MyAppDir}\{#MyAppExe}"; WorkingDir: "{app}\{#MyAppDir}"; Tasks: desktopicon
Name: "{autodesktop}\ROV Simulator"; Filename: "{app}\{#MySimDir}\bin\Dist-windows-x86_64\{#MySimExe}"; WorkingDir: "{app}\{#MySimDir}"; Tasks: desktopiconsim

[Run]
Filename: "{app}\{#MyAppDir}\{#MyAppExe}"; Description: "运行 Robot-UI"; WorkingDir: "{app}\{#MyAppDir}"; Check: VulkanAvailable; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#MySimDir}\bin\Dist-windows-x86_64\{#MySimExe}"; Description: "运行 ROV Simulator"; WorkingDir: "{app}\{#MySimDir}"; Flags: nowait postinstall skipifsilent unchecked

[UninstallDelete]
Type: filesandordirs; Name: "{app}\{#MyAppDir}\logs"
Type: filesandordirs; Name: "{app}\{#MyAppDir}\gstreamer-1.0\registry.x86_64.bin"

[Code]
var
  PreflightResult: Integer;
  RequirementsPageID: Integer;

function RunPreflight: Integer;
var
  ResultCode: Integer;
  ProbePath: String;
begin
  { Both helpers are flagged dontcopy in [Files], so extract them only for
    the duration of Setup. vulkan-1.dll is bundled so the probe does not
    depend on the system having a Vulkan loader installed. }
  ExtractTemporaryFile('VulkanProbe.exe');
  ExtractTemporaryFile('vulkan-1.dll');
  ProbePath := ExpandConstant('{tmp}\VulkanProbe.exe');
  if Exec(ProbePath, '', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Result := ResultCode
  else
    Result := 10;
end;

function BuildPreflightMessage(CheckCode: Integer): String;
begin
  if CheckCode = 0 then
    Result :=
      '[通过] Windows 10/11 x64' + #13#10 +
      '[通过] 检测到可用的 Vulkan 显卡驱动' + #13#10 +
      '[通过] GStreamer、Vulkan loader、VC 运行库已随安装包附带' + #13#10#13#10 +
      '显卡支持 Vulkan 即可：NVIDIA、AMD、Intel 的独立显卡或集成显卡都可以，' +
      '不需要安装 CUDA，也不需要另装 DirectX 运行库。' + #13#10#13#10 +
      '安装完成后直接双击快捷方式运行 Robot-UI，无需管理员权限。'
  else
    Result :=
      '[未通过] 未检测到可用的 Vulkan 显卡驱动（检测码 ' + IntToStr(CheckCode) + '）' + #13#10#13#10 +
      'Robot-UI 的窗口基于 Vulkan；驱动缺失或过旧时，双击后程序会直接退出。' + #13#10#13#10 +
      '建议先做：' + #13#10 +
      '1. 到 NVIDIA / AMD / Intel 官网安装最新显卡驱动。' + #13#10 +
      '2. 双显卡笔记本请同时更新独显和核显驱动，并在 Windows 的“设置 → 系统 → 显示 → 显卡”中把 Robot-UI 设为“高性能”。' + #13#10 +
      '3. 远程桌面、虚拟机、Windows 沙盒和“Microsoft 基本显示驱动程序”通常没有 Vulkan，请在本地桌面运行。' + #13#10 +
      '4. 不需要装 CUDA；GStreamer、Vulkan loader、VC 运行库已随安装包提供。' + #13#10#13#10 +
      '仍可继续安装。更新显卡驱动后直接再次双击 Robot-UI 即可，不用重新安装。';
end;

procedure InitializeWizard;
var
  RequirementsPage: TOutputMsgMemoWizardPage;
begin
  PreflightResult := RunPreflight;
  Log(Format('Vulkan preflight exit code: %d', [PreflightResult]));
  RequirementsPage := CreateOutputMsgMemoPage(
    wpWelcome,
    '运行条件检查',
    '避免安装后打不开，请先确认以下条件。',
    'Robot-UI {#MyAppVersion} 运行条件',
    BuildPreflightMessage(PreflightResult));
  RequirementsPageID := RequirementsPage.ID;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = RequirementsPageID) and (PreflightResult <> 0) then
  begin
    if MsgBox(
      '当前没有检测到可用的 Vulkan 显卡驱动。' + #13#10#13#10 +
      'Robot-UI 安装后可能无法打开。建议先取消安装并更新显卡驱动。' + #13#10#13#10 +
      '仍要继续安装吗？',
      mbConfirmation, MB_YESNO or MB_DEFBUTTON2) <> IDYES then
      Result := False;
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  { The preflight runs before the first page is visible. After a UAC prompt
    Windows may not let the new process activate itself, so explicitly bring
    the wizard to front once it has a page to show. }
  if (CurPageID = wpWelcome) or (CurPageID = RequirementsPageID) then
    BringToFrontAndRestore();
  if (CurPageID = wpFinished) and (PreflightResult <> 0) then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
      '注意：安装前没有检测到可用的 Vulkan 显卡驱动。' + #13#10 +
      '请先更新显卡驱动，再运行 Robot-UI。';
end;

function VulkanAvailable: Boolean;
begin
  Result := PreflightResult = 0;
end;
