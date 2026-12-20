// ============================================================================
// File   : Robot-UI/src/ui/editors/LogicGraphCanvas.cpp
// Module : UI / Editors
// Brief  : 实现逻辑图编辑器核心管理、序列化与撤销操作
// Details:
//   - LogicGraphEditor 管理逻辑图列表增删改选与上下文切换
//   - 提供 AddNodeWithCommand、PushLinkCommand 等命令式撤销重做
//   - 实现选区剪贴板复制剪切粘贴、节点连线删除及运行态只读判断
// ============================================================================
#include "ui/editors/LogicGraphCanvas.h"
#include "document/EditorSupport.h"
#include "ui/canvas/NodeCanvasModel.h"
#include <yaml-cpp/yaml.h>
#include <cstdio>
#include <functional>
#include <set>
namespace ed = ax::NodeEditor;

// ----------------------------------------------------------------------------
// 逻辑图多条目管理
// ----------------------------------------------------------------------------
// 新建逻辑图条目并绑定存储的动作回调，若为首个条目则自动设为当前选中项
void LogicGraphEditor::AddItem()
{
    auto graph = std::make_unique<LogicGraph>();
    graph->id = NextId();
    snprintf(graph->name, sizeof(graph->name), "Item_%d", graph->id);
    if (m_StoredSendActionCb) graph->SetSendActionCb(m_StoredSendActionCb);
    if (m_StoredUiActionCb) graph->SetUiActionCb(m_StoredUiActionCb);
    m_Items.push_back(std::move(graph));
    if (m_Items.size() == 1) {
        m_SelectedIndex = 0;
        m_Items[0]->isSelected = true;
        m_SelectedGraph = m_Items[0].get();
    }
}

// 按 ID 移除指定逻辑图条目并修正选中索引与当前图指针
void LogicGraphEditor::RemoveItem(int id)
{
    int index = -1;
    for (int i = 0; i < (int)m_Items.size(); ++i)
        if (m_Items[i]->id == id) { index = i; break; }
    if (index < 0 || index >= (int)m_Items.size()) return;
    // 至少保留一个逻辑图条目，防止编辑器出现无选中图的空状态
    if (m_Items.size() <= 1) return;
    m_Items.erase(m_Items.begin() + index);
    if (m_SelectedIndex >= (int)m_Items.size())
        m_SelectedIndex = (int)m_Items.size() - 1;
    if (!m_Items.empty()) {
        m_Items[m_SelectedIndex]->isSelected = true;
        m_SelectedGraph = m_Items[m_SelectedIndex].get();
    }
}

// 切换当前选中的逻辑图条目，先保存当前画布修改再加载目标条目
void LogicGraphEditor::SetSelectedIndex(int idx)
{
    if (idx >= 0 && idx < (int)m_Items.size()) {
        SaveCurrentToItem();
        for (auto& it : m_Items) it->isSelected = false;
        m_SelectedIndex = idx;
        m_Items[idx]->isSelected = true;
        LoadItemToCurrent();
    }
}

// 按 ID 重命名指定逻辑图条目并触发 graph 重命名通知
void LogicGraphEditor::RenameItem(int id, const char* newName)
{
    for (auto& graph : m_Items)
        if (graph->id == id)
        {
            const std::string oldName = graph->name;
            strncpy_s(graph->name, newName, sizeof(graph->name) - 1);
            NotifyRenamed("graph", oldName, newName);
            break;
        }
}

// 将当前选中逻辑图的画布 YAML 写回条目缓存并重新解析图数据
void LogicGraphEditor::SaveCurrentToItem()
{
    if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)m_Items.size()) {
        auto& graph = m_Items[m_SelectedIndex];
        graph->editorYaml = GetGraphYaml();
        graph->LoadGraphData(graph->editorYaml);
    }
}

