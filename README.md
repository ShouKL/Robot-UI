# Robot-UI

面向机器人的配置、控制、仿真与监控一体化 Windows 桌面平台。

![版本](https://img.shields.io/badge/version-v3.0.1-0ea5e9)
![平台](https://img.shields.io/badge/platform-Windows%20x64-blue)
![语言](https://img.shields.io/badge/C%2B%2B-20-00599C)
![图形](https://img.shields.io/badge/graphics-Vulkan-aa298e)
![许可](https://img.shields.io/badge/license-MIT-green)

当前 `master` 为 **v3.0.1** 架构：基于 C++20、Vulkan 与 Dear ImGui（Walnut）构建，集成数据驱动工程工作区、节点逻辑图、单文件通信协议、GStreamer 视频管线与多画面监视墙、原生 C-ABI 插件生态（`.ruiplug`），以及独立的 MuJoCo ROV Simulator 仿真工具。

## 下载与安装

前往 **[GitHub Releases](https://github.com/ShouKL/Robot-UI/releases/latest)** 下载 **`Robot-UI-3.0.1-Setup.exe`**：

- 安装包内置主程序、10 个原生插件、Beyond / C2 / Tutorial 示例工程、独立 ROV Simulator，以及 GStreamer、Vulkan loader、VC++ 运行库等全部依赖。
- 安装向导内置 Vulkan 驱动运行条件预检，**无需安装 CUDA**；安装完成后主程序与仿真器均可直接双击运行，无需管理员权限。

## 核心特性

- **工程工作区（`.rbt`）与可视化编辑器**：统一承载 `.logic`（逻辑节点图）、`.protocol`（自定义 raw / typed 协议）、`.input`（手柄/键盘映射）、`.stream`（RTSP 推流源与硬/软解）与 `.video`（GStreamer 视频处理图），支持全链路 UTF-8 中文路径与外部文件热重载。
- **单文件通信与运行总线**：`.protocol` 同文件管理链路配置、协议类型、插件设置与 typed `read` / `writable` Host Profile；运行时由命名 `Driver` 线程、统一 `ChannelHub` 数据总线与 `ProtocolRuntime` 驱动，支持 Preview（本地安全模拟）与 Live（真机运行）双模式。
- **原生插件生态（`.ruiplug` / ABI v26）**：独立插件工作区与共享 SDK（`rui_plugin.h` / `rui_ui.h` / `rui_util.h` / `rui_channel_tree.h`），内置 10 个官方插件：MAVLink、Data Flow Monitor、SLAM INS、Capture（截图/录屏）、UI Theme、Performance、Snippet Library、Thrust Curve Editor、Hello Native 与简体中文语言包（100% 覆盖主程序界面）。
- **现代化桌面交互体验**：首次启动交互式新手引导与 `Tutorial` 示例工程、统一 `WindowManager` 与 `GpuResourceRegistry` 资源生命周期管理、多主题适配、整文档撤销/重做与后台异步终端。
- **独立物理仿真器（ROV Simulator）**：基于 MuJoCo 与 GStreamer RTSP/MJPEG 推流，可与主程序无缝联调控制链路、传感器遥测与水下视角画面。

## 技术文档

完整技术文档从 **[docs/README.md](docs/README.md)** 开始（[GitHub Wiki](https://github.com/ShouKL/Robot-UI/wiki) 为同步镜像）：

- [系统架构总览](docs/01-系统架构总览.md)
- [工程与文件格式](docs/02-工程与文件格式.md)
- [通信与协议运行时](docs/03-通信与协议运行时.md)
- [逻辑图与数据流](docs/04-逻辑图与数据流.md)
- [界面与编辑器](docs/05-界面与编辑器.md)
- [插件系统](docs/06-插件系统.md)
- [输入、流与视频](docs/07-输入流与视频.md)
- [构建、验证与维护](docs/08-构建验证与维护.md)
- [打开条件与故障排查](docs/09-打开条件与故障排查.md)

## 从源码构建

```powershell
git clone --recursive https://github.com/ShouKL/Robot-UI.git
scripts\Setup.bat
msbuild Robot-UI.slnx /p:Configuration=Debug /p:Platform=x64

# 插件独立解决方案
msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Dist /p:Platform=x64
```

主要依赖环境变量：`VULKAN_SDK`、`GSTREAMER`、`OPENCV`（详见 [构建、验证与维护](docs/08-构建验证与维护.md)）。运行条件与故障排查见 [打开条件与故障排查](docs/09-打开条件与故障排查.md)。

## 目录结构

```text
Robot-UI/src/
  ├── app/          应用生命周期、工作区调度、运行时托管与环境自检
  ├── core/         版本元数据、配置、快捷键、通知总线、GPU 资源注册与工具
  ├── document/     文档会话、撤销/重做命令栈、编辑器注册与抽象基类
  ├── model/        工程、协议、逻辑图、节点库、输入、图传与视频图数据模型
  ├── platform/     原子写盘、UTF-8 文件服务、文件对话框、串口与目录热重载监控
  ├── plugin/       C-ABI 宿主接口、插件实例加载与生命周期管理
  ├── runtime/      bus（总线/状态） / comm（通信驱动） / input（设备） / video（GStreamer）
  └── ui/           canvas（画布基类） / common（窗口/样式/缩略图） / editors / panels
plugins/            10 个原生 .ruiplug 插件工程与共享 SDK（plugins/sdk）
tools/              独立 MuJoCo 物理仿真与推流工具（rov_simulator）
asset/              Beyond / C2 / Tutorial 示例工程与图标资源
docs/               架构与开发技术文档
installer/          Inno Setup 安装脚本（Robot-UI.iss）、Vulkan 预检与品牌素材
Walnut/             Vulkan / Dear ImGui 应用窗口框架层
vendor/             第三方依赖子模块
```

## 许可

MIT License，详见 [LICENSE.txt](LICENSE.txt)。
