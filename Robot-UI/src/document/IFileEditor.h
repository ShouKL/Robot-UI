// ============================================================================
// File   : Robot-UI/src/document/IFileEditor.h
// Module : Document / Interface
// Brief  : 声明文档编辑器面板抽象接口 IFilePanel
// Details:
//   - 规范面板展示与生命周期：Draw、IsOpen、SetOpen、Close
//   - 定义保存与路径接口：SaveNow、SaveAs、IsDirty、PanelPath
//   - 声明撤销重做与窗口控制：Undo、Redo、Focus、RequestDock
// ============================================================================
#pragma once

#include <string>

// ----------------------------------------------------------------------------
// 文档面板抽象接口
// ----------------------------------------------------------------------------
// 定义文件编辑面板的生命周期、绘制、保存、另存为与撤销重做契约
class IFilePanel
{
public:
    virtual ~IFilePanel() = default;
    virtual bool        SaveNow() = 0;
    virtual bool        IsDirty() const = 0;
    virtual bool        IsOpen() const = 0;
    virtual void        Focus() = 0;
    virtual void        RequestDock() {}
    virtual void        Draw(bool* pOpen) = 0;
    virtual void        SetOpen(bool open) = 0;
    virtual void        SetShowYaml(bool v) = 0;
    virtual std::string PanelPath() const = 0;
    virtual void Undo() = 0;
    virtual void Redo() = 0;
    virtual bool CanUndo() const = 0;
    virtual bool CanRedo() const = 0;
    virtual void Close() = 0;
    virtual void SaveAs() = 0;
};