// 将选中条目的回调与 YAML 数据加载到当前活动画布中
void LogicGraphEditor::LoadItemToCurrent()
{
    if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)m_Items.size()) {
        auto& graph = m_Items[m_SelectedIndex];
        m_SelectedGraph = graph.get();
        if (m_StoredSendActionCb) m_SelectedGraph->SetSendActionCb(m_StoredSendActionCb);
        if (m_StoredUiActionCb) m_SelectedGraph->SetUiActionCb(m_StoredUiActionCb);
        LoadGraphYaml(graph->editorYaml);
    }
}

// ----------------------------------------------------------------------------
// 生命周期与画布上下文管理
// ----------------------------------------------------------------------------
// 初始化默认逻辑图条目并绑定当前选中图与画布上下文
LogicGraphEditor::LogicGraphEditor()
{
    // 构造期间需先绑定 NodeEditor 上下文创建初始条目，结束时重置为空
    ed::SetCurrentEditor(m_Canvas.Context());
    AddItem();
    m_Items[0]->isSelected = true;
    m_SelectedGraph = m_Items[0].get();
    ed::SetCurrentEditor(nullptr);
}

LogicGraphEditor::~LogicGraphEditor()
{
}

// 在临时切换的 NodeEditor 上下文中将 YAML 加载到指定逻辑图
bool LogicGraphEditor::LoadGraphYaml(LogicGraph& ng, const std::string& yaml)
{
    // 保存并在加载后恢复原有 NodeEditor 上下文，避免干扰外部画布状态
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    const bool ok = ng.LoadGraphYaml(yaml);
    ed::SetCurrentEditor(prev);
    return ok;
}

// ----------------------------------------------------------------------------
// 撤销重做命令封装
// ----------------------------------------------------------------------------
// 向指定逻辑图添加节点并向命令接收器提交可撤销重做的 LambdaCommand
void LogicGraphEditor::AddNodeWithCommand(LogicGraph& ng, NodeType type)
{
    ng.AddNode(type);
    if (ng.m_Nodes.empty())
        return;
    EditorNode node = ng.m_Nodes.back();
    const int id = (int)node.ID.Get();
    const ImVec2 pos = ed::GetNodePosition(node.ID);
    std::vector<int> pins;
    for (const auto& p : node.Inputs) pins.push_back((int)p.ID.Get());
    for (const auto& p : node.Outputs) pins.push_back((int)p.ID.Get());

    auto undo = [this, &ng, id, pins]() {
        // 撤销节点前需先移除关联引脚上的全部连线再删除节点并重建节点状态
        std::set<int> pinSet(pins.begin(), pins.end());
        ng.m_Links.erase(std::remove_if(ng.m_Links.begin(), ng.m_Links.end(),
            [&](const EditorLink& l) {
                return pinSet.count((int)l.StartPinID.Get()) || pinSet.count((int)l.EndPinID.Get());
            }), ng.m_Links.end());
        ng.m_Nodes.erase(std::remove_if(ng.m_Nodes.begin(), ng.m_Nodes.end(),
            [id](const EditorNode& n) { return (int)n.ID.Get() == id; }), ng.m_Nodes.end());
        ng.RebuildAllNodes();
        };
    auto redo = [this, &ng, node, pos]() {
        ng.m_Nodes.push_back(node);
        ng.RebuildAllNodes();
        // 重做恢复节点坐标前必须显式切换至当前画布的 NodeEditor 上下文
        ed::EditorContext* prev = ed::GetCurrentEditor();
        ed::SetCurrentEditor(m_Canvas.Context());
        ed::SetNodePosition(node.ID, pos);
        ed::SetCurrentEditor(prev);
        };

    if (m_CommandSink)
        m_CommandSink(std::make_unique<LambdaCommand>(undo, redo));
}

