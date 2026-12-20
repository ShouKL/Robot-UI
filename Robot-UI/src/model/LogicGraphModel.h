// ============================================================================
// File   : Robot-UI/src/model/LogicGraphModel.h
// Module : Model / LogicGraph
// Brief  : 定义逻辑图数据结构、通信与快捷键视图及 LogicGraph 管理接口
// Details:
//   - 定义 EditorLink、GlobalVar、CommView、OutputTargetInfo 及 UiActionId 等类型
//   - LogicGraph 聚合 EditorNode/EditorLink 容器、模式映射 m_GraphMap 与全局变量表
//   - 声明 ID 分配、读写锁线程安全求值、YAML 持久化及模式切换成员函数
// ============================================================================
#pragma once

#include "core/Core.h"
#include "model/NodeLibrary.h"
#include "model/GraphProtocolTypes.h"
#include "model/InputModel.h"
#include "model/ProtocolModel.h"

// ----------------------------------------------------------------------------
// 数据结构与视图定义
// ----------------------------------------------------------------------------
// 逻辑图使用的通信通道视图，包含协议索引及收发帧配置
struct CommView
{
    std::string                    name;
    std::string                    file;
    std::string                    rbtPath;
    int                            protocolIndex = -1;
    std::vector<ProtocolSendConfig> sends;
    std::vector<proto::Frame>       rxFrames;
};
// 逻辑图可触发的界面动作与快捷控制枚举标识
enum class UiActionId : int
{
    Explorer = 1, Extensions, RobotStatus, Windows, Terminal, MonitorWallPanel,
    Yaml, Fullscreen, ResetLayout, NextCamera, Simulate, Flow, ConnectAll,
    EmergencyStop, Save
};
// 快捷键动作视图信息，描述动作标识、标签、提示与分类
struct ShortcutView
{
    int id = 0;
    std::string label;
    std::string hint;
    std::string category;
};
class LogicGraphEditor;
// 节点编辑器中的连线数据，记录起止引脚标识与连线颜色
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
// 输出目标信息，定义目标字段路径、数据编码及通信通道索引
struct OutputTargetInfo {
    std::string name;
    std::string field_path;
    DataEncoding encoding = DataEncoding::Float32;
    int  comm_index = 0;
};
using KeyNameList = std::vector<std::string>;
// 逻辑图全局变量定义，包含数值、引脚类型、可见性及枚举标签
struct GlobalVar {
    int      id = 0;
    std::string name;
    float    value = 0.0f;
    PinType  type = PinType::Float;
    bool     visible = false;
    std::vector<std::string> enumLabels;
};

// ----------------------------------------------------------------------------
// 逻辑图核心模型类
// ----------------------------------------------------------------------------
// 逻辑图核心模型，管理节点连线拓扑、多模式图映射、求值与全局变量
class LogicGraph
{
public:
    int  id = 0;
    bool isSelected = false;
    char name[64] = "Default";
    std::string editorYaml;

    // ----------------------------------------------------------------------------
    // 构造、析构与拷贝移动
    // ----------------------------------------------------------------------------
    LogicGraph();
    ~LogicGraph();
    LogicGraph(const LogicGraph& other);
    LogicGraph& operator=(const LogicGraph& other);
    LogicGraph(LogicGraph&& other) noexcept;
    LogicGraph& operator=(LogicGraph&& other) noexcept;

    // ----------------------------------------------------------------------------
    // 节点、连线与待定位置
    // ----------------------------------------------------------------------------
    std::vector<EditorNode>  m_Nodes;
    std::vector<EditorLink>  m_Links;
    struct PendingPos { int nodeId; float x; float y; };
    std::vector<PendingPos>  m_PendingPos;

    // ----------------------------------------------------------------------------
    // 节点构建与拓扑查找
    // ----------------------------------------------------------------------------
    // 根据节点类型创建新节点实例并加入当前逻辑图
    EditorNode* SpawnNode(NodeType type);
    // 构建或初始化指定节点的引脚及内部结构
    void BuildNode(EditorNode* node);
    // 遍历重建图中所有节点的引脚与内部结构
    void RebuildAllNodes();
    EditorNode* FindNode(ax::NodeEditor::NodeId id);
    EditorPin* FindPin(ax::NodeEditor::PinId id);
    bool        IsPinLinked(ax::NodeEditor::PinId id) const;

    // ----------------------------------------------------------------------------
    // ID 分配与清理接口
    // ----------------------------------------------------------------------------
    static constexpr int kPinIdBase  = 10000000;
    static constexpr int kLinkIdBase = 20000000;

    int  AllocNodeId() { return m_NextNodeId++; }
    int  AllocPinId()  { return m_NextPinId++; }
    int  AllocLinkId() { return m_NextLinkId++; }
    void ResetIDs()    { m_NextNodeId = 1; m_NextPinId = kPinIdBase; m_NextLinkId = kLinkIdBase; }
    // 无锁状态下校验并修正节点、引脚与连线的 ID 分配状态
    void SanitizeIds_NoLock();
    void Clear();
    // 无锁状态下清空图中节点、连线及运行时关联状态
    void Clear_NoLock();

