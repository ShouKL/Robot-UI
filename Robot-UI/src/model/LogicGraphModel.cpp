// ============================================================================
// File   : Robot-UI/src/model/LogicGraphModel.cpp
// Module : Model / LogicGraph
// Brief  : 实现 LogicGraph 拓扑求值、多模式切换、全局变量及 YAML 读写
// Details:
//   - 通过 TopoSortNodes 与 EvaluateCore 按拓扑序调用 ComputeNodeOutput 求值
//   - 实现 SaveGraphToMap、SwitchGraph 及受 m_EvalMutex/m_KvMutex 保护的状态同步
//   - 提供 SanitizeIds_NoLock、全局变量管理、AddNodeAt 与 YAML 读写实现
// ============================================================================
#include "model/LogicGraphModel.h"
#include <cstdio>
#include "platform/RecentFileService.h"
#include <queue>
#include <set>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <chrono>
namespace ed = ax::NodeEditor;

// ----------------------------------------------------------------------------
// 内部计时与图求值辅助函数
// ----------------------------------------------------------------------------
// 基于原子时间戳计算两次图求值之间的时间增量
static float GetEvalDeltaTime(std::atomic<int64_t>& lastTimeNs)
{
    auto now = std::chrono::steady_clock::now();
    int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
        now.time_since_epoch()).count();
    // 以 relaxed 内存序原子交换时间戳以计算时间差
    int64_t prevNs = lastTimeNs.exchange(nowNs, std::memory_order_relaxed);
    if (prevNs == 0) return 0.0f;
    float dt = (float)(nowNs - prevNs) * 1e-9f;
    // 超过 1 秒的异常间隔归零以防恢复运行后状态跳变
    if (dt > 1.0f) dt = 0.0f;
    return dt;
}
LogicGraph::LogicGraph() {}
LogicGraph::~LogicGraph() {}

// ----------------------------------------------------------------------------
// LogicGraph 构造与拷贝控制
// ----------------------------------------------------------------------------
// 拷贝逻辑图全部成员并重建引脚所属节点指针
LogicGraph::LogicGraph(const LogicGraph& other)
{
    id = other.id;
    isSelected = other.isSelected;
    strncpy_s(name, other.name, sizeof(name) - 1);
    editorYaml = other.editorYaml;
    m_Nodes = other.m_Nodes;
    m_Links = other.m_Links;
    // 节点容器复制后必须刷新引脚对新节点对象的反向指针
    RebuildAllNodes();
    m_NextNodeId = other.m_NextNodeId;
    m_NextPinId  = other.m_NextPinId;
    m_NextLinkId = other.m_NextLinkId;
    m_NavigateFrame = other.m_NavigateFrame;
    m_LastKeyValues = other.m_LastKeyValues;
    m_LastOutputs = other.m_LastOutputs;
    m_GraphMap = other.m_GraphMap;
    m_ActiveRobotModeName = other.m_ActiveRobotModeName;
    m_ActiveInputModeName = other.m_ActiveInputModeName;
    m_IsRunning = other.m_IsRunning;
    m_ActiveKeySourceId = other.m_ActiveKeySourceId;
    m_ActiveRxSourceId = other.m_ActiveRxSourceId;
    m_ActiveOutputId = other.m_ActiveOutputId;
    m_ActiveTriggerId = other.m_ActiveTriggerId;
    m_LinkSourcePin = other.m_LinkSourcePin;
    m_LinkSourceMouse = other.m_LinkSourceMouse;
    m_SendActionCb = other.m_SendActionCb;
    m_CommRefs = other.m_CommRefs;
    m_AvailableKeys = other.m_AvailableKeys;
    m_OutputTargets = other.m_OutputTargets;
    m_FieldValues = other.m_FieldValues;
    m_AnalogKeys = other.m_AnalogKeys;
    m_GlobalVars = other.m_GlobalVars;
    m_GlobalTempVals = other.m_GlobalTempVals;
    m_LeftSideWidth = other.m_LeftSideWidth;
    m_RightSideWidth = other.m_RightSideWidth;
    m_ActiveGlobalReadId = other.m_ActiveGlobalReadId;
    m_RenamingGlobalIdx = other.m_RenamingGlobalIdx;
    m_LastRenamingIdx = other.m_LastRenamingIdx;
    m_EditingEnumIdx = other.m_EditingEnumIdx;
}
// 拷贝赋值逻辑图配置、状态并重建引脚父节点指针
LogicGraph& LogicGraph::operator=(const LogicGraph& other)
{
    if (this == &other) return *this;
    id = other.id;
    isSelected = other.isSelected;
    strncpy_s(name, other.name, sizeof(name) - 1);
    editorYaml = other.editorYaml;
    m_Nodes = other.m_Nodes;
    m_Links = other.m_Links;
    RebuildAllNodes();
    m_NextNodeId = other.m_NextNodeId;
    m_NextPinId  = other.m_NextPinId;
    m_NextLinkId = other.m_NextLinkId;
    m_NavigateFrame = other.m_NavigateFrame;
    m_LastKeyValues = other.m_LastKeyValues;
    m_LastOutputs = other.m_LastOutputs;
    m_GraphMap = other.m_GraphMap;
    m_ActiveRobotModeName = other.m_ActiveRobotModeName;
    m_ActiveInputModeName = other.m_ActiveInputModeName;
    m_IsRunning = other.m_IsRunning;
    m_ActiveKeySourceId = other.m_ActiveKeySourceId;
    m_ActiveRxSourceId = other.m_ActiveRxSourceId;
    m_ActiveOutputId = other.m_ActiveOutputId;
    m_ActiveTriggerId = other.m_ActiveTriggerId;
    m_LinkSourcePin = other.m_LinkSourcePin;
    m_LinkSourceMouse = other.m_LinkSourceMouse;
    m_SendActionCb = other.m_SendActionCb;
    m_CommRefs = other.m_CommRefs;
    m_AvailableKeys = other.m_AvailableKeys;
    m_OutputTargets = other.m_OutputTargets;
    m_FieldValues = other.m_FieldValues;
    m_AnalogKeys = other.m_AnalogKeys;
    m_GlobalVars = other.m_GlobalVars;
    m_GlobalTempVals = other.m_GlobalTempVals;
    m_LeftSideWidth = other.m_LeftSideWidth;
    m_RightSideWidth = other.m_RightSideWidth;
    m_ActiveGlobalReadId = other.m_ActiveGlobalReadId;
    m_RenamingGlobalIdx = other.m_RenamingGlobalIdx;
    m_LastRenamingIdx = other.m_LastRenamingIdx;
    m_EditingEnumIdx = other.m_EditingEnumIdx;
    return *this;
}
// 移动构造先默认初始化再委托拷贝赋值迁移状态
LogicGraph::LogicGraph(LogicGraph&& other) noexcept
    : LogicGraph()
{
    *this = static_cast<const LogicGraph&>(other);
}
// 移动赋值直接转发至拷贝赋值运算符处理成员转移
LogicGraph& LogicGraph::operator=(LogicGraph&& other) noexcept
{
    if (this == &other) return *this;
    return operator=(static_cast<const LogicGraph&>(other));
}

