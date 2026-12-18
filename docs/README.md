# Robot-UI 技术文档

面向机器人的配置、控制、仿真与监控一体化 Windows 桌面应用。
技术栈以 **C++20 + Walnut + ImGui + Vulkan** 为宿主，集成 GStreamer、MuJoCo、
WinSock 与可选的 OpenCV。

> 本目录已按当前源码重新整理，不沿用旧的 `rgraph`、独立 `.profile`、
> `runtime` 字段等说法。

## 文档地图

| 文档 | 内容 | 适合 |
|---|---|---|
| [01 · 系统架构总览](01-系统架构总览.md) | 分层、模块目录、关键对象、启动生命周期、线程边界、架构不变量 | 先读这一篇 |
| [02 · 工程与文件格式](02-工程与文件格式.md) | `.rbt` / `.protocol` / `.logic` / `.input` / `.stream` / `.video` 的当前职责 | 维护者、工具链 |
| [03 · 通信与协议运行时](03-通信与协议运行时.md) | raw 帧协议、typed 插件协议、字典与 Host Profile、传输与 Driver | 通信 / 嵌入式 |
| [04 · 逻辑图与数据流](04-逻辑图与数据流.md) | 逻辑求值、节点绑定、ChannelHub、数据流监视、预览与运行 | 算法 / 逻辑图 |
| [05 · 界面与编辑器](05-界面与编辑器.md) | 面板分工、文档会话、保存/重载、撤销、主题与实时缩放 | UI / 日常开发 |
| [06 · 插件系统](06-插件系统.md) | 原生插件 ABI、Host API、扩展点、内置插件清单 | 插件开发者 |
| [07 · 输入、流与视频](07-输入流与视频.md) | 手柄输入、流配置、视频图与运行时、监视墙 | 多媒体 |
| [08 · 构建、验证与维护](08-构建验证与维护.md) | 环境依赖、构建、调试开关、冒烟回归项、已知维护陷阱 | 提交代码前 |
| [09 · 打开条件与故障排查](09-打开条件与故障排查.md) | Vulkan 显卡驱动条件、安装预检、打不开时的处理 | 安装/交付用户 |

## 先记住这 8 条

1. **`.protocol` 是一个协议的完整来源**：连接、协议类型、插件设置、typed 的
   `read` / `writable` 都在同一个文件里；没有独立的 `.profile` 文件或会话。
2. **Host Profile 只描述“选什么、怎么展示”**：typed 协议由插件提供完整字典，
   宿主通过 `read` / `writable` 引用字典中的消息、命令、字段。
3. **raw 字段的来源只有三种**：`fixed`、`computed`、`writable`。旧 `runtime`
   已归入 `writable`；raw 的 Logic 输出优先于 ChannelHub 的默认值。
4. **运行时只认 ChannelHub**：协议、输入、逻辑输出和插件都在同一个通道总线上
   发布/订阅/写入；`RuntimeManager` 只有 `Stopped / Preview / Live`。
5. **预览不连接设备**：typed 协议在预览/编辑时只构建绑定，不启动协议 runtime
   的网络连接；raw 的预览路径使用预览专用链路。
6. **保存通过事件回流**：编辑器只写文件并发保存事件，`App` 按 `DocumentKind`
   和路径决定如何重载、更新运行态。不要从编辑器直接改运行时全局状态。
7. **Protocol Editor 的撤销是整份文档快照**：raw、typed、连接、类型切换、插件
   设置和 Host Profile 共用同一个撤销栈。
8. **线程边界要守住**：ImGui/编辑器只在 UI 线程；ChannelHub 的数据发布/订阅
   接口是跨线程的；Driver、流、视频各自在自己的线程或任务里运行。

## 按角色阅读

- **第一次看代码**：01 → 02 → 04 → 05。
- **改通信/协议**：02 → 03 → 04，再看 08 的回归清单。
- **加节点/改逻辑**：01 → 04 → 05。
- **写插件**：06，先读 `plugins/sdk/rui_plugin.h` 与源码里的
  `Robot-UI/src/plugin/plugin_api.h`。
- **改 UI/交互**：05 → 08。

## 工程速查

| 项 | 值 |
|---|---|
| 平台 | Windows x86_64 |
| 语言 | C++20 |
| 图形 | Walnut / ImGui / Vulkan |
| 解决方案 | `Robot-UI.slnx`（premake 生成） |
| 默认 Debug 产物 | `bin/Debug-windows-x86_64/Robot-UI/Robot-UI.exe` |
| 插件产物 | 各插件目录下的 `*.ruiplug`（DLL 形式，host 加载） |
| 示例工程 | `asset/file/Beyond`、`asset/file/C2` |