    // ----------------------------------------------------------------------------
    // 视图导航、回调与通信上下文
    // ----------------------------------------------------------------------------
    // 触发节点编辑器视图定位回画布原点
    void NavigateToOrigin();
    void RequestNavigate() { m_NavigateFrame = 1; }
    void SetSendActionCb(std::function<void(int, bool, bool)> cb) { m_SendActionCb = std::move(cb); }
    void SetUiActionCb(std::function<void(int)> cb) { m_UiActionCb = std::move(cb); }
    const std::vector<int>& GetCommRefs() const { return m_CommRefs; }
    int GetNodeCount() const { return (int)m_Nodes.size(); }
    // 根据图内通信索引获取对应的机器人通信管理器索引
    int  GetCommRef(int graphCommIdx) const;
    int  GetCommRefCount() const { return (int)m_CommRefs.size(); }
    // 向当前逻辑图添加机器人通信管理器通道引用索引
    void AddCommRef(int robotCommMgrIdx);
    // 按图内通信索引移除对应的通信通道引用
    void RemoveCommRef(int graphCommIdx);
    void SetCommRefs(const std::vector<int>& refs) { m_CommRefs = refs; }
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
    // 设置逻辑图可见的通信通道视图列表
    void SetComms(std::vector<CommView> comms);
    // 解析并更新图内节点与界面快捷动作的绑定关系
    void ResolveShortcutBindings();
    void SetShortcutActions(std::vector<ShortcutView> acts) { m_ShortcutActions = std::move(acts); }
    // 设置当前激活的机器人模式与输入模式名称
    void SetCurrentModePair(const std::string& robotMode, const std::string& inputMode);
    float GetLeftSideWidth()  const { return m_LeftSideWidth; }
    float GetRightSideWidth() const { return m_RightSideWidth; }
    void  SetLeftSideWidth(float w) { m_LeftSideWidth = w; }
    void  SetRightSideWidth(float w) { m_RightSideWidth = w; }
    const std::map<std::string, std::string>& GetGraphMap() const { return m_GraphMap; }
    void SetGraphMap(const std::map<std::string, std::string>& map) { m_GraphMap = map; }

    // ----------------------------------------------------------------------------
    // 多模式切换、序列化与克隆
    // ----------------------------------------------------------------------------
    // 将当前逻辑图状态保存至多模式图映射表
    void SaveGraphToMap();
    // 切换至指定机器人模式与输入模式对应的逻辑图
    void SwitchGraph(const std::string& robotMode, const std::string& inputMode);
    // 在保持当前输入模式的同时切换机器人模式对应逻辑图
    void SwitchRobotMode(const std::string& newRobotMode, const std::string& curInputMode);
    // 在保持当前机器人模式的同时切换输入模式对应逻辑图
    void SwitchInputMode(const std::string& curRobotMode, const std::string& newInputMode);
    // 将当前激活逻辑图的数据序列化为 YAML 字符串
    std::string GetGraphDataYaml() const;
    // 从 YAML 字符串反序列化并加载当前逻辑图数据
    bool        LoadGraphData(const std::string& yamlStr);
    // 将包含多模式映射在内的完整逻辑图配置导出为 YAML
    std::string GetGraphYaml() const;
    // 从 YAML 字符串加载完整逻辑图配置与模式映射
    bool        LoadGraphYaml(const std::string& yamlStr);
    // 深拷贝当前逻辑图实例并返回独立副本指针
    std::unique_ptr<LogicGraph> Clone() const;

    // ----------------------------------------------------------------------------
    // 求值计算与键值同步
    // ----------------------------------------------------------------------------
    // 根据输入键值执行纯计算求值并返回输出结果映射
    std::map<std::string, float> EvaluateCompute(const std::map<std::string, float>& keyValues);
    // 根据输入键值执行完整逻辑图求值并返回输出结果
    std::map<std::string, float> Evaluate(const std::map<std::string, float>& keyValues);
    // 基于输入键值执行面向界面展示的求值计算
    void EvaluateForDisplay(const std::map<std::string, float>& keyValues);
    // 更新缓存的外部输入键值映射表
    void SetKeyValues(const std::map<std::string, float>& kv);
    // 获取当前输入键值映射表的线程安全快照副本
    std::map<std::string, float> GetKeyValuesSnapshot() const;
    // 按允许集合清理不再需要的输入键值条目
    void PruneKeyValues(const std::set<std::string>& allowed);
    // 持共享锁读取最近一次求值输出的只读快照
    std::map<std::string, float> GetLastOutputsSnapshot() const {
        std::shared_lock<std::shared_mutex> lock(m_EvalMutex);
        return m_LastOutputs;
    }