// 将新增连线操作封装为可撤销重做的 LambdaCommand 提交至命令队列
void LogicGraphEditor::PushLinkCommand(LogicGraph& ng, const EditorLink& link)
{
    auto undo = [this, &ng, id = (int)link.ID.Get()]() {
        ng.m_Links.erase(std::remove_if(ng.m_Links.begin(), ng.m_Links.end(),
            [id](const EditorLink& l) { return (int)l.ID.Get() == id; }), ng.m_Links.end());
        };
    auto redo = [this, &ng, link]() {
        ng.m_Links.push_back(link);
        };
    if (m_CommandSink)
        m_CommandSink(std::make_unique<LambdaCommand>(undo, redo));
}

// ----------------------------------------------------------------------------
// 画布坐标与回调分发
// ----------------------------------------------------------------------------
// 在受保护的 NodeEditor 上下文中将屏幕坐标转换为画布坐标
ImVec2 LogicGraphEditor::ScreenToCanvas(ImVec2 p)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    const ImVec2 out = ed::ScreenToCanvas(p);
    ed::SetCurrentEditor(prev);
    return out;
}
// 在作用域保护的 NodeEditor 上下文中设置指定节点的画布坐标
void LogicGraphEditor::SetNodePosition(LogicGraph& ng, int id, ImVec2 pos)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    if (ng.FindNode(ed::NodeId(id)))
        ed::SetNodePosition(ed::NodeId(id), pos);
    ed::SetCurrentEditor(prev);
}

// 在作用域保护的 NodeEditor 上下文中安全导出指定逻辑图的 YAML
std::string LogicGraphEditor::GraphYamlSafe(LogicGraph& ng)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    std::string y = ng.GetGraphYaml();
    ed::SetCurrentEditor(prev);
    return y;
}

// 保存发送动作回调并同步分发给当前选中图与全部逻辑图条目
void LogicGraphEditor::SetSendActionCb(std::function<void(int, bool, bool)> cb)
{
    m_StoredSendActionCb = cb;
    if (m_SelectedGraph) m_SelectedGraph->SetSendActionCb(cb);
    for (auto& g : m_Items)
        if (g) g->SetSendActionCb(cb);
}

// 保存界面动作回调并同步分发给当前选中图与全部逻辑图条目
void LogicGraphEditor::SetUiActionCb(std::function<void(int)> cb)
{
    m_StoredUiActionCb = cb;
    if (m_SelectedGraph) m_SelectedGraph->SetUiActionCb(cb);
    for (auto& g : m_Items)
        if (g) g->SetUiActionCb(cb);
}

// ----------------------------------------------------------------------------
// 条目快照与 YAML 读写
// ----------------------------------------------------------------------------
// 刷新当前选中图状态后深拷贝并返回所有逻辑图条目的快照列表
std::vector<LogicGraph> LogicGraphEditor::GetAllItems() const
{
    if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)m_Items.size()) {
        // const 接口中通过 const_cast 先将活动画布的 YAML 刷回条目缓存
        auto& graph = const_cast<LogicGraphEditor*>(this)->m_Items[m_SelectedIndex];
        graph->editorYaml = const_cast<LogicGraphEditor*>(this)->GetGraphYaml();
        graph->LoadGraphData(graph->editorYaml);
    }
    std::vector<LogicGraph> snap;
    for (const auto& g : m_Items) {
        LogicGraph clone;
        clone.id = g->id;
        clone.isSelected = g->isSelected;
        strncpy_s(clone.name, g->name, sizeof(clone.name) - 1);
        clone.editorYaml = g->editorYaml;
        std::string yamlData = g->GetGraphDataYaml();
        if (!yamlData.empty()) clone.LoadGraphData(yamlData);
        snap.push_back(std::move(clone));
    }
    return snap;
}

