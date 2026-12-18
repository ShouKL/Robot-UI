#pragma once
// ==========================================================================
// LogicGraph.h — 节点图数据与求值
// --------------------------------------------------------------------------
// LogicGraph — pure data model + evaluation for the node graph.
// No UI dependencies (no ImGui drawing, no ed:: API calls in interface).
// Used by both NodeEditor (visual editing) and RobotStatus (runtime execution).
// Depends on NodeLibrary for PinType, EditorPin, NodeType, EditorNode.
// ==========================================================================
#include "..\core\Core.h"
#include "NodeLibrary.h"
#include "GraphProtocolTypes.h"
#include "..\model\Input.h"
#include "..\model\Protocol.h"
// ---- 编辑器视图：图编辑器需要的数据，由面板在打开文件时填充 ----
// （不依赖任何运行时 manager 实例）
struct CommView
{
    std::string                    name;
    std::string                    file;   // .protocol 相对路径（显示时取 stem）
    std::string                    rbtPath; // 工作区 .rbt 绝对路径
    int                            protocolIndex = -1;
    std::vector<ProtocolSendConfig> sends;
    std::vector<proto::Frame>       rxFrames;
};
enum class UiActionId : int
{
    Explorer = 1, Extensions, RobotStatus, Windows, Terminal, MonitorWallPanel,
    Yaml, Fullscreen, ResetLayout, NextCamera, Simulate, Flow, ConnectAll,
    EmergencyStop, Save
};
struct ShortcutView
{
    int id = 0;                 // 稳定动作 ID（不是数组下标）
    std::string label;
    std::string hint;
    std::string category;
};
// 旧组件管理器已删除：图只依赖协议字段类型
class LogicGraphEditor;  // forward decl — 编辑器负责全部绘制
// ==========================================================================
// EditorLink — a connection between two pins
// ==========================================================================
struct EditorLink
{
    ax::NodeEditor::LinkId  ID;
    ax::NodeEditor::PinId   StartPinID;
    ax::NodeEditor::PinId   EndPinID;
    ImColor                 Color = ImColor(255, 255, 255);
    EditorLink(ax::NodeEditor::LinkId id,
        ax::NodeEditor::PinId start, ax::NodeEditor::PinId end)
        : ID(id), StartPinID(start), EndPinID(end) {
    }
};
// ==========================================================================
// OutputTargetInfo — describes a protocol send field as an output target
// ==========================================================================
struct OutputTargetInfo {
    std::string name;         // display name (e.g., "MyComm > Motor Left > Target Speed")
    std::string field_path;   // e.g., "brushlessmotor.0.target_speed"
    DataEncoding encoding = DataEncoding::Float32;
    int  comm_index = 0;      // which RobotComm (index into m_CommRefs) this target belongs to
};
// ==========================================================================
// KeyNameList
// ==========================================================================
using KeyNameList = std::vector<std::string>;
// ==========================================================================
// GlobalVar — a typed, ID-stable graph variable (persisted with the graph)
// ==========================================================================
struct GlobalVar {
    int      id = 0;
    std::string name;
    float    value = 0.0f;
    PinType  type = PinType::Float;
    bool     visible = false;  // show in RobotStatus panel
    std::vector<std::string> enumLabels;  // Enum type labels (label[i] ↔ value i)
};
// ==========================================================================
// LogicGraph —    +   （    ，  LogicGraphEditor   ）
//    GraphItem    LogicGraph
// ==========================================================================
class LogicGraph
{
public:
    // ----    （从 GraphItem 合并）----
    int  id = 0;
    bool isSelected = false;
    char name[64] = "Default";
    std::string editorYaml;  // cached full YAML (with positions) for editor restore
    LogicGraph();
    ~LogicGraph();
    // Explicit copy (skip mutex/atomic, copy config data only)
    LogicGraph(const LogicGraph& other);
    LogicGraph& operator=(const LogicGraph& other);
    // Explicit move (mutex/atomic default-constructed, data copied)
    LogicGraph(LogicGraph&& other) noexcept;
    LogicGraph& operator=(LogicGraph&& other) noexcept;
    // ---- Node/Link data (public for direct iteration by editor) ----
    std::vector<EditorNode>  m_Nodes;
    std::vector<EditorLink>  m_Links;
    // 从文件读到的节点坐标：等节点被画过一次（BeginNode）后再应用。
    // 直接在 load 时调 ed::SetNodePosition 会被丢掉（节点还不存在/上下文不对），
    // 结果所有节点叠在原点。
    struct PendingPos { int nodeId; float x; float y; };
    std::vector<PendingPos>  m_PendingPos;
    // ---- Spawn factory (delegates to NodeLibrary::CreateEditorNodeByType) ----
    EditorNode* SpawnNode(NodeType type);
    void BuildNode(EditorNode* node);
    void RebuildAllNodes();
    // ---- Lookup ----
    EditorNode* FindNode(ax::NodeEditor::NodeId id);
    EditorPin* FindPin(ax::NodeEditor::PinId id);
    bool        IsPinLinked(ax::NodeEditor::PinId id) const;
    // ---- ID generation ----
    int  GetNextId() { return m_NextId++; }
    void ResetIDs() { m_NextId = 1; }
    // ---- Clear ----
    void Clear();
    void Clear_NoLock();
    // ---- View navigation ----
    void NavigateToOrigin();
    void RequestNavigate() { m_NavigateFrame = 1; }
    // ---- Dependency injection (pulls data from managers directly) ----
    // ---- Send action callback (ShortcutTrigger → RobotStatus) ----
    // Called on rising edge: (sendFlatIndex, enable, oneShot)
    void SetSendActionCb(std::function<void(int, bool, bool)> cb) { m_SendActionCb = std::move(cb); }
    void SetUiActionCb(std::function<void(int)> cb) { m_UiActionCb = std::move(cb); }
    // ---- Comm 配置管理（CommView 由 .protocol 帧构建，见 LogicEditor） ----
    // m_CommRefs 存储 m_Comms 中的索引列表
    // CustomOutput 节点的 CommIndex 引用 m_CommRefs 的下标
    const std::vector<int>& GetCommRefs() const { return m_CommRefs; }
    int GetNodeCount() const { return (int)m_Nodes.size(); }
    int  GetCommRef(int graphCommIdx) const;  // graphCommIdx → m_Comms 索引
    int  GetCommRefCount() const { return (int)m_CommRefs.size(); }
    void AddCommRef(int robotCommMgrIdx);
    void RemoveCommRef(int graphCommIdx);
    void SetCommRefs(const std::vector<int>& refs) { m_CommRefs = refs; }
    // ---- 编辑器视图：由面板在打开文件时填充（不再依赖运行时 manager） ----
    void SetPadKeys(const std::vector<std::string>& keys, const std::set<std::string>& analog)
    {
        m_AvailableKeys.clear();
        m_AnalogKeys.clear();
        for (const auto& k : keys)
        {
            m_AvailableKeys.push_back(k);
            if (analog.count(k)) m_AnalogKeys.insert(k);
        }
    }
    void SetComms(std::vector<CommView> comms);
    void ResolveShortcutBindings();
    void SetShortcutActions(std::vector<ShortcutView> acts) { m_ShortcutActions = std::move(acts); }
    // ---- External data feeding (runtime values from gamepad thread) ----
    void SetCurrentModePair(const std::string& robotMode, const std::string& inputMode);
    // ---- UI layout ----
    float GetLeftSideWidth()  const { return m_LeftSideWidth; }
    float GetRightSideWidth() const { return m_RightSideWidth; }
    void  SetLeftSideWidth(float w) { m_LeftSideWidth = w; }
    void  SetRightSideWidth(float w) { m_RightSideWidth = w; }
    // ---- Graph Map: RobotMode × InputMode → node graph ----
    const std::map<std::string, std::string>& GetGraphMap() const { return m_GraphMap; }
    void SetGraphMap(const std::map<std::string, std::string>& map) { m_GraphMap = map; }
    void SaveGraphToMap();
    // Switch active graph by mode pair (loads from map or clears)
    void SwitchGraph(const std::string& robotMode, const std::string& inputMode);
    void SwitchRobotMode(const std::string& newRobotMode, const std::string& curInputMode);
    void SwitchInputMode(const std::string& curRobotMode, const std::string& newInputMode);
    // ---- Serialization ----
    // Get graph as YAML (data only, no ed:: position API)
    std::string GetGraphDataYaml() const;
    // Load graph from YAML (data only, no ed:: API — for headless evaluator)
    bool        LoadGraphData(const std::string& yamlStr);
    // Get/set graph YAML with ed:: node positions (requires active editor context)
    std::string GetGraphYaml() const;
    bool        LoadGraphYaml(const std::string& yamlStr);
    // Deep-clone via data YAML round-trip (no ed:: positions)
    std::unique_ptr<LogicGraph> Clone() const;
    // ---- Evaluation ----
    // Compute output map from keyValues（Evaluate 的内部实现，无锁版本）.
    std::map<std::string, float> EvaluateCompute(const std::map<std::string, float>& keyValues);
    // Thread-safe evaluation (acquires unique_lock — serializes concurrent evals)
    std::map<std::string, float> Evaluate(const std::map<std::string, float>& keyValues);
    // Evaluate and update node display fields (InputA, InputB, Value) — UI thread only
    void EvaluateForDisplay(const std::map<std::string, float>& keyValues);
    // ---- Thread-safe key value snapshot ----
    void SetKeyValues(const std::map<std::string, float>& kv);
    std::map<std::string, float> GetKeyValuesSnapshot() const;
    // 输入定义变化后清掉已经不存在于当前 input 集合的旧 key
    void PruneKeyValues(const std::set<std::string>& allowed);
    // ---- Last evaluation outputs snapshot (for shared memory / external tools) ----
    std::map<std::string, float> GetLastOutputsSnapshot() const {
        std::shared_lock<std::shared_mutex> lock(m_EvalMutex);
        return m_LastOutputs;
    }
    // ---- Node creation (editor-side) ----
    void AddNode(NodeType type);
    bool AddNodeAt(NodeType type, const ImVec2& pos, bool fromScreen);
    // ---- Suppress external actions during editing (prevents crash from
    //      ShortcutTrigger -> RobotStatus callback during editor render) ----
    void SetSuppressActions(bool v) { m_SuppressActions = v; }
    bool IsSuppressedActions() const { return m_SuppressActions; }
    void SetSuppressSendActions(bool v) { m_SuppressSendActions = v; }
    bool IsSuppressSendActions() const { return m_SuppressSendActions; }
    bool HasUiShortcutActions() const;
    bool ConsumeKeyValuesChanged();
    // ---- Run control (play/stop evaluation) ----
    bool IsRunning() const { return m_IsRunning; }
    void SetRunning(bool r) { m_IsRunning = r; }
    void ToggleRunning() { m_IsRunning = !m_IsRunning; if (m_IsRunning) { auto now = std::chrono::steady_clock::now(); m_LastEvalTimeNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count(), std::memory_order_relaxed); } }
    // ---- Active mode names (for graph map key) ----
    const std::string& GetActiveRobotModeName()   const { return m_ActiveRobotModeName; }
    void SetActiveRobotModeName(const std::string& n) { m_ActiveRobotModeName = n; }
    // ---- Global variables (persisted with graph) ----
    int  FindGlobalIndex(int id) const;
    int  FindGlobalByName(const std::string& name) const;
    void AddGlobal(const std::string& name, float val, PinType type = PinType::Float);
    void RemoveGlobal(int id);
    int  GlobalCount() const;
    float GetGlobal(int idx) const;
    void  SetGlobal(int idx, float v);
    PinType GetGlobalType(int idx) const;
    void    SetGlobalType(int idx, PinType t);
    const std::vector<GlobalVar>& GetGlobals() const { return m_GlobalVars; }
    // ---- Thread-safe mutex access (private — only LogicGraphEditor may lock directly) ----
