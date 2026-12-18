// ==========================================================================
// LogicGraphEditor.cpp — 管理器本体：条目列表、生命周期、YAML 存取、撤销入栈
// ==========================================================================
#include "LogicGraphEditor.h"
#include "..\core\Clipboard.h"
#include "..\core\PanelSupport.h"
#include "..\io\FileManager.h"
#include "..\runtime\TelemetryStore.h"
#include "NodeCanvasModel.h"
#include <yaml-cpp/yaml.h>
#include <cstdio>
#include <functional>
#include <set>
namespace ed = ax::NodeEditor;

// ==========================================================================
// ManagerBase: AddItem / RemoveItem / Select
// ==========================================================================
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

void LogicGraphEditor::RemoveItem(int id)
{
    //    unique_ptr  ，  FindNodeIndex（  .id → ->id）
    int index = -1;
    for (int i = 0; i < (int)m_Items.size(); ++i)
        if (m_Items[i]->id == id) { index = i; break; }
    if (index < 0 || index >= (int)m_Items.size()) return;
    if (m_Items.size() <= 1) return;
    m_Items.erase(m_Items.begin() + index);
    if (m_SelectedIndex >= (int)m_Items.size())
        m_SelectedIndex = (int)m_Items.size() - 1;
    if (!m_Items.empty()) {
        m_Items[m_SelectedIndex]->isSelected = true;
        m_SelectedGraph = m_Items[m_SelectedIndex].get();
    }
}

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

void LogicGraphEditor::SaveCurrentToItem()
{
    if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)m_Items.size()) {
        auto& graph = m_Items[m_SelectedIndex];
        graph->editorYaml = GetGraphYaml();
        graph->LoadGraphData(graph->editorYaml);
    }
}

void LogicGraphEditor::LoadItemToCurrent()
{
    if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)m_Items.size()) {
        auto& graph = m_Items[m_SelectedIndex];
        m_SelectedGraph = graph.get();
        if (m_StoredSendActionCb) m_SelectedGraph->SetSendActionCb(m_StoredSendActionCb);
        if (m_StoredUiActionCb) m_SelectedGraph->SetUiActionCb(m_StoredUiActionCb);
        // mode name   YAML   （GetGraphYaml    ）
        LoadGraphYaml(graph->editorYaml);
    }
}

// ==========================================================================
// Constructor / Destructor
// ==========================================================================
LogicGraphEditor::LogicGraphEditor()
{
    ed::SetCurrentEditor(m_Canvas.Context());
    AddItem();
    m_Items[0]->isSelected = true;
    m_SelectedGraph = m_Items[0].get();
    ed::SetCurrentEditor(nullptr);  // clear global context — DrawContent sets it on open
}

LogicGraphEditor::~LogicGraphEditor()
{
}

bool LogicGraphEditor::LoadGraphYaml(LogicGraph& ng, const std::string& yaml)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    // 用 LoadGraphYaml（含 ed:: 坐标）；LoadGraphData 是 data-only，会丢掉 pos_x/pos_y
    const bool ok = ng.LoadGraphYaml(yaml);
    ed::SetCurrentEditor(prev);
    return ok;
}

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
        ed::EditorContext* prev = ed::GetCurrentEditor();
        ed::SetCurrentEditor(m_Canvas.Context());
        ed::SetNodePosition(node.ID, pos);
        ed::SetCurrentEditor(prev);
        };

    if (m_CommandSink)
        m_CommandSink(std::make_unique<LambdaCommand>(undo, redo));
}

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
ImVec2 LogicGraphEditor::ScreenToCanvas(ImVec2 p)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    const ImVec2 out = ed::ScreenToCanvas(p);
    ed::SetCurrentEditor(prev);
    return out;
}
void LogicGraphEditor::SetNodePosition(LogicGraph& ng, int id, ImVec2 pos)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    if (ng.FindNode(ed::NodeId(id)))
        ed::SetNodePosition(ed::NodeId(id), pos);
    ed::SetCurrentEditor(prev);
}

std::string LogicGraphEditor::GraphYamlSafe(LogicGraph& ng)
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    std::string y = ng.GetGraphYaml();
    ed::SetCurrentEditor(prev);
    return y;
}


void LogicGraphEditor::SetSendActionCb(std::function<void(int, bool, bool)> cb)
{
    m_StoredSendActionCb = cb;
    if (m_SelectedGraph) m_SelectedGraph->SetSendActionCb(cb);
    for (auto& g : m_Items)
        if (g) g->SetSendActionCb(cb);
}

void LogicGraphEditor::SetUiActionCb(std::function<void(int)> cb)
{
    m_StoredUiActionCb = cb;
    if (m_SelectedGraph) m_SelectedGraph->SetUiActionCb(cb);
    for (auto& g : m_Items)
        if (g) g->SetUiActionCb(cb);
}

