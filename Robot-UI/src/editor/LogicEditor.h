#pragma once
// ==========================================================================
// LogicEditor.h — 打开 .logic（一张图一个文件；旧名 .graph 仍可读）的旧节点图编辑器
// --------------------------------------------------------------------------
// 不做新画布：把 .logic 读成 project::GraphBundle → 灌进旧 LogicGraph →
// 用现成的 LogicGraphEditor::DrawContent() 绘制（版式/节点/左右栏全部沿用）。
// 左栏 key 来自同目录 <stem>.input，右栏字段来自 <stem>.protocol。
// ==========================================================================
#include "FilePanel.h"
#include "..\core\DocumentSession.h"
#include "..\model\Project.h"
#include "..\graph\LogicGraph.h"
#include "..\graph\NodeCanvasModel.h"
#include "..\core\Shortcut.h"
#include <memory>
#include <string>
class LogicGraphEditor;
class InputMapper;
class LogicEditorPanel : public IFilePanel
{
public:
    LogicEditorPanel();
    ~LogicEditorPanel();
    bool PasteFromClipboard();
    void Open(const std::string& path);
    void Draw(bool* pOpen);
    bool IsOpen() const { return m_Open; }
    // ---- IFilePanel ----
    bool        SaveNow() override;
    bool        IsDirty() const override;
    std::string PanelPath() const override { return m_Path; }
    void        Close() override { m_Open = false; filepanel::Forget(this); }
    void        SaveAs() override;
    void SetOpen(bool v) { m_Open = v; }
    void SetShowYaml(bool v) { m_ShowYaml = v; }
    void SetUiActionCb(std::function<void(int)> cb);
    void Focus() { m_Open = true; m_Focus.Request(); }
    const std::string& Path() const { return m_Path; }
    // 撤销 / 重做（基于图数据的 YAML 快照）
    bool CanUndo() const { return m_Session.CanUndoHistory(); }
    bool CanRedo() const { return m_Session.CanRedoHistory(); }
    void Undo();
    void Redo();
    // 标题栏“模拟运行”用
    void ToggleSimulate();
    bool IsSimulating() const;
    // Preview 走 drive 的 NullTransport：只组帧/编码/统计，不发送
    void SetDrivePreview(bool on);
    // 把当前链路的字段值回填给本窗口的 shim mapper / LogicGraph（左栏 Input Keys 靠它显示）
    void FeedFields(const std::map<std::string, float>& fields);
      // 工作区里的 .input / .rbt 变了：重新读输入定义并重建左栏 Input Keys
      void ReloadInputs();
      // 只刷新这一份输入，保留其他输入和整张图
      void ReloadInput(const std::string& inputName);
private:
    bool Load();
    bool Save();
    void SaveAsync();
    void BuildViews();         // .input / .protocol → LogicGraph 的左右栏视图数据
    std::string InputsStamp() const;
    std::string ProtocolsStamp() const;
    void OnGraphStateRestored(const std::string& state);
    bool        m_Open = false;
    int         m_DockFrames = 0;
    std::string m_Path;
    project::GraphBundle m_Bundle;
    filepanel::Status m_Status;
    float       m_InputsCheckAt = 0.0f;
    std::string m_InputsStamp;
    std::string m_ProtocolsStamp;
    bool        m_AutoSaveScheduled = false;
    bool        m_MoveCapture = false;
    DocumentSession m_Session;
    bool        m_ShowYaml = false;
    filepanel::FocusState m_Focus;
    std::unique_ptr<LogicGraphEditor>     m_Mgr;
};
