// ============================================================================
// File   : Robot-UI/src/document/EditDraftBase.h
// Module : Document / Editing
// Brief  : 定义可编辑草稿状态基类 EditDraftBase
// Details:
//   - 维护保护成员 m_IsEditing 并通过 IsEditing 查询编辑态
//   - 提供虚函数 BeginEdit、ApplyEdit 与 CancelEdit 切换编辑状态
// ============================================================================
#pragma once

// 编辑器草稿状态基类，维护编辑会话的启停与提交状态标记
class EditDraftBase {
public:
    virtual ~EditDraftBase() = default;
    bool IsEditing() const { return m_IsEditing; }
    virtual void BeginEdit() { m_IsEditing = true; }
    virtual void ApplyEdit() { m_IsEditing = false; }
    virtual void CancelEdit() { m_IsEditing = false; }
protected:
    bool m_IsEditing = false;
};