// 批量加载逻辑图条目列表，空列表时兜底创建默认条目并恢复键值快照
void LogicGraphEditor::LoadItems(const std::vector<LogicGraph>& items)
{
    // 重建条目列表前备份当前选中图的运行时键值快照并在重载后恢复
    auto kvSnapshot = m_SelectedGraph ? m_SelectedGraph->GetKeyValuesSnapshot() : std::map<std::string, float>{};
    int oldSelectedIdx = m_SelectedIndex;
    m_Items.clear();
    m_SelectedGraph = nullptr;
    for (const auto& src : items) {
        auto graph = std::make_unique<LogicGraph>();
        graph->id = src.id;
        graph->isSelected = src.isSelected;
        strncpy_s(graph->name, src.name, sizeof(graph->name) - 1);
        graph->editorYaml = src.editorYaml;
        if (!src.editorYaml.empty()) {
            graph->LoadGraphData(src.editorYaml);
        }
        m_Items.push_back(std::move(graph));
    }
    if (m_Items.empty()) {
        AddItem();
        m_Items[0]->isSelected = true;
        m_SelectedIndex = 0;
    }
    else {
        m_SelectedIndex = (oldSelectedIdx >= 0 && oldSelectedIdx < (int)m_Items.size()) ? oldSelectedIdx : 0;
        for (auto& it : m_Items) it->isSelected = false;
        m_Items[m_SelectedIndex]->isSelected = true;
    }
    LoadItemToCurrent();
    if (m_SelectedGraph) m_SelectedGraph->SetKeyValues(kvSnapshot);
}

// 清空全部逻辑图条目并重置为仅包含单个默认条目的初始状态
void LogicGraphEditor::ResetToDefault()
{
    m_Items.clear();
    m_SelectedGraph = nullptr;
    m_SelectedIndex = 0;
    AddItem();
    if (!m_Items.empty()) {
        m_Items[0]->isSelected = true;
        LoadItemToCurrent();
    }
}

std::string LogicGraphEditor::GetGraphYaml() const
{
    ed::SetCurrentEditor(m_Canvas.Context());
    return m_SelectedGraph->GetGraphYaml();
}

// 获取指定索引条目的图数据 YAML，若为当前选中项则先保存最新状态
std::string LogicGraphEditor::GetGraphYamlForIndex(int idx)
{
    if (idx < 0 || idx >= (int)m_Items.size()) return {};
    if (idx == m_SelectedIndex) {
        const_cast<LogicGraphEditor*>(this)->SaveCurrentToItem();
    }
    return m_Items[idx]->GetGraphDataYaml();
}

// 获取指定索引条目的图数据 YAML，优先读取活动选中图的实时数据
std::string LogicGraphEditor::GetGraphDataYamlForIndex(int idx)
{
    if (idx < 0 || idx >= (int)m_Items.size()) return {};
    if (idx == m_SelectedIndex && m_SelectedGraph)
        return m_SelectedGraph->GetGraphDataYaml();
    return m_Items[idx]->GetGraphDataYaml();
}

// 绑定画布上下文并将非空 YAML 字符串加载到当前选中逻辑图
bool LogicGraphEditor::LoadGraphYaml(const std::string& yamlStr)
{
    if (yamlStr.empty()) return false;
    ed::SetCurrentEditor(m_Canvas.Context());
    return m_SelectedGraph->LoadGraphYaml(yamlStr);
}

// ----------------------------------------------------------------------------
// 整图剪贴板与状态恢复
// ----------------------------------------------------------------------------
// 将当前选中逻辑图打包为 type 为 nodegraph 的剪贴板 YAML 字符串
std::string LogicGraphEditor::ClipboardCopySelected()
{
    if (m_SelectedIndex < 0 || m_SelectedIndex >= (int)m_Items.size()) return {};
    SaveCurrentToItem();
    std::string yaml = m_Items[m_SelectedIndex]->GetGraphDataYaml();
    if (yaml.empty()) return {};
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "type" << YAML::Value << "nodegraph";
    out << YAML::Key << "name" << YAML::Value << m_Items[m_SelectedIndex]->name;
    out << YAML::Key << "graph" << YAML::Value << yaml;
    out << YAML::EndMap;
    return out.c_str();
}

