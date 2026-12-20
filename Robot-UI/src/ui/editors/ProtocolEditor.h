// ============================================================================
// File   : Robot-UI/src/ui/editors/ProtocolEditor.h
// Module : UI / Editors
// Brief  : 声明支持原始帧与插件协议的 ProtocolEditorPanel 编辑器类
// Details:
//   - 声明文档生命周期、撤销重做、实时帧订阅及各视图绘制私有方法
//   - 持有 proto::Model、hostprofile::Profile 与 PluginManager 协作指针
//   - 管理实时订阅令牌 m_LiveTokens、字节缓存及片段插入临时状态
// ============================================================================
#pragma once

#include "model/ProtocolModel.h"
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include "document/EditorRegistry.h"
#include "document/DocumentSession.h"
#include <yaml-cpp/yaml.h>
class PluginManager;

// ----------------------------------------------------------------------------
// 协议编辑器面板类声明
// ----------------------------------------------------------------------------
// 协议文件编辑器面板，支持原始帧表、插件协议视图、实时监视与撤销重做
class ProtocolEditorPanel : public FileEditorBase
{
public:
    // 打开指定路径的协议文件并初始化模型、会话与协议类型配置
    void Open(const std::string& path);
    // 绘制协议编辑器界面并处理剪贴板、自动保存与外部文件同步
    void Draw(bool* pOpen) override;
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }
    // 析构时退订全部实时通道监听，防止回调访问已销毁的实例
    ~ProtocolEditorPanel() override { UnsubscribeLive(); }
    const std::string& ProtocolType() const { return m_ProtocolType; }
    bool CanUndo() const override;
    bool CanRedo() const override;
    void Undo() override;
    void Redo() override;
    bool        SaveNow() override;
    void        Close() override { UnsubscribeLive(); FileEditorBase::Close(); }
    void        SaveAs() override;
    const std::string& Status() const { return m_Status.text; }
private:

    // ----------------------------------------------------------------------------
    // 界面绘制与实时订阅辅助方法
    // ----------------------------------------------------------------------------
    void DrawCommConfig(bool showConnection = true, bool showFrameSettings = true);
    void DrawTable();
    void DrawLiveFrame(const proto::Frame& frame);
    // 向 ChannelHub 注册当前原始协议帧字段及链路状态的实时监听
    void SubscribeLive(const proto::Frame& frame);
    // 按 Host Profile 配置订阅插件类型化协议的读写实时通道
    void SubscribeTypedLive();
    void DrawTypedLiveFrame();
    // 注销全部实时监听令牌并清空已缓存的实时数值与帧字节
    void UnsubscribeLive();
    void DrawInsertPopup();
    // 绘制插件协议模式下的文档视图、宿主配置、字典与实时面板
    void DrawPluginDocument();
    void DrawHostProfile();
    void DrawTypedFrameSettingsBody();
    void DrawDictionaryBrowser();
    void DrawProtocolTypeCombo();
    void LoadLinkConfigFromDoc();
    void PersistLinkConfigToDoc();
    void LoadProfileForProtocol();
    void RequestTypeChange(const std::string& type) { m_PendingType = type; }
    // 在帧绘制安全点应用挂起的协议类型切换，避免界面绘制中途状态突变
    void ApplyPendingType();
    // 按当前协议模式将内存模型或类型文档序列化为 YAML 字符串
    std::string SerializeCurrent() const;

    // ----------------------------------------------------------------------------
    // 撤销重做与行编辑辅助方法
    // ----------------------------------------------------------------------------
    void PushUndo();
    void UpdateUndoHistory();
    // 将序列化状态快照压入撤销栈并更新当前撤销基线
    void CommitUndoSnapshot(const std::string& state);
    void RestoreHistoryState(const std::string& state);
    void TrackEditEnd();
    void DeleteRow(int index);
    void InsertEmptyRow(int at);
private:

    // ----------------------------------------------------------------------------
    // 核心模型与插件类型状态
    // ----------------------------------------------------------------------------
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

    // ----------------------------------------------------------------------------
    // 实时数据订阅与缓存状态
    // ----------------------------------------------------------------------------
    std::string m_SubscribedFrame;
    std::vector<int> m_LiveTokens;
    std::map<std::string, double> m_LiveValues;
    std::map<std::string, std::string> m_LiveTextValues;
    std::vector<uint8_t> m_LiveFrameBytes;
    std::string m_LiveState;
    bool m_LiveHostProfile = false;

    // ----------------------------------------------------------------------------
    // 表格选择、撤销栈与片段插入状态
    // ----------------------------------------------------------------------------
    int  m_FrameIndex = 0;
    int  m_Selected = -1;
    int  m_RenameIndex = -1;
    std::string m_UndoSeen;
    unsigned int m_UndoActiveId = 0;
    int  m_InsertAt = -1;
    bool  m_ShowInsert = false;
    bool  m_SnippetParsed = false;
    std::string          m_SnippetText;
    std::string          m_SnippetErr;
    std::vector<proto::FieldRow> m_SnippetRows;
    std::vector<char>            m_SnippetPicked;
    int   m_IdxFrom = 0;
    int   m_IdxTo = 0;
};
