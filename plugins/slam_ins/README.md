# SLAM 惯导（slam_ins）

SLAM 插件的第一个功能：**惯导数据可视化，字段由用户映射**（界面参考 Foxglove Studio / PlotJuggler）。

## 界面

三栏布局：

- **左栏 可用字段**：仿数据流监视的层级目录树，`Protocol → 协议 → 帧 → 字段`、
  `Logic → 分组 → 字段` 逐级折叠并记忆展开状态；顶部搜索框匹配通道 id/帧名，
  有搜索词时自动展开命中的分支；节点三态按钮按组预览订阅，显示 `已订阅/总数`；
  `Protocol`/`Logic` 过滤与「全部订阅」保留；字段支持**拖拽**到中栏，也支持
  右键「绑定到…」；鼠标悬停显示字段完整路径；界面颜色使用主程序共享的
  `sdk/rui_ui.h` 语义色，随主程序 / UI 主题变化；
- **中栏 字段映射**：按 时间 / 姿态 / 位置 / 速度 / 角速度 分组，每行显示
  参数位、已绑定字段、当前值、速率 Hz、`x` 解绑；绑定时把左栏字段拖入该行；
  顶部按钮：自动匹配 INS 字段 / 全部解绑 / 保存 / 读取；
- **右栏 可视化**：人工地平仪（横滚+俯仰）、数值面板（姿态/位置/速度/角速度/|q|/时间戳）、
  姿态/位置/速度/角速度 2×2 曲线、XY 轨迹。

## 数据来源

- `catalog_subscribe` 获取全部通道，协议字段 id 含 `/protocol/`，逻辑变量含 `/graph/`；
- 只有**绑定的参数位**才 `channel_subscribe`（50 ms），未绑定字段不产生数据流；
- 参数位（14 个）：`timestamp, qw, qx, qy, qz, x, y, z, vx, vy, vz, wx, wy, wz`。

## 自动匹配

按 `.../protocol/.../INS/<字段>` 匹配（例如 `ROV/protocol/ROV/INS/qw`）。
帧名不是 `INS` 时手动拖拽/右键绑定即可。

## 映射保存

缓存写在插件所在目录的 `data\slam_ins_map.txt`（`<插件目录>\data\`）。
每次绑定/解绑/自动匹配都会自动写入；窗口打开时自动读取；`保存` 按钮也会再写一次。
格式为每行 `参数位=通道id`。

## 权限

```c
RUI_PLUGIN_CHANNELS_SYMBOL("read:*")
```

## 构建

```bash
vendor\bin\premake\Windows\premake5.exe --file=plugins\premake5.lua vs2026
msbuild plugins\slam_ins\slam_ins.vcxproj /p:Configuration=Debug /p:Platform=x64
```

产物：`plugins/slam_ins/Debug/slam_ins.ruiplug`（宿主加载时该文件被占用，
升级插件需先关闭 Robot-UI 再编译）。