// ----------------------------------------------------------------------------
// 节点构建与拓扑辅助方法
// ----------------------------------------------------------------------------
// 绑定单个节点所有输入输出引脚的所属节点指针
void LogicGraph::BuildNode(EditorNode* node)
{
    for (auto& pin : node->Inputs)
        pin.Node = node;
    for (auto& pin : node->Outputs)
        pin.Node = node;
}
// 遍历全部节点并重新绑定所有引脚的所属节点指针
void LogicGraph::RebuildAllNodes()
{
    for (auto& node : m_Nodes)
        BuildNode(&node);
}
// 按指定类型生成节点并为其及引脚分配唯一 ID
EditorNode* LogicGraph::SpawnNode(NodeType type)
{
    EditorNode node = CreateEditorNodeByType(type, []() { return 0; });
    node.ID = ax::NodeEditor::NodeId(AllocNodeId());
    for (auto& p : node.Inputs)  p.ID = ax::NodeEditor::PinId(AllocPinId());
    for (auto& p : node.Outputs) p.ID = ax::NodeEditor::PinId(AllocPinId());
    const size_t prevCap = m_Nodes.capacity();
    m_Nodes.emplace_back(std::move(node));
    // 仅在容器扩容导致地址失效时全量重建引脚指针，否则只绑定新节点
    if (m_Nodes.capacity() != prevCap)
        RebuildAllNodes();
    else
        BuildNode(&m_Nodes.back());
    return &m_Nodes.back();
}

// ----------------------------------------------------------------------------
// ID 校验修复与图清空
// ----------------------------------------------------------------------------
// 在无锁前提下检查并修复越界或重复的节点、引脚及连线 ID
void LogicGraph::SanitizeIds_NoLock()
{
    std::unordered_set<int> usedNodes;
    std::unordered_set<int> usedPins;
    std::unordered_set<int> usedLinks;
    std::unordered_map<int, int> pinRemap;
    int repaired = 0;

    for (auto& n : m_Nodes)
    {
        int nid = (int)n.ID.Get();
        // 节点、引脚与连线 ID 分属互不重叠区间以防标识冲突
        if (nid <= 0 || nid >= kPinIdBase || !usedNodes.insert(nid).second)
        {
            const int oldId = nid;
            do { nid = AllocNodeId(); } while (nid >= kPinIdBase || !usedNodes.insert(nid).second);
            n.ID = ax::NodeEditor::NodeId(nid);
            // 同步修正待定位节点队列中引用的旧节点 ID
            for (auto& pp : m_PendingPos)
                if (pp.nodeId == oldId) pp.nodeId = nid;
            ++repaired;
        }
        if (nid >= m_NextNodeId) m_NextNodeId = nid + 1;

        auto fixPin = [&](EditorPin& pin) {
            int pid = (int)pin.ID.Get();
            if (pid < kPinIdBase || pid >= kLinkIdBase || !usedPins.insert(pid).second)
            {
                const int oldPid = pid;
                do { pid = AllocPinId(); } while (pid >= kLinkIdBase || !usedPins.insert(pid).second);
                pin.ID = ax::NodeEditor::PinId(pid);
                if (oldPid != 0) pinRemap[oldPid] = pid;
                ++repaired;
            }
            if (pid >= m_NextPinId) m_NextPinId = pid + 1;
        };
        for (auto& pin : n.Inputs)  fixPin(pin);
        for (auto& pin : n.Outputs) fixPin(pin);
    }

    for (auto& l : m_Links)
    {
        // 依据引脚重映射表更新所有连线的起止端点 ID
        if (auto it = pinRemap.find((int)l.StartPinID.Get()); it != pinRemap.end())
            l.StartPinID = ax::NodeEditor::PinId(it->second);
        if (auto it = pinRemap.find((int)l.EndPinID.Get()); it != pinRemap.end())
            l.EndPinID = ax::NodeEditor::PinId(it->second);

        int lid = (int)l.ID.Get();
        if (lid < kLinkIdBase || !usedLinks.insert(lid).second)
        {
            do { lid = AllocLinkId(); } while (!usedLinks.insert(lid).second);
            l.ID = ax::NodeEditor::LinkId(lid);
            ++repaired;
        }
        if (lid >= m_NextLinkId) m_NextLinkId = lid + 1;
    }

    if (repaired > 0)
        WL_WARN_TAG("GRAPH", "SanitizeIds repaired {} invalid/colliding object ID(s)", repaired);
}
// 无锁清空节点、连线与缓存输出并重置 ID 计数器
void LogicGraph::Clear_NoLock()
{
    m_Nodes.clear();
    m_Links.clear();
    m_LastOutputs.clear();
    ResetIDs();
}
// 获取独占写锁后清空逻辑图、全局变量与通信引用
void LogicGraph::Clear()
{
    // 持独占写锁以阻塞并发图求值线程安全清空状态
    std::unique_lock<std::shared_mutex> lock(m_EvalMutex);
    Clear_NoLock();
    m_GlobalVars.clear();
    m_GlobalTempVals.clear();
    m_CommRefs.clear();
}

// ----------------------------------------------------------------------------
// 通信引用与全局变量管理
// ----------------------------------------------------------------------------
int LogicGraph::GetCommRef(int graphCommIdx) const
{
    if (graphCommIdx >= 0 && graphCommIdx < (int)m_CommRefs.size())
        return m_CommRefs[graphCommIdx];
    return 0;
}
void LogicGraph::AddCommRef(int robotCommMgrIdx)
{
    m_CommRefs.push_back(robotCommMgrIdx);
}
void LogicGraph::RemoveCommRef(int graphCommIdx)
{
    if (graphCommIdx >= 0 && graphCommIdx < (int)m_CommRefs.size())
        m_CommRefs.erase(m_CommRefs.begin() + graphCommIdx);
}
int LogicGraph::FindGlobalIndex(int id) const
{
    for (size_t i = 0; i < m_GlobalVars.size(); ++i)
        if (m_GlobalVars[i].id == id) return (int)i;
    return -1;
}
int LogicGraph::FindGlobalByName(const std::string& name) const
{
    for (size_t i = 0; i < m_GlobalVars.size(); ++i)
        if (m_GlobalVars[i].name == name) return (int)i;
    return -1;
}
// 分配递增唯一 ID 并添加新的全局变量条目
void LogicGraph::AddGlobal(const std::string& name, float val, PinType type)
{
    int nextId = 0;
    for (const auto& gv : m_GlobalVars)
        if (gv.id >= nextId) nextId = gv.id + 1;
    GlobalVar gv;
    gv.id = nextId;
    gv.name = name;
    gv.value = val;
    gv.type = type;
    m_GlobalVars.push_back(gv);
}
// 按变量 ID 查找并移除对应的全局变量
void LogicGraph::RemoveGlobal(int id)
{
    int idx = FindGlobalIndex(id);
    if (idx >= 0)
        m_GlobalVars.erase(m_GlobalVars.begin() + idx);
}
int LogicGraph::GlobalCount() const { return (int)m_GlobalVars.size(); }
float LogicGraph::GetGlobal(int idx) const { return (idx >= 0 && idx < (int)m_GlobalVars.size()) ? m_GlobalVars[idx].value : 0.0f; }
void LogicGraph::SetGlobal(int idx, float v) { if (idx >= 0 && idx < (int)m_GlobalVars.size()) m_GlobalVars[idx].value = v; }
PinType LogicGraph::GetGlobalType(int idx) const { return (idx >= 0 && idx < (int)m_GlobalVars.size()) ? m_GlobalVars[idx].type : PinType::Float; }
void    LogicGraph::SetGlobalType(int idx, PinType t) { if (idx >= 0 && idx < (int)m_GlobalVars.size()) m_GlobalVars[idx].type = t; }

// ----------------------------------------------------------------------------
// 视口导航与图元查找
// ----------------------------------------------------------------------------
// 存在节点时将编辑器视图缩放平移至全部内容范围
void LogicGraph::NavigateToOrigin()
{
    if (!m_Nodes.empty())
        ed::NavigateToContent(0.0f);
}
// 按 NodeId 在节点列表中线性查找目标节点
EditorNode* LogicGraph::FindNode(ax::NodeEditor::NodeId id)
{
    for (auto& node : m_Nodes)
        if (node.ID == id)
            return &node;
    return nullptr;
}
// 遍历所有节点的输入输出引脚以按 PinId 查找引脚
EditorPin* LogicGraph::FindPin(ax::NodeEditor::PinId id)
{
    if (!id) return nullptr;
    for (auto& node : m_Nodes)
    {
        for (auto& pin : node.Inputs)
            if (pin.ID == id) return &pin;
        for (auto& pin : node.Outputs)
            if (pin.ID == id) return &pin;
    }
    return nullptr;
}
// 检查指定引脚是否关联任意输入或输出连线
bool LogicGraph::IsPinLinked(ax::NodeEditor::PinId id) const
{
    if (!id) return false;
    for (auto& link : m_Links)
        if (link.StartPinID == id || link.EndPinID == id)
            return true;
    return false;
}

