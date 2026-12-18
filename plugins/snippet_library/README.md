# Snippet Library（片段库）

协议编辑器的辅助插件。**核心不依赖它**：没有这个插件时，协议编辑器里可以直接
粘贴 YAML 片段，功能一致，只是没有库管理。

## 它做什么

管理 `plugins/snippet_library/data/snippets/*.yaml`：

| 操作 | 说明 |
|---|---|
| 新建 | 生成 `snippetN.yaml` 骨架 |
| 编辑 | 文本框里改 YAML |
| 保存 | 写回文件 |
| 导出 | 单个片段复制到 `data/export/` |
| 导出全部 | 打包成 `data/export/pack.rmod` |
| 导入 | 扫描 `data/import/`，支持 `.rmod` / `.yaml` |
| 删除 | 删掉当前片段 |

它**不解析**片段，也不做插入——解析和插入由核心的协议编辑器完成。

## .rmod 包格式

纯文本，无压缩，方便 diff 与手工编辑：

```
rmod 1
name RobotUI-Snippets
snippet motor.yaml
- { name: "motors[{i}].id",       type: u8 }
- { name: "motors[{i}].throttle", type: f32, range: [-1, 1] }
snippet servo.yaml
- { name: "servo[0].angle", type: f32, range: [0, 180], unit: deg }
```

- 首行 `rmod <版本>`
- `snippet <文件名>` 开始一段，后面到下一个 `snippet` 或文件尾都是内容
- 导入时按段拆成独立文件

分享给别人：把 `pack.rmod` 发过去，对方放进 `data/import/` 点「导入」即可。

## 片段格式

一行一个字段，支持 `{i}` 占位符：

```yaml
- { name: "motors[{i}].id",       type: u8 }
- { name: "motors[{i}].throttle", type: f32, range: [-1, 1] }
- { name: "motors[{i}].pwm_min",  type: u16, unit: us, const: 2600 }
- { name: "motors[{i}].pwm_max",  type: u16, unit: us, const: 3400 }
```

也接受 `{ fields: [...] }` 包一层。

## 在协议编辑器里使用

协议（字段级）面板 →「插入片段」：

1. 「刷新片段库」扫描目录，下拉选一个片段
2. 点「解析」列出字段
3. 勾选要插入哪些字段（可以只插一部分）
4. 填 `{i}` 起止（例如 1..5 一次插 5 台）
5. 点「插入」

插入后就是普通字段行，各自可排序、删除、改类型，和片段再无关联。

## 没有插件时

协议编辑器的「插入片段」弹窗里直接粘贴 YAML 文本，同样能解析、勾选、插入。

## 数据位置

```
plugins/snippet_library/
  data/
    snippets/     片段源文件（可手动放进来的）
    export/       「导出」的输出目录
```

`data_dir` 由宿主按插件名分配（`plugins/snippet_library/data`），与其它插件隔离。

## 构建

```powershell
vendor\bin\premake\premake5.exe --file=plugins\premake5.lua vs2026
msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Debug /p:Platform=x64
```

产物：`plugins/snippet_library/Debug/snippet_library.ruiplug`