// 从 nodegraph 剪贴板 YAML 解析并新建逻辑图条目，自动去重命名
void LogicGraphEditor::ClipboardPaste(const std::string& yaml)
{
    try {
        YAML::Node root = YAML::Load(yaml);
        if (!root.IsMap()) return;
        std::string type = root["type"] ? root["type"].as<std::string>() : "";
        if (type != "nodegraph") return;
        std::string baseName = root["name"] ? root["name"].as<std::string>() : "Pasted";
        int n = 1;
        std::string finalName = baseName;
        // 通过递增数字后缀循环检查重名，保证粘贴后的条目名称唯一
        while (true) {
            bool dup = false;
            for (auto& g : m_Items)
                if (std::string(g->name) == finalName) { dup = true; break; }
            if (!dup) break;
            finalName = baseName + "_" + std::to_string(n++);
        }
        AddItem();
        auto& newGraph = m_Items.back();
        strncpy_s(newGraph->name, sizeof(newGraph->name), finalName.c_str(), sizeof(newGraph->name) - 1);
        std::string graphData = root["graph"] ? root["graph"].as<std::string>() : "";
        if (!graphData.empty())
            newGraph->LoadGraphData(graphData);
    }
    // 捕获并忽略 YAML 解析异常，防止格式非法的剪贴板内容引发崩溃
    catch (...) {}
}

// 捕获当前选中逻辑图的完整 YAML 状态文本用于快照或撤销
std::string LogicGraphEditor::CaptureState() const
{
    LogicGraph* g = m_SelectedGraph;
    return g ? const_cast<LogicGraphEditor*>(this)->GraphYamlSafe(*g) : std::string();
}

// 从状态文本恢复当前选中逻辑图并在完成后触发状态恢复回调
void LogicGraphEditor::RestoreState(const std::string& state)
{
    LogicGraph* g = m_SelectedGraph;
    if (!g)
        return;
    LoadGraphYaml(*g, state);
    if (m_OnStateRestored)
        m_OnStateRestored(state);
}

// ----------------------------------------------------------------------------
// 节点级剪贴板与画布模型回调
// ----------------------------------------------------------------------------
// 依据剪贴板 YAML 节点生成新节点并恢复属性、引脚类型及画布位置
int LogicGraphEditor::CreateNodeFromClipboard(const YAML::Node& yn, int oldId, ImVec2 pos)
{
    (void)oldId;
    LogicGraph* g = m_SelectedGraph;
    if (!g || !yn.IsMap() || !yn["type"])
        return 0;
    EditorNode* node = g->SpawnNode((NodeType)yn["type"].as<int>());
    if (!node)
        return 0;
    const int id = (int)node->ID.Get();
    node->Value = yn["value"] ? yn["value"].as<float>() : 0.0f;
    node->KeyName = yn["key_name"] ? yn["key_name"].as<std::string>() : "";
    node->OpMode = yn["op_mode"] ? yn["op_mode"].as<int>() : 0;
    node->OutputTarget = yn["output_target"] ? yn["output_target"].as<std::string>() : "";
    node->CommIndex = yn["comm_index"] ? yn["comm_index"].as<int>() : 0;
    node->GlobalVarId = yn["global_var_id"] ? yn["global_var_id"].as<int>() : -1;
    if (yn["shortcut_action"]) node->ShortcutActionIndex = yn["shortcut_action"].as<int>();
    // 仅当存在 shortcut_send_index 时成组恢复快捷发送协议与帧字段
    if (yn["shortcut_send_index"])
    {
        node->ShortcutSendIndex = yn["shortcut_send_index"].as<int>();
        node->ShortcutProtocol = yn["shortcut_protocol"] ? yn["shortcut_protocol"].as<std::string>() : "";
        node->ShortcutFrame = yn["shortcut_frame"] ? yn["shortcut_frame"].as<std::string>() : "";
        node->ShortcutSendMode = yn["shortcut_send_mode"] ? yn["shortcut_send_mode"].as<int>() : 0;
    }
    if (yn["param"] && yn["param"].IsSequence())
        for (size_t i = 0; i < yn["param"].size() && i < 8; ++i)
            node->Param[i] = yn["param"][i].as<float>();
    if (yn["mode_labels"] && yn["mode_labels"].IsSequence())
    {
        node->ModeLabels.clear();
        for (auto ml : yn["mode_labels"]) node->ModeLabels.push_back(ml.as<std::string>());
    }
    if (yn["output_types"] && yn["output_types"].IsSequence())
        for (size_t i = 0; i < yn["output_types"].size() && i < node->Outputs.size(); ++i)
            node->Outputs[i].Type = (PinType)yn["output_types"][i].as<int>();
    if (yn["input_types"] && yn["input_types"].IsSequence())
        for (size_t i = 0; i < yn["input_types"].size() && i < node->Inputs.size(); ++i)
            node->Inputs[i].Type = (PinType)yn["input_types"][i].as<int>();
    node->X = pos.x;
    node->Y = pos.y;
    SetNodePosition(*g, id, pos);
    return id;
}

