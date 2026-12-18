# UI Theme

原生插件（`.ruiplug`）。界面风格的主权在插件：启用时接管整个 ImGui 样式，停用后宿主退回自己的默认风格。

## 面板

![主题面板](../../docs/images/ui-theme-panel.png)

两栏布局：

| 区域 | 内容 |
| --- | --- |
| 左栏 | 搜索框、分类标签（全部 / 原版 / 开源 / 特殊）、主题列表（竖排色条 + 名称 + 分类说明） |
| 右栏 | 当前主题标题与四个代表色、**外观 / 字体 / 间距 / 形状** 四组参数 |
| 底栏 | 应用 / 保存 / 重置 + 状态提示 |

## 参数

| 分组 | 参数 | 作用 |
| --- | --- | --- |
| 外观 | 反色 | 低饱和色做明度反转（暗色一键变亮） |
| 外观 | 透明度 | 0.3–1.0，只作用于 `w < 1` 的半透明色（沿用原实现语义） |
| 字体 | 字族 | 枚举系统字体（`%WINDIR%\Fonts` + 用户字体目录），选中即换字体 |
| 字体 | 字号 | 12–30 px，重建字体图集 |
| 字体 | 缩放补偿 | 0.70–1.60×，写 `io.FontGlobalScale`，微调整体大小 |
| 间距 | 控件间距 | `ItemSpacing`，2–20 px |
| 间距 | 输入内边距 | `FramePadding`，2–16 px |
| 间距 | 窗口内边距 | `WindowPadding`，2–24 px |
| 形状 | 圆角 | `Window/Child/Popup/Tab/Scrollbar` 圆角，0–16 px |
| 形状 | 覆盖主题 | 关掉后沿用主题自带的几何参数 |

修改任一滑块立即生效（`ApplyCurrent()`）；点「保存」写入 `data/theme.yaml`。

### 换字体是怎么实现的

换字族要重建 ImGui 字体图集并重新上传 Vulkan 纹理，这段必须由宿主做，因此 ABI v4 增加了一个入口：

```c
int (*font_reload)(const char* path, float pixels);   // 插件调用，返回 0 表示已排队
```

宿主侧流程（`Walnut/.../ApplicationGUI.cpp`，在每帧开始前执行，不打断绘制）：

```
Clear 字体表
 ├─ 有 path：加载该字体（拉丁）
 │    └─ 合并系统中文字体（MergeMode + ChineseFull），保证中文不显示成 ?
 └─ 无 path：恢复启动时的 Roboto + 系统中文字体
Build 图集
DestroyDeviceObjects → CreateDeviceObjects   （先重建采样器/管线，再上传纹理）
CreateFontsTexture + 提交 + DestroyFontUploadObjects
```

![换字体后（Consolas + 合并中文）](../../docs/images/ui-theme-font.png)

## 24 套主题

**原版（逐字移植自旧 `imgui_style.cpp`）**：Walnut Default、Cinder、Adobe Spectrum、Enemy Mouse、Led Synthmaster、Dougblinks、Classic、Dark、Light

**开源配色**：Dracula、Nord、One Dark Pro、Tokyo Night、Catppuccin、Gruvbox、Everforest、Ayu Dark、Material Ocean、Monokai、Solarized Dark、Solarized Light

**特殊效果**：Glass（半透明 + 描边 + 大圆角）、Cyberpunk（霓虹紫 + 品红）、High Contrast（纯黑 + 荧光绿）

## 风格主权与回退

```
插件启用 ──► 插件 ApplyCurrent() 接管 ImGui::GetStyle()
插件停用 ──► PluginManager 通知宿主 ──► ApplyDefaultStyle()（Walnut Hazel）
```

- 宿主只剩 `Robot-UI/src/DefaultStyle.cpp`（36 行）这一份默认风格
- 插件注册 0.25s 巡检 tick：检测到样式被外部改动就重新套用当前主题
- `PluginManager::SetPluginsChangedCallback` 在扫描/启用/停用后触发回退

## 数据位置

```
plugins/ui_theme/data/theme.yaml
```

```yaml
theme: dracula
invert: 0
alpha: 1.000
scale: 1.000
spacing: 8.0
frame_pad: 8.0
win_pad: 10.0
rounding: 6.0
override_geom: 1
```

## 目录（自包含）

```
plugins/ui_theme/
├─ ui_theme.cpp
├─ Plugin.lua
├─ README.md
├─ vendor/imgui-style/          字体 / 图标头 / Spectrum 配色（原 vendor 资源移入）
├─ data/theme.yaml
└─ {Debug,Release}/ui_theme.ruiplug
```

## 构建

```powershell
vendor\bin\premake\premake5.exe --file=plugins\premake5.lua vs2026
msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Release /p:Platform=x64
```
