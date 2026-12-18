# Robot-UI

面向机器人的配置、控制、仿真与监控一体化 Windows 桌面应用。

![平台](https://img.shields.io/badge/platform-Windows%20x64-blue)
![语言](https://img.shields.io/badge/C%2B%2B-20-00599C)
![图形](https://img.shields.io/badge/graphics-Vulkan-aa298e)

当前 `master` 为 **3.0.0** 架构：数据驱动文档、原生插件、ChannelHub 数据总线、Vulkan/ImGui 编辑器，以及独立的 ROV Simulator 仿真工具。

## 文档

完整技术文档从 **[docs/README.md](docs/README.md)** 开始：

- [系统架构总览](docs/01-系统架构总览.md)
- [工程与文件格式](docs/02-工程与文件格式.md)
- [通信与协议运行时](docs/03-通信与协议运行时.md)
- [逻辑图与数据流](docs/04-逻辑图与数据流.md)
- [界面与编辑器](docs/05-界面与编辑器.md)
- [插件系统](docs/06-插件系统.md)
- [输入、流与视频](docs/07-输入流与视频.md)
- [构建、验证与维护](docs/08-构建验证与维护.md)
- [打开条件与故障排查](docs/09-打开条件与故障排查.md)

GitHub Wiki 是这些文档的镜像。

## 核心内容

- **`.protocol` 单文件协议**：连接、协议类型、插件设置、typed 的 `read` / `writable` Host Profile 同文件；raw 字段只分 `fixed / computed / writable`。
- **原生插件**：MAVLink typed 协议、数据流监视、SLAM/INS、截图录制、主题、性能监视、片段库等。
- **运行链路**：named Driver 线程 + ChannelHub + ProtocolRuntime，文档保存后通过 `DocumentKind` 事件回流。
- **编辑体验**：Protocol Editor 整文档撤销/重做；可停靠工作区；浅色主题；实时窗口缩放。
- **交付**：Inno Setup 安装向导（Vulkan 运行条件预检、权限修复、快捷方式、卸载），以及独立 ROV Simulator / MuJoCo 4.1 工具。

## 构建

```powershell
git clone --recursive https://github.com/ShouKL/Robot-UI.git
scripts\Setup.bat
msbuild Robot-UI.slnx /p:Configuration=Debug /p:Platform=x64
# 插件单独一套解决方案
msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Dist /p:Platform=x64
```

依赖与详细步骤见 [构建、验证与维护](docs/08-构建验证与维护.md)。主要环境变量：`VULKAN_SDK`、`GSTREAMER`、`OPENCV`。

运行条件（尤其是 **Vulkan 显卡驱动**）和安装时的预检说明见 [打开条件与故障排查](docs/09-打开条件与故障排查.md)。Robot-UI **不需要 CUDA**。

## 目录

```
Robot-UI/src/      app / core / editor / graph / io / model / plugin / runtime / ui
plugins/           原生插件工程与 SDK
tools/             独立工具（rov_simulator）
asset/             示例工程与视觉资源
docs/              当前文档（docs/README.md 为入口）
installer/         Inno Setup 安装向导源文件、品牌素材与预览
Walnut/            Vulkan / ImGui 窗口层
vendor/            第三方子模块（部分使用 ShouKL fork 的兼容分支）
```

## 许可

MIT，见 [LICENSE.txt](LICENSE.txt)。
