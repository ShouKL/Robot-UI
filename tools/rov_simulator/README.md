# rov_simulator — 独立 ROV MuJoCo 仿真器

不是插件，也不依赖宿主 ABI。双击 exe 打开 **Robot-UI 风格的固定侧栏 + 可停靠工作区**：
自绘标题栏、左侧 56px 活动栏 + Settings 侧栏，右侧 `Viewport / Log` 可拖动、拆分、叠成 Tab。
连接状态 / TX RX / FPS / Depth 放在左侧栏，配色和间距沿用 Robot-UI 的 Hazel 主题。

协议帧**硬编码在代码里**，不再读 `.protocol`；通过 UDP/TCP 和 Robot-UI 的普通链路收发。

```
双击 rov_simulator.exe
   └─ Robot-UI 风格工作区（Windows 子系统，无控制台窗口）
        ├─ 标题栏    ROV Simulator 居中 + 图标 + 窗口按钮
        ├─ rail      仅 Settings 齿轮
        ├─ Settings  状态 / 固定模型 / 硬编码协议 / 传输 / 频率 / Pause·Reset
        ├─ Viewport  MuJoCo 3D（mjr 离屏缓冲 + 读回纹理，可停靠、有天空/阴影）
        └─ Log       运行日志（可停靠底部）
Robot-UI（普通链路） ── UDP/TCP ──► rov_simulator.exe
```

## 构建

```powershell
# 仓库根目录
vendor\bin\premake\premake5.exe vs2026
msbuild tools\rov_simulator\rov_simulator.vcxproj /p:Configuration=Debug /p:Platform=x64
```

仿真器使用工具目录里自带的 **MuJoCo 4.1.0**：

```
vendor/mujoco-4.1.0-windows-x86_64/
  include/  lib/  bin/mujoco.dll
```

`mujoco.dll` 会和 exe 一起放在 `tools\rov_simulator\bin\<cfg>\`，
不进入主程序的 `bin/`。exe 已嵌入 `rov_simulator.ico`，任务栏/标题栏显示 ROV 图标。
图标主体来自 Material Design Icons 的 `submarine`（Apache-2.0），重新着色并加了深色底。

`scene.xml` 已按 4.1 调整：缩小 offscreen 尺寸、加 headlight、haze、阴影尺寸，
并预置 Filament 的 `clear_color` / 回退光强；经典 `mjr` 会忽略 `custom` 部分。

3D 视口用 mjr 自己的 `mjFB_OFFSCREEN` 渲染，再读回成 ImGui 纹理。
这样 shadow pass 不会把 framebuffer 切回默认窗口，**天空盒和阴影都能保留**；
代价是每帧一次 CPU 读回，视口分辨率受模型 `visual/global` 的 offwidth/offheight 限制。

## 运行

直接双击：

```
tools\rov_simulator\bin\Debug-windows-x86_64\rov_simulator.exe
```

工作区里：

1. 打开即自动运行，没有 `Start/Stop`；
2. 机器人模型固定为 `asset/Robot/scene.xml`，界面只显示路径；
3. 协议帧硬编码，界面显示 `TX Motion 33B / RX Sensor 14B`；
4. 改传输/端口/频率后按 `Reset`，会重新加载模型并应用当前配置；
5. `Pause` 暂停物理，`File → Save config` 写回 `rov_simulator.yaml`。

窗口使用无边框 + 自绘标题栏：标题图标+文字居中、可拖动，带最小化/最大化/关闭，
四边可缩放；`F11` 或 `Window → Fullscreen` 切换全屏，`Esc` 先退出全屏。
最大化/还原用 Win32 `ShowWindow`，不再依赖 GLFW 对无边框窗口不稳定的 maximize。

开发验证可以指定窗口尺寸并截图：

```powershell
rov_simulator.exe --size 960x640 --screenshot out.ppm
```

`Viewport / Log` 可以拖动、左右/上下拆分、叠成 Tab；Settings 固定在左侧栏，
可通过活动栏的齿轮收起/展开。布局会记录在 `imgui.ini`。

## 硬编码协议帧

不再有 `ROV.protocol` 文件。代码里固定两帧，小端：

```
TX Motion (33 B)
  FA AF | X Y Z RX RY RZ Angle (7 × f32) | xor8 | FB BF

RX Sensor (14 B)
  FA AF | 03 | Depth Temperature (2 × f32) | xor8 | FB BF
```

`crc` 覆盖 payload（header 之后到 crc 之前），`xor8`。

## 视角推流

推的是**当前 Viewport 的自由视角**，不是机器人相机，也不需要切第一视角。
启动后自动监听网段，同时提供 RTSP 和 MJPEG：

```
RTSP    rtsp://<本机IP>:8554/rov       Robot-UI / VLC / GStreamer
RTSP    rtsp://<本机IP>:8554/main.264  兼容宿主现有 Camera.stream 路径
MJPEG   http://<本机IP>:8080/stream.mjpg   VLC / 浏览器
网页    http://<本机IP>:8080/
```

- RTSP 是 H.264（30 FPS，原始 RGB 直接喂 appsrc，不再每帧编码 JPEG），Robot-UI 的 `Camera.stream` 直接填 `rtsp://<本机IP>:8554/rov`，编码选 `h264`
- MJPEG 是同一画面的兜底，端口 `stream_port` 默认 `8080`，RTSP 端口 `rtsp_port` 默认 `8554`
- 有客户端时才编码，不连线不占 CPU；日志会打印实际地址
- 只绑 `0.0.0.0`，首次运行如被 Windows 防火墙拦截，需要允许专用网络（8080 + 8554）
- RTSP 依赖 GStreamer 1.x 运行库（与 Robot-UI 相同），需要 `openh264enc` / `rtph264pay` / `jpegdec` 插件
- Robot-UI 侧把 `Camera.stream` 的 URL 改成 `rtsp://<本机IP>:8554/main.264` 即可，路径和现有工程一致，只需换 IP


