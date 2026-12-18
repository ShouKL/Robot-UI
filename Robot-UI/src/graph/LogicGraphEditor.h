#pragma once
// ==========================================================================
// LogicGraphEditor.h — 节点图编辑器管理器
// --------------------------------------------------------------------------
// LogicGraphEditor — visual node graph editor with item list management.
// Contains one active LogicGraph + EditorContext. Each item is a named
// workspace snapshot (unique_ptr<LogicGraph>). Inherits ManagerBase.
// ==========================================================================
#include "..\core\Core.h"
#include "..\core\Command.h"
#include "NodeCanvas.h"
#include "NodeGraphEditor.h"
#include "LogicGraph.h"
#include "Walnut/Image.h"
#include "..\core\ManagerBase.h"
class LogicGraphEditor : public ManagerBase, public NodeGraphEditor
{
public:
    LogicGraphEditor();
    ~LogicGraphEditor();
    void AddItem() override;
    void RemoveItem(int id) override;
    void RenameItem(int id, const char* newName) override;
    LogicGraph* GetSelectedGraph() const { return m_SelectedGraph; }
    void SetSelectedIndex(int idx);
    int    GetItemCount() const override { return (int)m_Items.size(); }
    int    GetItemId(int index) const override { return m_Items[index]->id; }
    char* GetItemNameBuf(int index) override { return m_Items[index]->name; }
    int    GetSelectedIndex() const override { return m_SelectedIndex; }
    void   SelectItem(int index) override { SetSelectedIndex(index); }
    void DrawContent() override;
    std::string ClipboardCopySelected() override;
    void        ClipboardPaste(const std::string& yaml) override;
    std::string CaptureState() const override;
    void        RestoreState(const std::string& state) override;
    std::string SerializeSelection() const override;
    bool        PasteSelection(const std::string& text) override;
    void        CutSelection() override;
    void        RemoveNode(int id) override;
    void        RemoveLinkById(uint64_t linkId) override;
    bool        IsReadOnly() const override;

    // ---- INodeCanvasModel（画布契约；文件面板只做 IO，不再实现）----
    int CreateNodeFromClipboard(const YAML::Node& spec, int oldId, ImVec2 pos) override;
    void CreateLinkFromClipboard(const YAML::Node& link,
        const std::map<int, int>& remap) override;
    // 恢复快照后通知面板更新基线（撤销/重做用）
    void SetOnStateRestored(std::function<void(const std::string&)> cb) { m_OnStateRestored = std::move(cb); }
    // ---- Drawing (all UI rendering moved from LogicGraph to Manager) ----
    void DrawNodeGraphEditor(LogicGraph& ng);
    // 在正确的 editor context 里加载图（LoadGraphData 里会调 ed::SetNodePosition，
    // 上下文不对时坐标会丢，节点就会全叠在原点）
    bool LoadGraphYaml(LogicGraph& ng, const std::string& yaml);
    // 在正确的 editor context 里取 YAML（GetGraphYaml 内部要读节点坐标）
    std::string GraphYamlSafe(LogicGraph& ng);
    void DrawNodeContents(LogicGraph& ng, EditorNode& node,
        const std::set<std::string>& analogKeys,
        const std::vector<OutputTargetInfo>& outputTargets);
    void DrawKeyValuesSidebar(LogicGraph& ng, float sideWidth,
        const std::set<std::string>& analogKeys);
    void DrawGlobalsSidebar(LogicGraph& ng, float sideWidth);
    void DrawCommRefsSidebar(LogicGraph& ng, float sideWidth);
    void DrawTriggerSidebar(LogicGraph& ng, float sideWidth);
    void DrawVariablesPane(LogicGraph& ng);
    void DrawRxPane(LogicGraph& ng);
    // ---- Dependency injection ----
    void SetSendActionCb(std::function<void(int, bool, bool)> cb);
    void SetUiActionCb(std::function<void(int)> cb);
    // ---- Internal (called by ConfigManagers / app) ----
    void RequestNavigate() { m_SelectedGraph->RequestNavigate(); }
    void SetClipboardPath(const std::string& path) { m_ClipboardPath = path; }
    void SetPasteHandler(std::function<bool()> handler) { m_PasteHandler = std::move(handler); }
    ImVec2 ScreenToCanvas(ImVec2 p);
    void SetNodePosition(LogicGraph& ng, int id, ImVec2 pos);
    void SetCommandSink(std::function<void(std::unique_ptr<ICommand>)> sink)
    {
        m_CommandSink = std::move(sink);
    }
    void AddNodeWithCommand(LogicGraph& ng, NodeType type);
    void PushLinkCommand(LogicGraph& ng, const EditorLink& link);
    // ---- Item snapshot / restore ----
    std::vector<LogicGraph> GetAllItems() const;
    void LoadItems(const std::vector<LogicGraph>& items);
    void ResetToDefault();
    // ---- Graph YAML (for SaveCurrentToItem / LoadItemToCurrent) ----
    std::string GetGraphYaml() const;
    bool        LoadGraphYaml(const std::string& yamlStr);
    void SaveCurrentToItem();
    // ----   状态 / LogicGraph    ----
    std::string GetGraphYamlForIndex(int idx);
    std::string GetGraphDataYamlForIndex(int idx);  // no SaveCurrentToItem side effect
protected:
    bool NodeExists(int id) const override;
    void ForEachNodeId(const std::function<void(int)>& fn) const override;
    void ForEachLinkEditorId(const std::function<void(int)>& fn) const override;
    void OnNodePositionSet(int id, ImVec2 pos) override;
    void ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves) override;

private:
    void LoadItemToCurrent();
    std::vector<std::unique_ptr<LogicGraph>> m_Items;
    int m_SelectedIndex = 0;
    LogicGraph* m_SelectedGraph = nullptr;
    std::function<void(int, bool, bool)> m_StoredSendActionCb;
    std::function<void(int)> m_StoredUiActionCb;
    // ---- Clipboard (Copy/Paste) ----
    std::string m_ClipboardPath;  // 当前面板路径，用于消费 App 的剪贴板请求
    std::function<void(std::unique_ptr<ICommand>)> m_CommandSink;
    std::function<bool()> m_PasteHandler;
    std::function<void(const std::string&)> m_OnStateRestored;
};