std::vector<LogicGraph> LogicGraphEditor::GetAllItems() const
{
    // Save current changes to the active item before snapshotting
    if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)m_Items.size()) {
        auto& graph = const_cast<LogicGraphEditor*>(this)->m_Items[m_SelectedIndex];
        graph->editorYaml = const_cast<LogicGraphEditor*>(this)->GetGraphYaml();
        graph->LoadGraphData(graph->editorYaml);
    }
    // Deep-clone all items
    std::vector<LogicGraph> snap;
    for (const auto& g : m_Items) {
        LogicGraph clone;
        clone.id = g->id;
        clone.isSelected = g->isSelected;
        strncpy_s(clone.name, g->name, sizeof(clone.name) - 1);
        clone.editorYaml = g->editorYaml;
        // Clone graph internals via YAML round-trip
        std::string yamlData = g->GetGraphDataYaml();
        if (!yamlData.empty()) clone.LoadGraphData(yamlData);
        snap.push_back(std::move(clone));
    }
    return snap;
}

void LogicGraphEditor::LoadItems(const std::vector<LogicGraph>& items)
{
    auto kvSnapshot = m_SelectedGraph ? m_SelectedGraph->GetKeyValuesSnapshot() : std::map<std::string, float>{};
    int oldSelectedIdx = m_SelectedIndex;
    m_Items.clear();
    m_SelectedGraph = nullptr;  // prevent dangling pointer during item reconstruction
    for (const auto& src : items) {
        auto graph = std::make_unique<LogicGraph>();
        graph->id = src.id;
        graph->isSelected = src.isSelected;
        strncpy_s(graph->name, src.name, sizeof(graph->name) - 1);
        graph->editorYaml = src.editorYaml;
        // Restore graph internals from YAML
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
    //     key values
    if (m_SelectedGraph) m_SelectedGraph->SetKeyValues(kvSnapshot);
}

void LogicGraphEditor::ResetToDefault()
{
    m_Items.clear();
    m_SelectedGraph = nullptr;  // prevent dangling pointer
    m_SelectedIndex = 0;
    AddItem();
    if (!m_Items.empty()) {
        m_Items[0]->isSelected = true;
        LoadItemToCurrent();
    }
}

// ==========================================================================
std::string LogicGraphEditor::GetGraphYaml() const
{
    ed::SetCurrentEditor(m_Canvas.Context());
    return m_SelectedGraph->GetGraphYaml();
}

std::string LogicGraphEditor::GetGraphYamlForIndex(int idx)
{
    if (idx < 0 || idx >= (int)m_Items.size()) return {};
    if (idx == m_SelectedIndex) {
        const_cast<LogicGraphEditor*>(this)->SaveCurrentToItem();
    }
    return m_Items[idx]->GetGraphDataYaml();
}

std::string LogicGraphEditor::GetGraphDataYamlForIndex(int idx)
{
    if (idx < 0 || idx >= (int)m_Items.size()) return {};
    //
    if (idx == m_SelectedIndex && m_SelectedGraph)
        return m_SelectedGraph->GetGraphDataYaml();
    return m_Items[idx]->GetGraphDataYaml();
}

bool LogicGraphEditor::LoadGraphYaml(const std::string& yamlStr)
{
    if (yamlStr.empty()) return false;
    ed::SetCurrentEditor(m_Canvas.Context());
    return m_SelectedGraph->LoadGraphYaml(yamlStr);
}

// ==========================================================================
std::string LogicGraphEditor::ClipboardCopySelected()
{
    if (m_SelectedIndex < 0 || m_SelectedIndex >= (int)m_Items.size()) return {};
    SaveCurrentToItem(); // flush editor changes to item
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
    catch (...) {}
}

// ==========================================================================
//  INodeCanvasModel —— 画布契约（原在 editor/LogicEditor 面板里，现上移到编辑器）
// ==========================================================================
std::string LogicGraphEditor::CaptureState() const
{
    LogicGraph* g = m_SelectedGraph;
    return g ? const_cast<LogicGraphEditor*>(this)->GraphYamlSafe(*g) : std::string();
}

void LogicGraphEditor::RestoreState(const std::string& state)
{
    LogicGraph* g = m_SelectedGraph;
    if (!g)
        return;
    LoadGraphYaml(*g, state);
    if (m_OnStateRestored)
        m_OnStateRestored(state);
}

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
    g->m_Links.emplace_back(g->GetNextId(), src->Outputs[fromPin].ID, dst->Inputs[toPin].ID);
}

// ==========================================================================
//  NodeGraphEditor 钩子
// ==========================================================================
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
// ==========================================================================
//  统一剪贴板（与 video 同一套基类流程）
// ==========================================================================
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

void LogicGraphEditor::CutSelection()
{
    LogicGraph* ng = m_SelectedGraph;
    if (!ng)
        return;
    ng->m_Nodes.erase(std::remove_if(ng->m_Nodes.begin(), ng->m_Nodes.end(),
        [&](const EditorNode& n) { return ed::IsNodeSelected(n.ID); }), ng->m_Nodes.end());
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

bool LogicGraphEditor::PasteSelection(const std::string& text)
{
    if (!m_SelectedGraph || text.empty())
        return false;
    const bool ok = nodecanvas::PasteFromText(*this, m_Canvas, "logic", text);
    if (ok)
        m_SelectedGraph->RebuildAllNodes();
    return ok;
}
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
