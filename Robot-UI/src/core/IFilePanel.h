#pragma once
// ==========================================================================
// IFilePanel.h — 所有"文件面板"的保存契约
// --------------------------------------------------------------------------
// 只放接口，不含任何设施。面板的公共设施见 PanelSupport.h。
// ==========================================================================
#include <string>

class IFilePanel
{
public:
    virtual ~IFilePanel() = default;
    virtual bool        SaveNow() = 0;     // 立即写盘；成功返回 true
    virtual bool        IsDirty() const = 0;
    virtual bool        IsOpen() const = 0;
    virtual void        Focus() = 0;
    virtual void        Draw(bool* pOpen) = 0;
    virtual void        SetOpen(bool open) = 0;
    virtual void        SetShowYaml(bool v) = 0;
    virtual std::string PanelPath() const = 0;
    // 编辑操作：三个面板行为一致（Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y / Ctrl+W 统一由 App 分发）
    virtual void Undo() = 0;
    virtual void Redo() = 0;
    virtual bool CanUndo() const = 0;
    virtual bool CanRedo() const = 0;
    virtual void Close() = 0;
    virtual void SaveAs() = 0;   // 另存为（面板级）
};
