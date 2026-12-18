# Thrust Curve Editor

原生插件（`.ruiplug`）。在图上直接编辑 **Thrust (norm.) → PWM** 曲线，插件自己拥有并保存数据。

曲线数据不跟随工作区，固定存放在：

```
<插件目录>/data/thrust_curve.yaml
```

例如 `bin/Debug-windows-x86_64/plugins/data/thrust_curve.yaml`。

---

## 操作

| 操作 | 结果 |
| --- | --- |
| 双击空白 | 在光标处加点，并弹出 `( thrust , pwm )` 输入框 |
| 双击点 | 编辑该点坐标 |
| Tab（输入框内） | 跳到第二个输入框 |
| Enter（输入框内） | 应用数值 |
| Esc | 放弃本次输入，数据不变 |
| 拖动点 | 移动（松手后立即重算拟合线） |
| 方向键 | 微调选中点：←→ 0.01，↑↓ 1.0；按住 Shift 步长 ×10 |
| 右键点 / Delete | 删除 |
| 单击空白 | 取消选择 |
| 双击 min / max / def 手柄 | 输入数值 |
| 拖动 min / max / def 手柄 | 直接改值 |
| **Enter**（图上） | **拟合并保存** —— 拖动、删除、微调的改动统一在此提交 |
| Ctrl+Z | 撤销（最多 64 步） |
| 滚轮 | 以光标为中心缩放 |
| 空白拖动 / 中键拖动 | 平移 |

保存状态显示在图的左下角：有未提交改动时提示 `unsaved changes — press Enter to fit & save`，保存后显示 `saved N points`。

---

## 曲线模型

```
pwm_max ──────────────────────────●  (pt_end, pwm_max)
                                ╱
                          ╱────╯
                    ● (pt_mid, pp_mid)
pp_ini ─────●
            ┊   ← 死区（x = 0 处的垂直跳变）
np_ini ●────┊
            ╲
      ● (nt_mid, np_mid)
        ╲────╮
pwm_min ──────●  (nt_end, pwm_min)
```

- **一个死区**：`np_ini < default_pwm < pp_ini`，正反两侧的启动阈值**独立**，不假设对称。
- **正负半轴各两段折线**：每侧 3 个节点（端点、拐点、零点）。
- **端点锁在限值上**：左端 `(nt_end, pwm_min)`，右端 `(pt_end, pwm_max)`；`nt_end` / `pt_end` 由拟合决定（即与上下限的交点），不是数据点的 x 极值。
- **单调不减**：`pwm_min ≤ np_mid ≤ np_ini < pp_ini ≤ pp_mid ≤ pwm_max`。
- **节点顺序**：`nt_end < nt_mid < 0 < pt_mid < pt_end`。

### 拟合方法

每侧 3 个参数，其中 1 个有闭式解：

- 固定端点 `end` 与拐点 `mid` 时，拐点 PWM `val` 是最小二乘解析解
  `val = Σ dᵢ(yᵢ − cᵢ) / Σ dᵢ²`；
- `mid`、`end` 以及死区边界各自用**黄金分割一维搜索**；
- `val` 结果按 `[min(edge, ini), max(edge, ini)]` 钳制，保证单调；
- 端点外推距离限制在数据跨度的 1/4 内，避免外推失控。

比固定步长网格搜索精度高一个量级，且参数连续——拖动单点时曲线平滑跟随，不会跳变。

---

## 数据格式

```yaml
pwm_min: 0.000
pwm_max: 1000.000
default_pwm: 500.000
nt_end: -0.607911
nt_mid: -0.259105
pt_mid: 0.170921
pt_end: 0.595725
np_ini: 490.000000
np_mid: 478.383377
pp_ini: 510.000000
pp_mid: 780.070862
raw_points:
  - [-0.607911, 304.134]
  - [-0.520000, 120.000]
```

前四项是显示/限值参数，中间八项是拟合结果（每次 Enter 重算），`raw_points` 是采样点。

---

## 构建

插件有独立工作区，**不参与主程序构建**。工程定义就放在本目录（`Plugin.lua`），
生成的 `thrust_curve_editor.vcxproj` 也在这里：

```powershell
# 生成插件解决方案（首次或改动 Plugin.lua 后）
vendor\bin\premake\premake5.exe --file=plugins\premake5.lua vs2026

# 只构建插件
msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Debug  /p:Platform=x64
msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Release /p:Platform=x64
```

- 产物：`bin/<cfg>-windows-x86_64/plugins/thrust_curve_editor.ruiplug`
- 中间文件：`bin-int/<cfg>-windows-x86_64/thrust_curve_editor/`
- 共享依赖（`rui-imgui-plugin` / `rui-implot-plugin`）在 `plugins/deps/`，由本工程链接自动构建

主程序构建（`msbuild Robot-UI.slnx`）不会编译任何插件。

依赖静态库 `rui-imgui-plugin` 和 `rui-implot-plugin`（由同一工程引用），
与宿主共享 ImGui / ImPlot 上下文（`RuiHostApi::implot_context`）。

Debug 与 Release 的 `.ruiplug` **不能混用**（各自链接不同 CRT 的 imgui/implot），两个配置都要单独构建。