// ----------------------------------------------------------------------------
// 多模式逻辑图映射与切换
// ----------------------------------------------------------------------------
// 组合机器人模式与输入模式名称生成图映射键
static std::string MakeGraphKey(const std::string& robotMode, const std::string& inputMode)
{
    return robotMode + "|" + inputMode;
}
// 将当前活动模式对应的逻辑图序列化为 YAML 并缓存
void LogicGraph::SaveGraphToMap()
{
    if (m_ActiveRobotModeName.empty()) return;
    std::string key = MakeGraphKey(m_ActiveRobotModeName, m_ActiveInputModeName);
    m_GraphMap[key] = GetGraphDataYaml();
}
// 切换至目标模式组合的逻辑图同时保留全局变量表
void LogicGraph::SwitchGraph(const std::string& robotMode, const std::string& inputMode)
{
    m_ActiveRobotModeName = robotMode;
    m_ActiveInputModeName = inputMode;
    std::string key = MakeGraphKey(robotMode, inputMode);
    auto it = m_GraphMap.find(key);
    // 暂存并在加载或清空后恢复全局变量以实现跨模式共享
    auto savedVars = std::move(m_GlobalVars);
    if (it != m_GraphMap.end()) {
        LoadGraphData(it->second);
    }
    else {
        Clear();
    }
    m_GlobalVars = std::move(savedVars);
}
// 设置当前活动模式组合并加载对应逻辑图
void LogicGraph::SetCurrentModePair(const std::string& robotMode, const std::string& inputMode)
{
    m_ActiveRobotModeName = robotMode;
    m_ActiveInputModeName = inputMode;
    SwitchGraph(robotMode, inputMode);
}
void LogicGraph::SwitchRobotMode(const std::string& newRobotMode, const std::string& curInputMode)
{
    SwitchGraph(newRobotMode, curInputMode);
}
void LogicGraph::SwitchInputMode(const std::string& curRobotMode, const std::string& newInputMode)
{
    SwitchGraph(curRobotMode, newInputMode);
}

// ----------------------------------------------------------------------------
// 通信协议绑定与实时键值同步
// ----------------------------------------------------------------------------
// 更新可用通信视图并重新解析快捷触发节点索引
void LogicGraph::SetComms(std::vector<CommView> comms)
{
    m_Comms = std::move(comms);
    ResolveShortcutBindings();
}
// 按协议与帧名解析并校准 ShortcutTrigger 节点的发送索引
void LogicGraph::ResolveShortcutBindings()
{
    auto resolve = [&](const std::string& protocol, const std::string& frame) -> int {
        int flat = 0;
        for (int ci : m_CommRefs)
        {
            if (ci < 0 || ci >= (int)m_Comms.size()) continue;
            for (const auto& sc : m_Comms[(size_t)ci].sends)
            {
                if (m_Comms[(size_t)ci].name == protocol && sc.name == frame)
                    return flat;
                ++flat;
            }
        }
        return -1;
    };
    for (auto& node : m_Nodes)
    {
        if (node.Type != NodeType::ShortcutTrigger) continue;
        if (node.ShortcutSendIndex < 0) continue;
        // 协议或帧名为空时按原扁平索引反查并回填名称以兼容旧数据
        if (node.ShortcutProtocol.empty() || node.ShortcutFrame.empty())
        {
            int flat = 0;
            for (int ci : m_CommRefs)
            {
                if (ci < 0 || ci >= (int)m_Comms.size()) continue;
                for (const auto& sc : m_Comms[(size_t)ci].sends)
                {
                    if (flat == node.ShortcutSendIndex)
                    {
                        node.ShortcutProtocol = m_Comms[(size_t)ci].name;
                        node.ShortcutFrame = sc.name;
                        break;
                    }
                    ++flat;
                }
                if (!node.ShortcutFrame.empty()) break;
            }
        }
        // 按已解析的协议名与帧名重新映射当前扁平发送索引
        node.ShortcutSendIndex = resolve(node.ShortcutProtocol, node.ShortcutFrame);
    }
}
// 加锁写入最新输入键值并在内容变更时置位变更标记
void LogicGraph::SetKeyValues(const std::map<std::string, float>& kv)
{
    std::lock_guard<std::mutex> lock(m_KvMutex);
    if (m_LastKeyValues != kv)
        m_KeyValuesChanged = true;
    m_LastKeyValues = kv;
}
// 判断图中是否存在绑定有效 UI 动作的快捷触发节点
bool LogicGraph::HasUiShortcutActions() const
{
    for (const auto& node : m_Nodes)
        if (node.Type == NodeType::ShortcutTrigger && node.ShortcutActionIndex >= 0)
            return true;
    return false;
}
// 加锁读取并清零输入键值变更标记
bool LogicGraph::ConsumeKeyValuesChanged()
{
    std::lock_guard<std::mutex> lock(m_KvMutex);
    const bool changed = m_KeyValuesChanged;
    m_KeyValuesChanged = false;
    return changed;
}
// 加锁返回当前输入键值映射表的线程安全快照
std::map<std::string, float> LogicGraph::GetKeyValuesSnapshot() const
{
    std::lock_guard<std::mutex> lock(m_KvMutex);
    return m_LastKeyValues;
}
// 按允许键名集合剔除失效键值并置位变更标记
void LogicGraph::PruneKeyValues(const std::set<std::string>& allowed)
{
    std::lock_guard<std::mutex> lock(m_KvMutex);
    for (auto it = m_LastKeyValues.begin(); it != m_LastKeyValues.end();)
    {
        if (!allowed.count(it->first))
            it = m_LastKeyValues.erase(it);
        else
            ++it;
    }
    m_KeyValuesChanged = true;
}

// ----------------------------------------------------------------------------
// 图拓扑排序与核心求值流程
// ----------------------------------------------------------------------------
// 使用基于入度的 Kahn 算法计算逻辑图节点的拓扑求值顺序
static std::vector<int> TopoSortNodes(const std::vector<EditorNode>& nodes, const std::vector<EditorLink>& links)
{
    std::unordered_map<int, std::vector<int>> adj;
    std::unordered_map<int, int> indeg;
    for (const auto& node : nodes)
        indeg[(int)node.ID.Get()] = 0;
    for (const auto& link : links)
    {
        int fromNode = -1, toNode = -1;
        for (const auto& n : nodes) {
            for (const auto& p : n.Inputs) { if (p.ID == link.EndPinID)   toNode = (int)n.ID.Get(); }
            for (const auto& p : n.Outputs) { if (p.ID == link.StartPinID) fromNode = (int)n.ID.Get(); }
        }
        // 跳过起止引脚未匹配到有效节点的悬空连线
        if (fromNode < 0 || toNode < 0) continue;
        adj[fromNode].push_back(toNode);
        indeg[toNode]++;
    }
    std::queue<int> qq;
    for (auto& [id, d] : indeg)
        if (d == 0) qq.push(id);
    std::vector<int> order;
    while (!qq.empty()) {
        int id = qq.front(); qq.pop();
        order.push_back(id);
        for (int nxt : adj[id])
            if (--indeg[nxt] == 0)
                qq.push(nxt);
    }
    return order;
}
// 按拓扑序依次计算节点输出并沿连线传播到下游输入引脚
static void EvaluateCore(
    std::vector<EditorNode>& nodes,
    const std::vector<EditorLink>& links,
    const std::map<std::string, float>& keyValues,
    float dt,
    float* globals, int globalsCount,
    std::function<void(EditorNode& node, float out, std::unordered_map<int, float>& pinVals)> onNode)
{
    auto order = TopoSortNodes(nodes, links);
    std::unordered_map<int, float> pinVals;
    for (int nid : order)
    {
        EditorNode* node = nullptr;
        for (auto& n : nodes)
            if ((int)n.ID.Get() == nid) { node = &n; break; }
        if (!node) continue;
        float out = ComputeNodeOutput(*node, keyValues, pinVals, dt, globals, globalsCount);
        // 按首个输出引脚类型对计算结果执行布尔阈值化或四舍五入
        if (!node->Outputs.empty()) {
            auto otype = node->Outputs[0].Type;
            if (otype == PinType::Bool)      out = (out >= 0.5f) ? 1.0f : 0.0f;
            else if (otype == PinType::Int)  out = std::round(out);
        }
        onNode(*node, out, pinVals);
        // 将首个输出引脚的结果广播写入所有相连下游引脚
        if (!node->Outputs.empty()) {
            int outPinId = (int)node->Outputs[0].ID.Get();
            for (const auto& link : links)
                if ((int)link.StartPinID.Get() == outPinId)
                    pinVals[(int)link.EndPinID.Get()] = out;
        }
    }
}

