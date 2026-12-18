#pragma once
// ==========================================================================
// RbtEditor.h — .rbt 工作区文件的编辑器
// --------------------------------------------------------------------------
// 只编辑 .rbt 本身（图 / 协议 / 输入 / 图传 / 名称），不改被引用的文件内容。
// 结构：
//   project:
//     name / format: 5 / logic / video / protocols[] / inputs[] / streams[]
// ==========================================================================
#include "FilePanel.h"
#include "..\core\DocumentSession.h"
#include <string>
#include <vector>

class RbtEditorPanel : public IFilePanel
{
public:
    void Open(const std::string& path);
    ~RbtEditorPanel() override { filepanel::CancelAutoSaveFor(this); }
    void Draw(bool* pOpen);
    bool IsOpen() const { return m_Open; }
    void SetOpen(bool open) { m_Open = open; }
    void Focus() { m_Open = true; m_Focus.Request(); }
    const std::string& Path() const { return m_Path; }

    // ---- IFilePanel ----
    bool        SaveNow() override;
    bool        IsDirty() const override { return m_Session.Dirty(); }
    std::string PanelPath() const override { return m_Path; }
    void        Undo() override;
    void        Redo() override;
    bool        CanUndo() const override { return m_Session.CanUndoHistory(); }
    bool        CanRedo() const override { return m_Session.CanRedoHistory(); }
    void        Close() override { filepanel::CancelAutoSaveFor(this); m_Open = false; }
    void        SetShowYaml(bool) override {}
    void        SaveAs() override;

private:
    bool Load();
    bool Deserialize(const std::string& text);
    std::string Serialize() const;
    void Touch();                       // 标记脏 + 压撤销快照
    // 目录里某种后缀的文件列表（用于"添加"下拉）
    std::vector<std::string> Candidates(const char* ext) const;
    void DrawList(const char* label, std::vector<std::string>& list, const char* ext);

    std::string m_Path;
    std::string m_Dir;
    bool        m_Open = false;
    filepanel::FocusState m_Focus;
    DocumentSession m_Session;

    std::string m_Name;
    std::string m_Graph;
    std::string m_Video;                    // .video（可选）
    std::vector<std::string> m_Protocols;
    std::vector<std::string> m_Inputs;
    std::vector<std::string> m_Streams;
    std::vector<std::string>* m_SelectedList = nullptr;
    std::string m_SelectedRef;
    std::string m_Committed;
    filepanel::Status        m_Status;
    bool                     m_ShowYaml = false;
};