    // ----------------------------------------------------------------------------
    // 节点添加、运行控制与全局变量
    // ----------------------------------------------------------------------------
    // 按节点类型向逻辑图添加新节点
    void AddNode(NodeType type);
    // 在指定画布或屏幕坐标位置添加节点，失败时返回 false
    bool AddNodeAt(NodeType type, const ImVec2& pos, bool fromScreen);
    void SetSuppressActions(bool v) { m_SuppressActions = v; }
    bool IsSuppressedActions() const { return m_SuppressActions; }
    void SetSuppressSendActions(bool v) { m_SuppressSendActions = v; }
    bool IsSuppressSendActions() const { return m_SuppressSendActions; }
    // 判断当前逻辑图是否包含界面快捷动作相关状态
    bool HasUiShortcutActions() const;
    // 读取并重置输入键值变更标记，返回此前是否发生变更
    bool ConsumeKeyValuesChanged();
    bool IsRunning() const { return m_IsRunning; }
    void SetRunning(bool r) { m_IsRunning = r; }
    // 切换运行状态并在启动时以 steady_clock 记录求值时间戳
    void ToggleRunning() { m_IsRunning = !m_IsRunning; if (m_IsRunning) { auto now = std::chrono::steady_clock::now(); m_LastEvalTimeNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count(), std::memory_order_relaxed); } }
    const std::string& GetActiveRobotModeName()   const { return m_ActiveRobotModeName; }
    void SetActiveRobotModeName(const std::string& n) { m_ActiveRobotModeName = n; }
    int  FindGlobalIndex(int id) const;
    int  FindGlobalByName(const std::string& name) const;
    // 新增指定名称、初始值与引脚类型的全局变量
    void AddGlobal(const std::string& name, float val, PinType type = PinType::Float);
    // 根据全局变量 ID 移除对应变量定义
    void RemoveGlobal(int id);
    int  GlobalCount() const;
    float GetGlobal(int idx) const;
    void  SetGlobal(int idx, float v);
    PinType GetGlobalType(int idx) const;
    void    SetGlobalType(int idx, PinType t);
    const std::vector<GlobalVar>& GetGlobals() const { return m_GlobalVars; }
private:
    friend class LogicGraphEditor;
    std::shared_mutex& GetEvalMutex() const { return m_EvalMutex; }

    // ----------------------------------------------------------------------------
    // 私有状态、同步锁与界面状态
    // ----------------------------------------------------------------------------
    int                      m_NextNodeId = 1;
    int                      m_NextPinId  = kPinIdBase;
    int                      m_NextLinkId = kLinkIdBase;
    int                      m_NavigateFrame = 0;
    mutable std::shared_mutex m_EvalMutex;
    mutable std::mutex        m_KvMutex;
    mutable std::atomic<int64_t> m_LastEvalTimeNs{ 0 };
    std::map<std::string, float>       m_LastKeyValues;
    std::map<std::string, float>       m_LastOutputs;
    std::map<std::string, std::string> m_GraphMap;
    std::string                        m_ActiveRobotModeName;
    std::string                        m_ActiveInputModeName;
    bool m_IsRunning = false;
    bool m_SuppressActions = false;
    bool m_SuppressSendActions = false;
    bool m_KeyValuesChanged = false;
    int  m_RightTab = 0;
    int  m_LeftTab = 0;
    int  m_SelectedGlobalIdx = -1;
    ax::NodeEditor::NodeId m_ActiveKeySourceId = 0;
    ax::NodeEditor::NodeId m_ActiveRxSourceId = 0;
    ax::NodeEditor::NodeId m_ActiveOutputId = 0;
    ax::NodeEditor::NodeId m_ActiveTriggerId = 0;
    ax::NodeEditor::PinId  m_LinkSourcePin = 0;
    ImVec2                 m_LinkSourceMouse = ImVec2(0, 0);
    std::function<void(int, bool, bool)> m_SendActionCb;
    std::function<void(int)> m_UiActionCb;
    std::vector<int> m_CommRefs;
    std::vector<CommView>     m_Comms;
    std::vector<ShortcutView> m_ShortcutActions;
    KeyNameList                        m_AvailableKeys;
    std::vector<OutputTargetInfo>      m_OutputTargets;
    std::map<std::string, double>      m_FieldValues;
    std::set<std::string>              m_AnalogKeys;
    std::vector<GlobalVar>   m_GlobalVars;
    std::vector<float>       m_GlobalTempVals;
    float m_LeftSideWidth = 200.0f;
    float m_RightSideWidth = 240.0f;
    ax::NodeEditor::NodeId m_ActiveGlobalReadId = 0;
    int m_RenamingGlobalIdx = -1;
    int m_LastRenamingIdx = -2;
    int m_EditingEnumIdx = -1;
};