// ----------------------------------------------------------------------------
// 逻辑图求值与触发
// ----------------------------------------------------------------------------
// 执行逻辑图求值并将节点输出写入目标映射，同时触发快捷键动作
std::map<std::string, float> LogicGraph::EvaluateCompute(const std::map<std::string, float>& keyValues)
{
    std::map<std::string, float> outputs;
    if (m_Nodes.empty()) return outputs;
    float dt = GetEvalDeltaTime(m_LastEvalTimeNs);
    {
        // 将 m_GlobalVars 按 id 展开为连续数组供求值内核按索引读写
        int maxId = -1;
        for (const auto& gv : m_GlobalVars)
            if (gv.id > maxId) maxId = gv.id;
        m_GlobalTempVals.assign(maxId + 1, 0.0f);
        for (const auto& gv : m_GlobalVars)
            m_GlobalTempVals[gv.id] = gv.value;
    }
    EvaluateCore(m_Nodes, m_Links, keyValues, dt, m_GlobalTempVals.data(), (int)m_GlobalTempVals.size(),
        [&](EditorNode& node, float out, std::unordered_map<int, float>&  ) {
            node.Value = out;
            if (!node.OutputTarget.empty())
                outputs[node.OutputTarget] = out;
        });
    for (auto& gv : m_GlobalVars)
        if (gv.id < (int)m_GlobalTempVals.size())
            gv.value = m_GlobalTempVals[gv.id];
    for (auto& node : m_Nodes) {
        if (node.Type != NodeType::ShortcutTrigger) continue;
        float prev = node.Param[0];
        node.Param[0] = node.Value;
        // 利用 Param[0] 缓存上一帧状态以在上升沿触发一次回调
        if (prev < 0.5f && node.Value >= 0.5f) {
            if (node.ShortcutActionIndex >= 0 && m_UiActionCb)
                m_UiActionCb(node.ShortcutActionIndex);
            if (node.ShortcutSendIndex >= 0 && m_SendActionCb) {
                bool enable = (node.ShortcutSendMode == 0);
                bool oneShot = (node.ShortcutSendMode == 1);
                m_SendActionCb(node.ShortcutSendIndex, enable, oneShot);
            }
        }
    }
    return outputs;
}
// 加独占锁求值并记录输入输出引脚状态供界面展示，支持抑制动作回调
void LogicGraph::EvaluateForDisplay(const std::map<std::string, float>& keyValues)
{
    std::unique_lock<std::shared_mutex> lock(m_EvalMutex);
    m_LastOutputs.clear();
    if (m_Nodes.empty()) return;
    float dt = GetEvalDeltaTime(m_LastEvalTimeNs);
    {
        int maxId = -1;
        for (const auto& gv : m_GlobalVars)
            if (gv.id > maxId) maxId = gv.id;
        m_GlobalTempVals.assign(maxId + 1, 0.0f);
        for (const auto& gv : m_GlobalVars)
            m_GlobalTempVals[gv.id] = gv.value;
    }
    EvaluateCore(m_Nodes, m_Links, keyValues, dt, m_GlobalTempVals.data(), (int)m_GlobalTempVals.size(),
        [&](EditorNode& node, float out, std::unordered_map<int, float>& pinVals) {
            for (int i = 0; i < (int)node.Inputs.size() && i < 4; ++i) {
                auto it = pinVals.find((int)node.Inputs[i].ID.Get());
                float v = (it != pinVals.end()) ? it->second : 0.0f;
                node.InputValues[i] = v;
                node.InputBools[i] = (v >= 0.5f);
            }
            node.Value = out;
            if (!node.OutputTarget.empty())
                m_LastOutputs[node.OutputTarget] = out;
        });
    for (auto& gv : m_GlobalVars)
        if (gv.id < (int)m_GlobalTempVals.size())
            gv.value = m_GlobalTempVals[gv.id];
    // 仅在未抑制动作与发送时派发快捷键回调，避免预览态产生副作用
    if (!m_SuppressActions) {
        for (auto& node : m_Nodes) {
            if (node.Type != NodeType::ShortcutTrigger) continue;
            float prev = node.Param[0];
            node.Param[0] = node.Value;
            if (prev < 0.5f && node.Value >= 0.5f) {
            if (node.ShortcutActionIndex >= 0 && m_UiActionCb)
                m_UiActionCb(node.ShortcutActionIndex);
                if (!m_SuppressSendActions && node.ShortcutSendIndex >= 0 && m_SendActionCb) {
                    bool enable = (node.ShortcutSendMode == 0);
                    bool oneShot = (node.ShortcutSendMode == 1);
                    m_SendActionCb(node.ShortcutSendIndex, enable, oneShot);
                }
            }
        }
    }
}
// 加独占锁调用 EvaluateCompute 执行图求值并返回输出映射
std::map<std::string, float> LogicGraph::Evaluate(const std::map<std::string, float>& keyValues)
{
    std::unique_lock<std::shared_mutex> lock(m_EvalMutex);
    return EvaluateCompute(keyValues);
}

