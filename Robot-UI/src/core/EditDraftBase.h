#pragma once
// ==========================================================================
// EditDraftBase.h — 编辑草稿基类（快照式编辑）
// --------------------------------------------------------------------------
// 打开面板时 BeginEdit()，确定时 ApplyEdit()，取消时 CancelEdit()。
// 早期用于"整份配置快照"式编辑；新代码更推荐 DocumentSession 的
// 命令式撤销（见 editor/DocumentSession.h），本类仍被旧配置面板复用。
// ==========================================================================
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
