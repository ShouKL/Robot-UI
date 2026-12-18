# 侧边栏图标

现在默认使用 **VS Code Codicons 的 SVG 路径**（内嵌在 `Robot-UI/src/Icons.cpp`），
任意 DPI 清晰，不需要图片文件。

如果想换成自己的图片，把 PNG 放这里即可——程序会自动优先用图片。

| 文件名 | 用途 | 建议 |
|---|---|---|
| `explorer.png` | 资源管理器 | 48×48 或 64×64，透明背景 |
| `extensions.png` | 扩展 | 同上 |
| `robot_status.png` | Robot Status | 同上 |

要求：

- 格式：PNG，带 alpha
- 内容：白色/浅灰单色线条图标（暗色主题下才看得清）
- 命名必须完全一致（小写）

## 当前内嵌的图标

| 位置 | Codicon | 来源 |
|---|---|---|
| 资源管理器 | `files.svg` | vscode-codicons |
| 扩展 | `extensions.svg` | vscode-codicons |
| Robot Status | `robot.svg` | vscode-codicons |

图标来自 [microsoft/vscode-codicons](https://github.com/microsoft/vscode-codicons)，
许可 **CC BY 4.0**；路径数据保留在 `Robot-UI/src/Icons.cpp` 中，已标注来源。

## 想换别的图标

1. 从 [codicons 图标目录](https://github.com/microsoft/vscode-codicons/tree/main/src/icons) 挑一个
2. 打开对应 `.svg`，复制 `<path d="...">` 的内容
3. 贴到 `Icons.cpp` 里替换对应字符串（注意 `viewBox`：16 或 24）

渲染器支持 `M L H V C S Q T Z`（含相对命令），不支持 `A` 圆弧——选了带圆弧的图标会画不全。