// 根据新旧节点 ID 映射表与引脚索引在当前逻辑图中重建剪贴板连线
void LogicGraphEditor::CreateLinkFromClipboard(const YAML::Node& yl,
    const std::map<int, int>& remap)
{
    LogicGraph* g = m_SelectedGraph;
    if (!g || !yl.IsMap())
        return;
    const auto from = remap.find(yl["from_node"] ? yl["from_node"].as<int>() : -1);
    const auto to = remap.find(yl["to_node"] ? yl["to_node"].as<int>() : -1);
    if (from == remap.end() || to == remap.end())
        return;
    EditorNode* src = g->FindNode(ax::NodeEditor::NodeId(from->second));
    EditorNode* dst = g->FindNode(ax::NodeEditor::NodeId(to->second));
    if (!src || !dst)
        return;
    const int fromPin = yl["from_pin"] ? yl["from_pin"].as<int>() : -1;
    const int toPin = yl["to_pin"] ? yl["to_pin"].as<int>() : -1;
    if (fromPin < 0 || toPin < 0 ||
        fromPin >= (int)src->Outputs.size() || toPin >= (int)dst->Inputs.size())
        return;
    g->m_Links.emplace_back(g->AllocLinkId(), src->Outputs[fromPin].ID, dst->Inputs[toPin].ID);
}

bool LogicGraphEditor::NodeExists(int id) const
{
    LogicGraph* g = m_SelectedGraph;
    return g && g->FindNode(ax::NodeEditor::NodeId(id)) != nullptr;
}

void LogicGraphEditor::ForEachNodeId(const std::function<void(int)>& fn) const
{
    LogicGraph* g = m_SelectedGraph;
    if (!g) return;
    for (const auto& n : g->m_Nodes) fn((int)n.ID.Get());
}

void LogicGraphEditor::ForEachLinkEditorId(const std::function<void(int)>& fn) const
{
    LogicGraph* g = m_SelectedGraph;
    if (!g) return;
    for (const auto& l : g->m_Links) fn((int)l.ID.Get());
}
void LogicGraphEditor::OnNodePositionSet(int id, ImVec2 pos)
{
    LogicGraph* g = m_SelectedGraph;
    if (!g) return;
    for (auto& n : g->m_Nodes)
    {
        if ((int)n.ID.Get() != id) continue;
        n.X = pos.x;
        n.Y = pos.y;
        return;
    }
}

// 批量应用 nodecanvas::NodeMove 列表中的目标坐标更新节点位置
void LogicGraphEditor::ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves)
{
    LogicGraph* g = m_SelectedGraph;
    if (!g) return;
    for (const auto& mv : moves)
    {
        for (auto& n : g->m_Nodes)
        {
            if ((int)n.ID.Get() != mv.id) continue;
            n.X = mv.after.x;
            n.Y = mv.after.y;
            break;
        }
    }
}

