// ============================================================================
// File   : Robot-UI/src/ui/editors/LogicGraphCanvas.h
// Module : UI / Editors
// Brief  : 声明继承 ManagerBase 与 NodeGraphEditor 的逻辑图编辑器类
// Details:
//   - 定义 LogicGraphEditor 公共接口，覆盖多图管理、画布绘制与状态快照
//   - 声明节点粘贴、选区序列化、命令行下发及各侧边栏绘制方法
//   - 持有逻辑图集合 m_Items、发送与界面回调及命令接收器 m_CommandSink
// ============================================================================
#pragma once

#include "core/Core.h"
#include "document/Command.h"
#include "ui/canvas/NodeCanvasView.h"
#include "ui/canvas/NodeGraphEditorBase.h"
#include "model/LogicGraphModel.h"
#include "Walnut/Image.h"
#include "core/RenameNotifier.h"
// 逻辑图编辑器核心类，集成列表项管理与节点画布交互能力
class LogicGraphEditor : public ManagerBase, public NodeGraphEditor
{
public:

    // ----------------------------------------------------------------------------
    // 生命周期与列表项管理
    // ----------------------------------------------------------------------------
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

    // ----------------------------------------------------------------------------
    // 画布渲染、剪贴板与状态序列化
    // ----------------------------------------------------------------------------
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

    // 根据剪贴板 YAML 节点规格和坐标创建新节点并生成新 ID
    int CreateNodeFromClipboard(const YAML::Node& spec, int oldId, ImVec2 pos) override;
    // 依据节点 ID 重映射表恢复剪贴板中的节点连线
    void CreateLinkFromClipboard(const YAML::Node& link,
        const std::map<int, int>& remap) override;
    void SetOnStateRestored(std::function<void(const std::string&)> cb) { m_OnStateRestored = std::move(cb); }

    // ----------------------------------------------------------------------------
    // 节点画布与侧边栏绘制接口
    // ----------------------------------------------------------------------------
    // 绘制指定 LogicGraph 的完整节点画布编辑器界面
    void DrawNodeGraphEditor(LogicGraph& ng);
    // 将 YAML 字符串反序列化并加载到指定 LogicGraph
    bool LoadGraphYaml(LogicGraph& ng, const std::string& yaml);
    // 安全导出指定 LogicGraph 对应的 YAML 序列化文本
    std::string GraphYamlSafe(LogicGraph& ng);
    // 按节点类型绘制画布内各节点的引脚与交互控件
    void DrawNodeContents(LogicGraph& ng, EditorNode& node,
        const std::set<std::string>& analogKeys,
        const std::vector<OutputTargetInfo>& outputTargets);
    // 绘制按键输入与模拟量键值配置侧边栏
    void DrawKeyValuesSidebar(LogicGraph& ng, float sideWidth,
        const std::set<std::string>& analogKeys);
    // 绘制快捷触发器目标绑定配置侧边栏
    void DrawTriggerSidebar(LogicGraph& ng, float sideWidth);
    // 绘制全局变量管理与编辑面板
    void DrawVariablesPane(LogicGraph& ng);
    // 绘制遥测接收字段浏览与选择面板
    void DrawRxPane(LogicGraph& ng);

    // ----------------------------------------------------------------------------
    // 回调注入、坐标转换与撤销命令
    // ----------------------------------------------------------------------------
    void SetSendActionCb(std::function<void(int, bool, bool)> cb);
    void SetUiActionCb(std::function<void(int)> cb);
    void RequestNavigate() { m_SelectedGraph->RequestNavigate(); }
    void SetClipboardPath(const std::string& path) { m_ClipboardPath = path; }
    // 将屏幕空间坐标点转换为当前节点画布坐标系坐标
    ImVec2 ScreenToCanvas(ImVec2 p);
    void SetNodePosition(LogicGraph& ng, int id, ImVec2 pos);
    void SetCommandSink(std::function<void(std::unique_ptr<ICommand>)> sink)
    {
        m_CommandSink = std::move(sink);
    }
    // 向指定逻辑图添加节点并通过命令接收器记录撤销操作
    void AddNodeWithCommand(LogicGraph& ng, NodeType type);
    // 将新建连线提交至命令接收器以支持撤销重做
    void PushLinkCommand(LogicGraph& ng, const EditorLink& link);

    // ----------------------------------------------------------------------------
    // 多逻辑图数据存取与序列化接口
    // ----------------------------------------------------------------------------
    std::vector<LogicGraph> GetAllItems() const;
    // 加载外部 LogicGraph 列表替换当前全部编辑项
    void LoadItems(const std::vector<LogicGraph>& items);
    void ResetToDefault();
    std::string GetGraphYaml() const;
    bool        LoadGraphYaml(const std::string& yamlStr);
    // 将当前编辑中 LogicGraph 的状态写回对应列表项
    void SaveCurrentToItem();
    std::string GetGraphYamlForIndex(int idx);
    std::string GetGraphDataYamlForIndex(int idx);
protected:

    // ----------------------------------------------------------------------------
    // 基类画布拓扑查询与移动回调
    // ----------------------------------------------------------------------------
    bool NodeExists(int id) const override;
    void ForEachNodeId(const std::function<void(int)>& fn) const override;
    void ForEachLinkEditorId(const std::function<void(int)>& fn) const override;
    void OnNodePositionSet(int id, ImVec2 pos) override;
    // 批量应用基类收集的节点移动结果
    void ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves) override;

private:

    // ----------------------------------------------------------------------------
    // 内部状态同步与成员字段
    // ----------------------------------------------------------------------------
    // 将当前选中索引对应的列表项同步至活跃图指针
    void LoadItemToCurrent();
    std::vector<std::unique_ptr<LogicGraph>> m_Items;
    int m_SelectedIndex = 0;
    LogicGraph* m_SelectedGraph = nullptr;
    std::function<void(int, bool, bool)> m_StoredSendActionCb;
    std::function<void(int)> m_StoredUiActionCb;
    std::string m_ClipboardPath;
    std::function<void(std::unique_ptr<ICommand>)> m_CommandSink;
    std::function<void(const std::string&)> m_OnStateRestored;
};