// ----------------------------------------------------------------------------
// YAML 序列化与反序列化
// ----------------------------------------------------------------------------
// 加共享锁将节点、连线、全局变量、当前模式与通信引用导出为 YAML
std::string LogicGraph::GetGraphDataYaml() const
{
    std::shared_lock<std::shared_mutex> lock(m_EvalMutex);
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
    for (auto& n : m_Nodes)
    {
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << (int)n.ID.Get();
        out << YAML::Key << "type" << YAML::Value << (int)n.Type;
        out << YAML::Key << "value" << YAML::Value << n.Value;
        out << YAML::Key << "key_name" << YAML::Value << n.KeyName;
        out << YAML::Key << "op_mode" << YAML::Value << n.OpMode;
        out << YAML::Key << "output_target" << YAML::Value << n.OutputTarget;
        out << YAML::Key << "comm_index" << YAML::Value << n.CommIndex;
        out << YAML::Key << "global_var_id" << YAML::Value << n.GlobalVarId;
        if (n.ShortcutActionIndex >= 0)
            out << YAML::Key << "shortcut_action" << YAML::Value << n.ShortcutActionIndex;
        if (n.ShortcutSendIndex >= 0 || !n.ShortcutProtocol.empty()) {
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
        for (auto& s : n.ModeLabels) out << s;
        out << YAML::EndSeq;
        out << YAML::Key << "state_f" << YAML::Value << YAML::BeginSeq;
        for (int i = 0; i < 4; ++i) out << n.StateF[i];
        out << YAML::EndSeq;
        out << YAML::Key << "input_types" << YAML::Value << YAML::BeginSeq;
        for (auto& p : n.Inputs)  out << (int)p.Type;
        out << YAML::EndSeq;
        out << YAML::Key << "output_types" << YAML::Value << YAML::BeginSeq;
        for (auto& p : n.Outputs) out << (int)p.Type;
        out << YAML::EndSeq;
        out << YAML::Key << "pos_x" << YAML::Value << n.X;
        out << YAML::Key << "pos_y" << YAML::Value << n.Y;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
    for (auto& l : m_Links)
    {
        int fromNodeId = -1, fromPinIdx = -1;
        int toNodeId = -1, toPinIdx = -1;
        // 将引脚 ID 还原为节点 ID 与引脚索引，避免依赖运行时分配的引脚编号
        for (auto& n : m_Nodes) {
            for (size_t i = 0; i < n.Outputs.size(); ++i)
                if (n.Outputs[i].ID == l.StartPinID) { fromNodeId = (int)n.ID.Get(); fromPinIdx = (int)i; break; }
            for (size_t i = 0; i < n.Inputs.size(); ++i)
                if (n.Inputs[i].ID == l.EndPinID) { toNodeId = (int)n.ID.Get(); toPinIdx = (int)i; break; }
        }
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << (int)l.ID.Get();
        out << YAML::Key << "from_node" << YAML::Value << fromNodeId;
        out << YAML::Key << "from_pin" << YAML::Value << fromPinIdx;
        out << YAML::Key << "to_node" << YAML::Value << toNodeId;
        out << YAML::Key << "to_pin" << YAML::Value << toPinIdx;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "globals" << YAML::Value << YAML::BeginSeq;
    for (const auto& gv : m_GlobalVars) {
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << gv.id;
        out << YAML::Key << "name" << YAML::Value << gv.name;
        out << YAML::Key << "value" << YAML::Value << gv.value;
        out << YAML::Key << "type" << YAML::Value << (int)gv.type;
        out << YAML::Key << "visible" << YAML::Value << gv.visible;
        if (!gv.enumLabels.empty()) {
            out << YAML::Key << "enum_labels" << YAML::Value << YAML::BeginSeq;
            for (const auto& label : gv.enumLabels) out << label;
            out << YAML::EndSeq;
        }
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "active_robot_mode" << YAML::Value << m_ActiveRobotModeName;
    out << YAML::Key << "active_gamepad_mode" << YAML::Value << m_ActiveInputModeName;
    out << YAML::Key << "comm_refs" << YAML::Value << YAML::BeginSeq;
    for (int ref : m_CommRefs) out << ref;
    out << YAML::EndSeq;
    out << YAML::EndMap;
    return out.c_str();
}
// 加独占锁解析 YAML 文本并重建逻辑图结构、全局变量及模式状态
bool LogicGraph::LoadGraphData(const std::string& yamlStr)
{
    if (yamlStr.empty()) return false;
    try
    {
        YAML::Node root = YAML::Load(yamlStr);
        if (!root.IsMap()) return false;
        std::unique_lock<std::shared_mutex> lock(m_EvalMutex);
        Clear_NoLock();
        m_PendingPos.clear();
        {
            // 预扫描有效节点 ID 上界以推进 m_NextNodeId，防止修复分配时冲突
            int maxNodeId = 0;
            if (root["nodes"] && root["nodes"].IsSequence())
                for (const auto& yn : root["nodes"])
                    if (yn["id"])
                    {
                        const int id = yn["id"].as<int>();
                        if (id > 0 && id < kPinIdBase)
                            maxNodeId = std::max(maxNodeId, id);
                    }
            if (maxNodeId >= m_NextNodeId)
                m_NextNodeId = maxNodeId + 1;
        }
        std::unordered_set<int> usedNodeIds;
        std::unordered_map<int, int> remappedNodeIds;
        if (root["nodes"] && root["nodes"].IsSequence())
        {

            size_t nodeIndex = 0;
            for (auto yn : root["nodes"])
            {
                int rawType = yn["type"].as<int>();
                // 兼容历史版本的节点类型编号并映射到当前 NodeType 枚举
                switch (rawType) {
                case 10: case 11: rawType = (int)NodeType::MathFunc; break;
                case 17: case 18: case 19: rawType = (int)NodeType::LogicOp; break;
                case 21: rawType = (int)NodeType::RisingEdge; break;
                case 24: rawType = (int)NodeType::DelayOn; break;
                case 40: rawType = (int)NodeType::AddSubMulDiv; break;
                case 42: rawType = (int)NodeType::ScaleBias; break;
                }
                NodeType nt = (NodeType)rawType;
                EditorNode* node = SpawnNode(nt);
                if (!node) continue;
                int savedId = yn["id"] ? yn["id"].as<int>() : 0;
                int finalId = savedId;
                // 修复非法或重复节点 ID 并记录重映射表，供后续连线解析修正
                if (finalId <= 0 || finalId >= kPinIdBase || !usedNodeIds.insert(finalId).second)
                {
                    do { finalId = AllocNodeId(); } while (finalId >= kPinIdBase || !usedNodeIds.insert(finalId).second);
                    if (savedId != 0 && remappedNodeIds.find(savedId) == remappedNodeIds.end())
                        remappedNodeIds[savedId] = finalId;
                    WL_WARN_TAG("GRAPH", "Repaired invalid/duplicate node id {} -> {}", savedId, finalId);
                }
                node->ID = ax::NodeEditor::NodeId(finalId);
                if (finalId >= m_NextNodeId) m_NextNodeId = finalId + 1;
                if (yn["pos_x"] && yn["pos_y"])
                {
                    node->X = yn["pos_x"].as<float>();
                    node->Y = yn["pos_y"].as<float>();
                }
                else
                {
                    node->X = 80.0f + (float)(nodeIndex % 6) * 260.0f;
                    node->Y = 80.0f + (float)(nodeIndex / 6) * 180.0f;
                }
                m_PendingPos.push_back({ (int)node->ID.Get(), node->X, node->Y });
                ++nodeIndex;
                node->Value = yn["value"] ? yn["value"].as<float>() : 0.0f;
                node->KeyName = yn["key_name"] ? yn["key_name"].as<std::string>() : "";
                node->OpMode = yn["op_mode"] ? yn["op_mode"].as<int>() : 0;
                node->OutputTarget = yn["output_target"] ? yn["output_target"].as<std::string>() : "";
                node->CommIndex = yn["comm_index"] ? yn["comm_index"].as<int>() : 0;
                node->GlobalVarId = yn["global_var_id"] ? yn["global_var_id"].as<int>() : -1;
                node->ShortcutActionIndex = yn["shortcut_action"] ? yn["shortcut_action"].as<int>() : -1;
                node->ShortcutSendIndex = yn["shortcut_send_index"] ? yn["shortcut_send_index"].as<int>() : -1;
                node->ShortcutProtocol = yn["shortcut_protocol"] ? yn["shortcut_protocol"].as<std::string>() : "";
                node->ShortcutFrame = yn["shortcut_frame"] ? yn["shortcut_frame"].as<std::string>() : "";
                node->ShortcutSendMode = yn["shortcut_send_mode"] ? yn["shortcut_send_mode"].as<int>() : 0;
                if (yn["param"] && yn["param"].IsSequence()) {
                    int i = 0;
                    for (auto p : yn["param"]) { if (i < 8) node->Param[i++] = p.as<float>(); }
                }
                // 兼容旧版扁平参数字段，在缺少 param 序列时回退读取独立字段
                else {
                    if (yn["factor"])  node->Param[0] = yn["factor"].as<float>();
                    if (yn["min_val"]) node->Param[0] = yn["min_val"].as<float>();
                    if (yn["max_val"]) node->Param[1] = yn["max_val"].as<float>();
                    if (yn["digital"]) node->Param[2] = yn["digital"].as<bool>() ? 1.0f : 0.0f;
                }
                if (yn["state_f"] && yn["state_f"].IsSequence()) {
                    int i = 0;
                    for (auto s : yn["state_f"]) { if (i < 4) node->StateF[i++] = s.as<float>(); }
                }
                if (yn["mode_labels"] && yn["mode_labels"].IsSequence()) {
                    node->ModeLabels.clear();
                    for (auto s : yn["mode_labels"])
                        node->ModeLabels.push_back(s.as<std::string>());
                }
                if (yn["input_types"] && yn["input_types"].IsSequence()) {
                    int i = 0;
                    for (auto t : yn["input_types"]) {
                        if (i < (int)node->Inputs.size()) node->Inputs[i].Type = (PinType)t.as<int>();
                        ++i;
                    }
                }
                if (yn["output_types"] && yn["output_types"].IsSequence()) {
                    int i = 0;
                    for (auto t : yn["output_types"]) {
                        if (i < (int)node->Outputs.size()) node->Outputs[i].Type = (PinType)t.as<int>();
                        ++i;
                    }
                }
            }
        }
        RebuildAllNodes();
        std::unordered_set<int> usedLinkIds;
        if (root["links"] && root["links"].IsSequence())
        {
            for (auto yl : root["links"])
            {
                int rawLid = yl["id"] ? yl["id"].as<int>() : 0;
                int fn = yl["from_node"] ? yl["from_node"].as<int>() : -1;
                int fi = yl["from_pin"] ? yl["from_pin"].as<int>() : 0;
                int tn = yl["to_node"] ? yl["to_node"].as<int>() : -1;
                int ti = yl["to_pin"] ? yl["to_pin"].as<int>() : 0;
                if (auto it = remappedNodeIds.find(fn); it != remappedNodeIds.end()) fn = it->second;
                if (auto it = remappedNodeIds.find(tn); it != remappedNodeIds.end()) tn = it->second;
                ax::NodeEditor::PinId sp, ep;
                if (fn >= 0 && tn >= 0) {
                    EditorNode* fromNode = FindNode(ax::NodeEditor::NodeId(fn));
                    EditorNode* toNode = FindNode(ax::NodeEditor::NodeId(tn));
                    sp = (fromNode && fi >= 0 && fi < (int)fromNode->Outputs.size()) ? fromNode->Outputs[fi].ID : ax::NodeEditor::PinId(0);
                    ep = (toNode && ti >= 0 && ti < (int)toNode->Inputs.size()) ? toNode->Inputs[ti].ID : ax::NodeEditor::PinId(0);
                }
                // 兼容旧版 start_pin 与 end_pin 编码连线并在必要时回退匹配引脚
                else if (yl["start_pin"] && yl["end_pin"]) {
                    int rawSp = yl["start_pin"].as<int>();
                    int rawEp = yl["end_pin"].as<int>();
                    int spNodeId = rawSp / 10, spRem = rawSp % 10;
                    int epNodeId = rawEp / 10, epRem = rawEp % 10;
                    if (auto it = remappedNodeIds.find(spNodeId); it != remappedNodeIds.end()) spNodeId = it->second;
                    if (auto it = remappedNodeIds.find(epNodeId); it != remappedNodeIds.end()) epNodeId = it->second;
                    EditorNode* fromNode = FindNode(ax::NodeEditor::NodeId(spNodeId));
                    EditorNode* toNode = FindNode(ax::NodeEditor::NodeId(epNodeId));
                    int spIdx = (spRem >= 10) ? (spRem - 10) : spRem;
                    int epIdx = (epRem >= 10) ? (epRem - 10) : epRem;
                    bool spIsOut = (spRem >= 10);
                    bool epIsOut = (epRem >= 10);
                    sp = (fromNode && spIsOut && spIdx < (int)fromNode->Outputs.size()) ? fromNode->Outputs[spIdx].ID : ax::NodeEditor::PinId(0);
                    ep = (toNode && !epIsOut && epIdx < (int)toNode->Inputs.size()) ? toNode->Inputs[epIdx].ID : ax::NodeEditor::PinId(0);
                    if (!sp && fromNode && !spIsOut && spIdx < (int)fromNode->Inputs.size())  sp = fromNode->Inputs[spIdx].ID;
                    if (!ep && toNode && epIsOut && epIdx < (int)toNode->Outputs.size()) ep = toNode->Outputs[epIdx].ID;
                }
                if (sp && ep)
                {
                    int lid = (rawLid >= kLinkIdBase && usedLinkIds.insert(rawLid).second)
                        ? rawLid : AllocLinkId();
                    usedLinkIds.insert(lid);
                    if (lid >= m_NextLinkId) m_NextLinkId = lid + 1;
                    m_Links.emplace_back(ax::NodeEditor::LinkId(lid), sp, ep);
                }
            }
        }
        // 在锁内清理并校准节点、引脚与连线 ID 状态以保证图数据一致性
        SanitizeIds_NoLock();
        m_GlobalVars.clear();
        if (root["globals"] && root["globals"].IsSequence()) {
            int autoId = 0;
            for (auto g : root["globals"]) {
                if (g.IsMap() && g["name"]) {
                    GlobalVar gv;
                    gv.name = g["name"].as<std::string>();
                    gv.value = g["value"] ? g["value"].as<float>() : 0.0f;
                    gv.type = g["type"] ? (PinType)g["type"].as<int>() : PinType::Float;
                    gv.visible = g["visible"] ? g["visible"].as<bool>() : false;
                    if (g["enum_labels"] && g["enum_labels"].IsSequence()) {
                        for (auto lbl : g["enum_labels"])
                            gv.enumLabels.push_back(lbl.as<std::string>());
                    }
                    if (g["id"] && g["id"].as<int>() >= 0)
                        gv.id = g["id"].as<int>();
                    else
                        gv.id = autoId++;
                    m_GlobalVars.push_back(gv);
                }
            }
        }
        if (root["active_robot_mode"])   m_ActiveRobotModeName = root["active_robot_mode"].as<std::string>();
        if (root["active_gamepad_mode"]) m_ActiveInputModeName = root["active_gamepad_mode"].as<std::string>();
        if (root["comm_refs"] && root["comm_refs"].IsSequence()) {
            m_CommRefs.clear();
            for (auto r : root["comm_refs"]) m_CommRefs.push_back(r.as<int>());
        }
        else if (root["comm_index"]) {
            m_CommRefs.clear();
            m_CommRefs.push_back(root["comm_index"].as<int>());
        }
        return true;
    }
    catch (const std::exception&) { return false; }
}
// 加共享锁将当前逻辑图的完整数据导出为 YAML 字符串
std::string LogicGraph::GetGraphYaml() const
{
    std::shared_lock<std::shared_mutex> lock(m_EvalMutex);
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
    for (auto& n : m_Nodes)
    {
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << (int)n.ID.Get();
        out << YAML::Key << "type" << YAML::Value << (int)n.Type;
        out << YAML::Key << "value" << YAML::Value << n.Value;
        out << YAML::Key << "key_name" << YAML::Value << n.KeyName;
        out << YAML::Key << "op_mode" << YAML::Value << n.OpMode;
        out << YAML::Key << "output_target" << YAML::Value << n.OutputTarget;
        out << YAML::Key << "comm_index" << YAML::Value << n.CommIndex;
        out << YAML::Key << "global_var_id" << YAML::Value << n.GlobalVarId;
        if (n.ShortcutActionIndex >= 0)
            out << YAML::Key << "shortcut_action" << YAML::Value << n.ShortcutActionIndex;
        if (n.ShortcutSendIndex >= 0 || !n.ShortcutProtocol.empty()) {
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
        for (auto& s : n.ModeLabels) out << s;
        out << YAML::EndSeq;
        out << YAML::Key << "state_f" << YAML::Value << YAML::BeginSeq;
        for (int i = 0; i < 4; ++i) out << n.StateF[i];
        out << YAML::EndSeq;
        out << YAML::Key << "input_types" << YAML::Value << YAML::BeginSeq;
        for (auto& p : n.Inputs)  out << (int)p.Type;
        out << YAML::EndSeq;
        out << YAML::Key << "output_types" << YAML::Value << YAML::BeginSeq;
        for (auto& p : n.Outputs) out << (int)p.Type;
        out << YAML::EndSeq;
        out << YAML::Key << "pos_x" << YAML::Value << n.X;
        out << YAML::Key << "pos_y" << YAML::Value << n.Y;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
    for (auto& l : m_Links)
    {
        int fromNodeId = -1, fromPinIdx = -1;
        int toNodeId = -1, toPinIdx = -1;
        for (auto& n : m_Nodes) {
            for (size_t i = 0; i < n.Outputs.size(); ++i)
                if (n.Outputs[i].ID == l.StartPinID) { fromNodeId = (int)n.ID.Get(); fromPinIdx = (int)i; break; }
            for (size_t i = 0; i < n.Inputs.size(); ++i)
                if (n.Inputs[i].ID == l.EndPinID) { toNodeId = (int)n.ID.Get(); toPinIdx = (int)i; break; }
        }
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << (int)l.ID.Get();
        out << YAML::Key << "from_node" << YAML::Value << fromNodeId;
        out << YAML::Key << "from_pin" << YAML::Value << fromPinIdx;
        out << YAML::Key << "to_node" << YAML::Value << toNodeId;
        out << YAML::Key << "to_pin" << YAML::Value << toPinIdx;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "globals" << YAML::Value << YAML::BeginSeq;
    for (const auto& gv : m_GlobalVars) {
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << gv.id;
        out << YAML::Key << "name" << YAML::Value << gv.name;
        out << YAML::Key << "value" << YAML::Value << gv.value;
        out << YAML::Key << "type" << YAML::Value << (int)gv.type;
        out << YAML::Key << "visible" << YAML::Value << gv.visible;
        if (!gv.enumLabels.empty()) {
            out << YAML::Key << "enum_labels" << YAML::Value << YAML::BeginSeq;
            for (const auto& label : gv.enumLabels) out << label;
            out << YAML::EndSeq;
        }
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "active_robot_mode" << YAML::Value << m_ActiveRobotModeName;
    out << YAML::Key << "active_gamepad_mode" << YAML::Value << m_ActiveInputModeName;
    out << YAML::Key << "comm_refs" << YAML::Value << YAML::BeginSeq;
    for (int ref : m_CommRefs) out << ref;
    out << YAML::EndSeq;
    out << YAML::EndMap;
    return out.c_str();
}
// 加独占锁从 YAML 字符串加载逻辑图并执行旧版节点与连线兼容迁移
bool LogicGraph::LoadGraphYaml(const std::string& yamlStr)
{
    if (yamlStr.empty()) return false;
    try
    {
        YAML::Node root = YAML::Load(yamlStr);
        if (!root.IsMap()) return false;
        std::unique_lock<std::shared_mutex> lock(m_EvalMutex);
        Clear_NoLock();
        m_PendingPos.clear();
        {
            // 预扫描有效节点 ID 上界以推进 m_NextNodeId，避免 ID 分配冲突
            int maxNodeId = 0;
            if (root["nodes"] && root["nodes"].IsSequence())
                for (const auto& yn : root["nodes"])
                    if (yn["id"])
                    {
                        const int id = yn["id"].as<int>();
                        if (id > 0 && id < kPinIdBase)
                            maxNodeId = std::max(maxNodeId, id);
                    }
            if (maxNodeId >= m_NextNodeId)
                m_NextNodeId = maxNodeId + 1;
        }
        std::unordered_set<int> usedNodeIds;
        std::unordered_map<int, int> remappedNodeIds;
        if (root["nodes"] && root["nodes"].IsSequence())
        {

            size_t nodeIndex = 0;
            for (auto yn : root["nodes"])
            {
                int rawType = yn["type"].as<int>();
                // 兼容历史节点类型编号并迁移为当前 NodeType 枚举值
                switch (rawType) {
                case 10: case 11: rawType = (int)NodeType::MathFunc; break;
                case 17: case 18: case 19: rawType = (int)NodeType::LogicOp; break;
                case 21: rawType = (int)NodeType::RisingEdge; break;
                case 24: rawType = (int)NodeType::DelayOn; break;
                case 40: rawType = (int)NodeType::AddSubMulDiv; break;
                case 42: rawType = (int)NodeType::ScaleBias; break;
                }
                NodeType nt = (NodeType)rawType;
                EditorNode* node = SpawnNode(nt);
                if (!node) continue;
                int savedId = yn["id"] ? yn["id"].as<int>() : 0;
                int finalId = savedId;
                // 修复非法或重复的节点 ID 并记录重映射关系供后续连线解析使用
                if (finalId <= 0 || finalId >= kPinIdBase || !usedNodeIds.insert(finalId).second)
                {
                    do { finalId = AllocNodeId(); } while (finalId >= kPinIdBase || !usedNodeIds.insert(finalId).second);
                    if (savedId != 0 && remappedNodeIds.find(savedId) == remappedNodeIds.end())
                        remappedNodeIds[savedId] = finalId;
                    WL_WARN_TAG("GRAPH", "Repaired invalid/duplicate node id {} -> {}", savedId, finalId);
                }
                node->ID = ed::NodeId(finalId);
                if (finalId >= m_NextNodeId) m_NextNodeId = finalId + 1;
                node->Value = yn["value"] ? yn["value"].as<float>() : 0.0f;
                node->KeyName = yn["key_name"] ? yn["key_name"].as<std::string>() : "";
                node->OpMode = yn["op_mode"] ? yn["op_mode"].as<int>() : 0;
                node->OutputTarget = yn["output_target"] ? yn["output_target"].as<std::string>() : "";
                node->CommIndex = yn["comm_index"] ? yn["comm_index"].as<int>() : 0;
                node->GlobalVarId = yn["global_var_id"] ? yn["global_var_id"].as<int>() : -1;
                node->ShortcutActionIndex = yn["shortcut_action"] ? yn["shortcut_action"].as<int>() : -1;
                node->ShortcutSendIndex = yn["shortcut_send_index"] ? yn["shortcut_send_index"].as<int>() : -1;
                node->ShortcutProtocol = yn["shortcut_protocol"] ? yn["shortcut_protocol"].as<std::string>() : "";
                node->ShortcutFrame = yn["shortcut_frame"] ? yn["shortcut_frame"].as<std::string>() : "";
                node->ShortcutSendMode = yn["shortcut_send_mode"] ? yn["shortcut_send_mode"].as<int>() : 0;
                if (yn["param"] && yn["param"].IsSequence()) {
                    int i = 0;
                    for (auto p : yn["param"]) { if (i < 8) node->Param[i++] = p.as<float>(); }
                }
                else {
                    if (yn["factor"])  node->Param[0] = yn["factor"].as<float>();
                    if (yn["min_val"]) node->Param[0] = yn["min_val"].as<float>();
                    if (yn["max_val"]) node->Param[1] = yn["max_val"].as<float>();
                    if (yn["digital"]) node->Param[2] = yn["digital"].as<bool>() ? 1.0f : 0.0f;
                }
                if (yn["state_f"] && yn["state_f"].IsSequence()) {
                    int i = 0;
                    for (auto s : yn["state_f"]) { if (i < 4) node->StateF[i++] = s.as<float>(); }
                }
                if (yn["mode_labels"] && yn["mode_labels"].IsSequence()) {
                    node->ModeLabels.clear();
                    for (auto s : yn["mode_labels"])
                        node->ModeLabels.push_back(s.as<std::string>());
                }
                if (yn["input_types"] && yn["input_types"].IsSequence()) {
                    int i = 0;
                    for (auto t : yn["input_types"]) {
                        if (i < (int)node->Inputs.size()) node->Inputs[i].Type = (PinType)t.as<int>();
                        ++i;
                    }
                }
                if (yn["output_types"] && yn["output_types"].IsSequence()) {
                    int i = 0;
                    for (auto t : yn["output_types"]) {
                        if (i < (int)node->Outputs.size()) node->Outputs[i].Type = (PinType)t.as<int>();
                        ++i;
                    }
                }
                if (yn["pos_x"] && yn["pos_y"])
                {
                    node->X = yn["pos_x"].as<float>();
                    node->Y = yn["pos_y"].as<float>();
                }
                else
                {
                    node->X = 80.0f + (float)(nodeIndex % 6) * 260.0f;
                    node->Y = 80.0f + (float)(nodeIndex / 6) * 180.0f;
                }
                // 将节点画布坐标暂存至 m_PendingPos，待后续同步至节点编辑器
                m_PendingPos.push_back({ (int)node->ID.Get(), node->X, node->Y });
                ++nodeIndex;
            }
        }
        RebuildAllNodes();
        std::unordered_set<int> usedLinkIds;
        if (root["links"] && root["links"].IsSequence())
        {
            for (auto yl : root["links"])
            {
                int rawLid = yl["id"] ? yl["id"].as<int>() : 0;
                int fn = yl["from_node"] ? yl["from_node"].as<int>() : -1;
                int fi = yl["from_pin"] ? yl["from_pin"].as<int>() : 0;
                int tn = yl["to_node"] ? yl["to_node"].as<int>() : -1;
                int ti = yl["to_pin"] ? yl["to_pin"].as<int>() : 0;
                if (auto it = remappedNodeIds.find(fn); it != remappedNodeIds.end()) fn = it->second;
                if (auto it = remappedNodeIds.find(tn); it != remappedNodeIds.end()) tn = it->second;
                ed::PinId sp, ep;
                if (fn >= 0 && tn >= 0) {
                    EditorNode* fromNode = FindNode(ed::NodeId(fn));
                    EditorNode* toNode = FindNode(ed::NodeId(tn));
                    sp = (fromNode && fi >= 0 && fi < (int)fromNode->Outputs.size()) ? fromNode->Outputs[fi].ID : ed::PinId(0);
                    ep = (toNode && ti >= 0 && ti < (int)toNode->Inputs.size()) ? toNode->Inputs[ti].ID : ed::PinId(0);
                }
                // 兼容旧版 start_pin 与 end_pin 编码连线并尝试按方向匹配引脚
                else if (yl["start_pin"] && yl["end_pin"]) {
                    int rawSp = yl["start_pin"].as<int>();
                    int rawEp = yl["end_pin"].as<int>();
                    int spNodeId = rawSp / 10, spRem = rawSp % 10;
                    int epNodeId = rawEp / 10, epRem = rawEp % 10;
                    if (auto it = remappedNodeIds.find(spNodeId); it != remappedNodeIds.end()) spNodeId = it->second;
                    if (auto it = remappedNodeIds.find(epNodeId); it != remappedNodeIds.end()) epNodeId = it->second;
                    EditorNode* fromNode = FindNode(ed::NodeId(spNodeId));
                    EditorNode* toNode = FindNode(ed::NodeId(epNodeId));
                    int spIdx = (spRem >= 10) ? (spRem - 10) : spRem;
                    int epIdx = (epRem >= 10) ? (epRem - 10) : epRem;
                    bool spIsOut = (spRem >= 10);
                    bool epIsOut = (epRem >= 10);
                    sp = (fromNode && spIsOut && spIdx < (int)fromNode->Outputs.size()) ? fromNode->Outputs[spIdx].ID : ed::PinId(0);
                    ep = (toNode && !epIsOut && epIdx < (int)toNode->Inputs.size()) ? toNode->Inputs[epIdx].ID : ed::PinId(0);
                    if (!sp && fromNode && !spIsOut && spIdx < (int)fromNode->Inputs.size())  sp = fromNode->Inputs[spIdx].ID;
                    if (!ep && toNode && epIsOut && epIdx < (int)toNode->Outputs.size()) ep = toNode->Outputs[epIdx].ID;
                }
                if (sp && ep)
                {
                    int lid = (rawLid >= kLinkIdBase && usedLinkIds.insert(rawLid).second)
                        ? rawLid : AllocLinkId();
                    usedLinkIds.insert(lid);
                    if (lid >= m_NextLinkId) m_NextLinkId = lid + 1;
                    m_Links.emplace_back(ed::LinkId(lid), sp, ep);
                }
            }
        }
        SanitizeIds_NoLock();
        m_GlobalVars.clear();
        if (root["globals"] && root["globals"].IsSequence()) {
            int autoId = 0;
            for (auto g : root["globals"]) {
                if (g.IsMap() && g["name"]) {
                    GlobalVar gv;
                    gv.name = g["name"].as<std::string>();
                    gv.value = g["value"] ? g["value"].as<float>() : 0.0f;
                    gv.type = g["type"] ? (PinType)g["type"].as<int>() : PinType::Float;
                    gv.visible = g["visible"] ? g["visible"].as<bool>() : false;
                    if (g["enum_labels"] && g["enum_labels"].IsSequence()) {
                        for (auto lbl : g["enum_labels"])
                            gv.enumLabels.push_back(lbl.as<std::string>());
                    }
                    if (g["id"] && g["id"].as<int>() >= 0)
                        gv.id = g["id"].as<int>();
                    else
                        gv.id = autoId++;
                    m_GlobalVars.push_back(gv);
                }
            }
        }
        if (root["active_robot_mode"])
            m_ActiveRobotModeName = root["active_robot_mode"].as<std::string>();
        if (root["active_gamepad_mode"])
            m_ActiveInputModeName = root["active_gamepad_mode"].as<std::string>();
        if (root["comm_refs"] && root["comm_refs"].IsSequence()) {
            m_CommRefs.clear();
            for (auto r : root["comm_refs"]) m_CommRefs.push_back(r.as<int>());
        }
        else if (root["comm_index"]) {
            m_CommRefs.clear();
            m_CommRefs.push_back(root["comm_index"].as<int>());
        }
        return true;
    }
    catch (const std::exception&) { return false; }
}

// ----------------------------------------------------------------------------
// 图克隆与节点添加
// ----------------------------------------------------------------------------
// 通过 YAML 序列化往返深拷贝逻辑图并保留图映射与模式名称
std::unique_ptr<LogicGraph> LogicGraph::Clone() const
{
    auto c = std::make_unique<LogicGraph>();
    std::string yaml = GetGraphDataYaml();
    c->LoadGraphData(yaml);
    c->m_GraphMap = m_GraphMap;
    c->m_ActiveRobotModeName = m_ActiveRobotModeName;
    c->m_ActiveInputModeName = m_ActiveInputModeName;
    return c;
}
// 将当前鼠标屏幕坐标转换为画布坐标并在该位置添加指定类型节点
void LogicGraph::AddNode(NodeType type)
{
    ImVec2 mousePos = ImGui::GetMousePos();
    AddNodeAt(type, ed::ScreenToCanvas(mousePos), false);
}
// 在指定位置创建节点并可选完成屏幕到画布的坐标转换，随后重建全图
bool LogicGraph::AddNodeAt(NodeType type, const ImVec2& pos, bool fromScreen)
{
    EditorNode* node = SpawnNode(type);
    if (node)
    {
        const ImVec2 p = fromScreen ? ed::ScreenToCanvas(pos) : pos;
        node->X = p.x;
        node->Y = p.y;
        ed::SetNodePosition(node->ID, p);
    }
    RebuildAllNodes();
    return node != nullptr;
}