private:
    friend class LogicGraphEditor;
    std::shared_mutex& GetEvalMutex() const { return m_EvalMutex; }
    int                      m_NextId = 1;
    int                      m_NavigateFrame = 0;
    mutable std::shared_mutex m_EvalMutex;
    mutable std::mutex        m_KvMutex;
    // Atomic for thread-safe time tracking across concurrent evals
    mutable std::atomic<int64_t> m_LastEvalTimeNs{ 0 };
    std::map<std::string, float>       m_LastKeyValues;
    std::map<std::string, float>       m_LastOutputs;
    std::map<std::string, std::string> m_GraphMap;
    std::string                        m_ActiveRobotModeName;
    std::string                        m_ActiveInputModeName;   // 旧"一文件多图"序列化键（运行时不再用于匹配）
    // ---- Editor UI data ----
    bool m_IsRunning = false;
    bool m_SuppressActions = false;
    bool m_SuppressSendActions = false;
    bool m_KeyValuesChanged = false;
    int  m_RightTab = 0;              // 右侧页签: 0 Shortcut / 1 Output / 2 Variables
    int  m_LeftTab = 0;               // 左侧页签: 0 Input / 1 RX Frames
    int  m_SelectedGlobalIdx = -1;    // Variables 页签选中的变量
    ax::NodeEditor::NodeId m_ActiveKeySourceId = 0;
    ax::NodeEditor::NodeId m_ActiveRxSourceId = 0;
    ax::NodeEditor::NodeId m_ActiveOutputId = 0;
    ax::NodeEditor::NodeId m_ActiveTriggerId = 0;  // ShortcutTrigger
    ax::NodeEditor::PinId  m_LinkSourcePin = 0;   // pending link source (click-to-connect)
    ImVec2                 m_LinkSourceMouse = ImVec2(0, 0);
    std::function<void(int, bool, bool)> m_SendActionCb;  // (sendFlatIndex, enable, oneShot)
    std::function<void(int)> m_UiActionCb;                // (uiActionIndex)
    std::vector<int> m_CommRefs;  // indices into m_Comms
    // ---- 编辑器视图（面板填充；运行时 manager 不再参与绘制） ----
    std::vector<CommView>     m_Comms;
    std::vector<ShortcutView> m_ShortcutActions;
    // ---- Cached per-frame data from managers (populated in Draw) ----
    KeyNameList                        m_AvailableKeys;
    std::vector<OutputTargetInfo>      m_OutputTargets;
    std::map<std::string, double>      m_FieldValues;
    std::set<std::string>              m_AnalogKeys;
    std::vector<GlobalVar>   m_GlobalVars;
    std::vector<float>       m_GlobalTempVals;  // temporary float array for evaluation
    float m_LeftSideWidth = 200.0f;
    float m_RightSideWidth = 240.0f;
    ax::NodeEditor::NodeId m_ActiveGlobalReadId = 0;
    int m_RenamingGlobalIdx = -1;
    int m_LastRenamingIdx = -2;
    int m_EditingEnumIdx = -1;  // global var index being enum-label-edited
};
// ==========================================================================
// Free functions (stay in LogicGraph — depend on GraphProtocolTypes.h)
// ==========================================================================
