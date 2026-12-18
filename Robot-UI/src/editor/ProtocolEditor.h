#pragma once
// ==========================================================================
// ProtocolEditor.h — 字段级协议编辑器
// --------------------------------------------------------------------------
// 一帧 = 一段有序字段行；表格里直接拖动/改类型/插入/删除，偏移实时重算。
// 片段插入：选片段 → 勾字段 → 指定 {i} 范围 → 插入。
// ==========================================================================
#include "..\model\Protocol.h"
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include "FilePanel.h"
#include "..\core\DocumentSession.h"
#include <yaml-cpp/yaml.h>
class PluginManager;
class ProtocolEditorPanel : public IFilePanel
{
public:
    void Open(const std::string& path);
    void Draw(bool* pOpen);
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }
    ~ProtocolEditorPanel() override { UnsubscribeLive(); filepanel::Forget(this); filepanel::CancelAutoSaveFor(this); }
    bool       IsOpen() const { return m_Open; }
    void       Focus() { m_Open = true; m_Focus.Request(); }
    const std::string& Path() const { return m_Path; }
    bool CanUndo() const;
    bool CanRedo() const;
    void Undo();
    void Redo();
    void       SetOpen(bool open) { m_Open = open; }
    void       SetShowYaml(bool v) { m_ShowYaml = v; }
    // ---- IFilePanel ----
    bool        SaveNow() override;
    bool        IsDirty() const override { return m_Session.Dirty(); }
    std::string PanelPath() const override { return m_Path; }
    void        Close() override { UnsubscribeLive(); filepanel::Forget(this); m_Open = false; }
    void        SaveAs() override;
    const std::string& Status() const { return m_Status.text; }
private:
    void DrawCommConfig(bool showConnection = true, bool showFrameSettings = true);
    void DrawTable();
    void DrawFrameFormat(const proto::Frame& frame);
    void DrawLiveFrame(const proto::Frame& frame);
    void SubscribeLive(const proto::Frame& frame);
    void SubscribeTypedLive();
    void DrawTypedLiveFrame();
    void UnsubscribeLive();
    void DrawInsertPopup();
    void DrawPluginDocument();
    void DrawHostProfile();
    void DrawTypedFrameSettingsBody();
    void DrawDictionaryBrowser();
    void DrawProtocolTypeCombo();
    void LoadLinkConfigFromDoc();
    void PersistLinkConfigToDoc();
    void LoadProfileForProtocol();
    void RequestTypeChange(const std::string& type) { m_PendingType = type; }
    void ApplyPendingType();
    std::string SerializeCurrent() const;
    void PushUndo();
    void UpdateUndoHistory();
    void CommitUndoSnapshot(const std::string& state);
    void RestoreHistoryState(const std::string& state);
    // 文本框编辑：获得焦点时记快照，失焦提交时压栈
    void TrackEditBegin();
    void TrackEditEnd();
    void MoveRow(int delta);
    void DeleteRow(int index);
    void InsertEmptyRow(int at);
private:
    proto::Model m_Model;
    PluginManager* m_PluginMgr = nullptr;
    std::string m_ProtocolType = "raw";
    bool        m_PluginMode = false;
    YAML::Node  m_TypeDoc;
    hostprofile::Profile m_Profile;
    std::string m_DictSearch;
    int  m_FixedEditIndex = -1;
    std::string m_FixedEditText;
    bool m_OpenFixedEditor = false;
    uint64_t    m_TypeRevision = 0;
    std::string m_PendingType;
    std::string  m_Path;
    filepanel::Status m_Status;
    bool m_Open = false;
    int  m_DockFrames = 0;
    bool m_ShowYaml = false;
    std::string m_SubscribedFrame;
    std::vector<int> m_LiveTokens;
    std::map<std::string, double> m_LiveValues;
    std::map<std::string, std::string> m_LiveTextValues;
    std::vector<uint8_t> m_LiveFrameBytes;
    std::string m_LiveState;
    bool m_LiveHostProfile = false;
    filepanel::FocusState m_Focus;
    DocumentSession m_Session;
    int  m_FrameIndex = 0;
    int  m_Selected = -1;
    int  m_RenameIndex = -1;     // 帧列表里正在改名的帧（-1 = 无）
    // 撤销点：m_UndoSeen 是上一次提交到历史的完整文档文本。
    // UI 每个改动由帧末差异检测自动生成快照命令，覆盖 raw / typed / 插件设置。
    std::string m_UndoSeen;
    unsigned int m_UndoActiveId = 0;
    int  m_InsertAt = -1;          // 空行插入位置（-1 = 末尾）
    // 片段插入
    bool  m_ShowInsert = false;
    bool  m_SnippetParsed = false;
    std::string          m_SnippetText;
    std::string          m_SnippetErr;
    std::vector<proto::FieldRow> m_SnippetRows;
    std::vector<char>            m_SnippetPicked;
    int   m_IdxFrom = 0;
    int   m_IdxTo = 0;
};