无界面（CI/批量）仍然保留：

```powershell
rov_simulator.exe --config rov_simulator.yaml --headless
```

配置文件只保留传输/端口/频率等运行参数；模型和协议不再从配置读取。


## 宿主侧配置

复制一份工程，把 `.protocol` 的 `link` 改成：

```yaml
link:
  transport: udp        # 或 tcp
  host: 127.0.0.1
  remote_port: 2200
  local_port: 0
```

TCP 时本程序 `listen` 2200，宿主作为客户端连入。

**连接不上时先检查三件事：**

1. 宿主 `.protocol` 的 `transport` 必须和界面选的一致（UDP/TCP）；
2. `host` 用 `127.0.0.1`（本机）或运行仿真器这台机器的局域网 IP，不要再用机器人原来的 `192.168.0.233`；
3. `remote_port` 必须等于界面里的 `Listen port`（默认 2200）。

仿真器固定监听 `0.0.0.0:<port>`，本机和局域网都能连；顶部状态栏显示
`WAIT / HOST` 表示是否收到宿主连接。

## 绑定表

`commands`：协议字段 → 模型目标

| `to.kind` | 目标 | MuJoCo |
|---|---|---|
| `body_wrench` | `body` + `component: fx/fy/fz/tx/ty/tz` | `d->xfrc_applied` |
| `actuator` | `actuator` | `d->ctrl` |
| `joint_torque` | `joint` | `d->qfrc_applied` |

`sensors`：模型源 → 协议字段

| `from.kind` | `source` |
|---|---|
| `body` | `position` / `quaternion`（可 `transform: euler_roll/pitch/yaw`）/ `linear_velocity` / `angular_velocity` |
| `joint` | `joint_position` / `joint_velocity` |
| `sensor` | `sensordata`（`component` 选分量） |
| `constant` | `value` |

`scale` / `offset` / `clamp_min` / `clamp_max` / `tau`（一阶低通）均可选。

### 与 `asset/Robot/scene.xml` 的默认映射

模型已随仿真器放在 `tools\rov_simulator\asset\Robot\`，不再使用主程序的 `asset/`。
代码里固定读 `asset/Robot/scene.xml`，界面不提供选择。

资源统一放在 `asset/`：

```
asset/
├── Robot/          模型、网格、贴图等场景资源
└── icons/          exe/窗口图标、Codicon 齿轮、原始 SVG 与许可证说明
```

- `Motion.X/Y/Z` → `robot` 的力（±80 N）
- `Motion.RX/RY/RZ` → `robot` 的力矩（±20 N·m）
- `Motion.Angle` → `zhuaziyou_motor`（夹爪位置）
- `robot` 的 z → `Sensor.Depth`（取负）
- 常数 18 → `Sensor.Temperature`

协议只保留 `Motion` / `Sensor` 两帧，原来的标定帧已删除。
模型没有推进器执行器，所以 6DOF 用基座 wrench、夹爪用 actuator；以后换带 thruster 的 MJCF，
只改绑定表即可。

## 图侧闭环

宿主 Driver 解码 RX 后会写入 `telemetry::Shared()`，键名形如 `ROV.Sensor.Depth`
（`协议名.帧名.字段名`）。在 `.logic` 里放一个 `RX Source` 节点，`key_name` 填
`ROV.Sensor.Depth`，即可把仿真传感器接进图；图输出再经 TX 回到本程序。

已用 `Beyond` 工程的副本验证：`RX Source` → `Motion.RX` → 本程序收到，
`Motion.RX` 与 `Sensor.Depth` 数值一致。

## 传输层（宿主）本次改动

- `model/ProtocolStream.{h,cpp}`：协议侧流式切帧（fixed 字段锚点、跨 read 缓冲、
  坏帧跳 1 字节重同步、UDP 包模式包尾丢弃）。
- `Driver`：收包统一走 `FrameStream`；发包改 `Link::SendAll`（发满）。
- `Transport`：UDP 大包/`WSAEMSGSIZE`；串口常驻 `OVERLAPPED`，取消后等完成再释放。
- `Protocol::Decode`：跳过 0 字节 fixed 字段（`type: bytes` 且无 `raw_data`），
  否则像 `Motion` 这种帧永远解不出来。

验证过的场景：

- UDP：宿主 ↔ 仿真器，`rx Sensor` 连续，`RX Source` 闭环成立。
- TCP：仿真器 `tcp_split: true` 把每帧拆两段发，宿主仍连续解出 `Sensor`。
- 串口：代码已改为常驻 OVERLAPPED，但没有硬件/虚拟串口，未做运行时验证。

## 限制

- 只支持 `scene.xml` / `robot.xml` 里已有的执行器和传感器；模型没有的量不能凭空产生。
- 串口/USB 仿真需要虚拟串口（com0com 等），本程序只做 UDP/TCP。
- `mujoco.dll` 必须和 exe 同目录（构建后自动复制）。