// ----------------------------------------------------------------------------
// 选区序列化与图元编辑
// ----------------------------------------------------------------------------
// 序列化当前选中节点及其内部连线并编码为 logic 类型的剪贴板文本
std::string LogicGraphEditor::SerializeSelection() const
{
    LogicGraph* ng = m_SelectedGraph;
    if (!ng)
        return {};

    std::set<int> selectedIds;
    for (const auto& n : ng->m_Nodes)
        if (ed::IsNodeSelected(n.ID))
            selectedIds.insert((int)n.ID.Get());
    if (selectedIds.empty())
        return {};

    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
    for (const auto& n : ng->m_Nodes)
    {
        if (!selectedIds.count((int)n.ID.Get()))
            continue;
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << (int)n.ID.Get();
        out << YAML::Key << "type" << YAML::Value << (int)n.Type;
        out << YAML::Key << "x" << YAML::Value << n.X;
        out << YAML::Key << "y" << YAML::Value << n.Y;
        out << YAML::Key << "value" << YAML::Value << n.Value;
        out << YAML::Key << "key_name" << YAML::Value << n.KeyName;
        out << YAML::Key << "op_mode" << YAML::Value << n.OpMode;
        out << YAML::Key << "output_target" << YAML::Value << n.OutputTarget;
        out << YAML::Key << "comm_index" << YAML::Value << n.CommIndex;
        out << YAML::Key << "global_var_id" << YAML::Value << n.GlobalVarId;
        if (n.ShortcutActionIndex >= 0)
            out << YAML::Key << "shortcut_action" << YAML::Value << n.ShortcutActionIndex;
        if (n.ShortcutSendIndex >= 0 || !n.ShortcutProtocol.empty())
        {
            out << YAML::Key << "shortcut_send_index" << YAML::Value << n.ShortcutSendIndex;
            if (!n.ShortcutProtocol.empty())
                out << YAML::Key << "shortcut_protocol" << YAML::Value << n.ShortcutProtocol;
            if (!n.ShortcutFrame.empty())
                out << YAML::Key << "shortcut_frame" << YAML::Value << n.ShortcutFrame;
            out << YAML::Key << "shortcut_send_mode" << YAML::Value << n.ShortcutSendMode;
        }
        out << YAML::Key << "param" << YAML::Value << YAML::BeginSeq;
        for (int i = 0; i < 8; ++i) out << n.Param[i];
        out << YAML::EndSeq;
        out << YAML::Key << "mode_labels" << YAML::Value << YAML::BeginSeq;
        for (const auto& s : n.ModeLabels) out << s;
        out << YAML::EndSeq;
        out << YAML::Key << "state_f" << YAML::Value << YAML::BeginSeq;
        for (int i = 0; i < 4; ++i) out << n.StateF[i];
        out << YAML::EndSeq;
        out << YAML::Key << "state_b" << YAML::Value << YAML::BeginSeq;
        for (int i = 0; i < 4; ++i) out << n.StateB[i];
        out << YAML::EndSeq;
        out << YAML::Key << "state_dt" << YAML::Value << n.StateDt;
        out << YAML::Key << "input_types" << YAML::Value << YAML::BeginSeq;
        for (const auto& p : n.Inputs) out << (int)p.Type;
        out << YAML::EndSeq;
        out << YAML::Key << "output_types" << YAML::Value << YAML::BeginSeq;
        for (const auto& p : n.Outputs) out << (int)p.Type;
        out << YAML::EndSeq;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;

    out << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
    for (const auto& l : ng->m_Links)
    {
        int fromNodeId = -1, toNodeId = -1;
        int fromPinIdx = -1, toPinIdx = -1;
        for (const auto& n : ng->m_Nodes)
        {
            for (size_t i = 0; i < n.Outputs.size(); ++i)
                if (n.Outputs[i].ID == l.StartPinID) { fromNodeId = (int)n.ID.Get(); fromPinIdx = (int)i; break; }
            for (size_t i = 0; i < n.Inputs.size(); ++i)
                if (n.Inputs[i].ID == l.EndPinID) { toNodeId = (int)n.ID.Get(); toPinIdx = (int)i; break; }
        }
        if (fromNodeId < 0 || toNodeId < 0)
            continue;
        // 仅保留起止节点同时位于选区内的连线，避免粘贴时产生悬空边
        if (!selectedIds.count(fromNodeId) || !selectedIds.count(toNodeId))
            continue;
        out << YAML::BeginMap;
        out << YAML::Key << "from_node" << YAML::Value << fromNodeId;
        out << YAML::Key << "from_pin" << YAML::Value << fromPinIdx;
        out << YAML::Key << "to_node" << YAML::Value << toNodeId;
        out << YAML::Key << "to_pin" << YAML::Value << toPinIdx;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::EndMap;

    return nodecanvas::EncodeClipboard("logic", YAML::Load(out.c_str()));
}

// 移除当前选中的所有节点与关联悬空连线并重建图节点状态
void LogicGraphEditor::CutSelection()
{
    LogicGraph* ng = m_SelectedGraph;
    if (!ng)
        return;
    ng->m_Nodes.erase(std::remove_if(ng->m_Nodes.begin(), ng->m_Nodes.end(),
        [&](const EditorNode& n) { return ed::IsNodeSelected(n.ID); }), ng->m_Nodes.end());
    // 删除选中节点后扫描存活引脚，清理两端任一端失效的悬空连线
    ng->m_Links.erase(std::remove_if(ng->m_Links.begin(), ng->m_Links.end(),
        [&](const EditorLink& l)
        {
            bool startAlive = false, endAlive = false;
            for (const auto& n : ng->m_Nodes)
            {
                for (const auto& p : n.Outputs) if (p.ID == l.StartPinID) startAlive = true;
                for (const auto& p : n.Inputs) if (p.ID == l.EndPinID) endAlive = true;
            }
            return !startAlive || !endAlive;
        }), ng->m_Links.end());
    ng->RebuildAllNodes();
}

// 将 logic 剪贴板文本粘贴至当前逻辑图并在成功后重建全部节点
bool LogicGraphEditor::PasteSelection(const std::string& text)
{
    if (!m_SelectedGraph || text.empty())
        return false;
    const bool ok = nodecanvas::PasteFromText(*this, m_Canvas, "logic", text);
    if (ok)
        m_SelectedGraph->RebuildAllNodes();
    return ok;
}
// 按 ID 删除指定节点、级联清理关联引脚连线并重建图节点状态
void LogicGraphEditor::RemoveNode(int id)
{
    LogicGraph* ng = m_SelectedGraph;
    if (!ng)
        return;
    auto it = std::find_if(ng->m_Nodes.begin(), ng->m_Nodes.end(),
        [id](const EditorNode& n) { return (int)n.ID.Get() == id; });
    if (it == ng->m_Nodes.end())
        return;
    std::set<int> pins;
    for (const auto& p : it->Inputs) pins.insert((int)p.ID.Get());
    for (const auto& p : it->Outputs) pins.insert((int)p.ID.Get());
    ng->m_Links.erase(std::remove_if(ng->m_Links.begin(), ng->m_Links.end(),
        [&](const EditorLink& l) {
            return pins.count((int)l.StartPinID.Get()) || pins.count((int)l.EndPinID.Get());
        }), ng->m_Links.end());
    ng->m_Nodes.erase(it);
    ng->RebuildAllNodes();
}

// 按 linkId 从当前选中逻辑图中移除对应的连线记录
void LogicGraphEditor::RemoveLinkById(uint64_t linkId)
{
    LogicGraph* ng = m_SelectedGraph;
    if (!ng)
        return;
    ng->m_Links.erase(std::remove_if(ng->m_Links.begin(), ng->m_Links.end(),
        [linkId](const EditorLink& l) { return (uint64_t)l.ID.Get() == linkId; }),
        ng->m_Links.end());
}
bool LogicGraphEditor::IsReadOnly() const
{
    return m_SelectedGraph && m_SelectedGraph->m_IsRunning;
}
