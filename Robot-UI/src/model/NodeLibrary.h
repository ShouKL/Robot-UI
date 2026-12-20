// ============================================================================
// File   : Robot-UI/src/model/NodeLibrary.h
// Module : Model / LogicGraph
// Brief  : 定义节点与引脚枚举、EditorNode/EditorPin 结构及节点库接口
// Details:
//   - 定义 PinType、NodeCategory 与 NodeType 枚举，涵盖数学、整形、逻辑与控制节点
//   - 定义 EditorPin 与 EditorNode 结构体，存储引脚连接、参数数组及节点运行状态
//   - 声明节点元数据查询、操作模式获取、通用节点绘制、求值与创建函数
// ============================================================================
#pragma once

#include <imgui.h>
#include <imgui_node_editor.h>
#include <vector>
#include <string>
#include <map>
#include <set>
#include <unordered_map>
#include <functional>

// ----------------------------------------------------------------------------
// 引脚与节点基础类型定义
// ----------------------------------------------------------------------------
// 定义节点引脚支持的数据类型枚举
enum class PinType
{
    Float,
    Bool,
    Int,
    Enum,
};
struct EditorNode;
// 表示节点编辑器中的单个引脚描述符，包含标识、所属节点及类型
struct EditorPin
{
    ax::NodeEditor::PinId   ID;
    EditorNode* Node = nullptr;
    std::string             Name;
    PinType                 Type = PinType::Float;
    EditorPin(int id, const char* name, PinType type = PinType::Float)
        : ID(id), Name(name), Type(type) {
    }
};
// 定义节点在编辑器面板中的五大功能分类
enum class NodeCategory
{
    Math,
    Shaping,
    Logic,
    Memory,
    Control,
};
// 枚举所有支持的节点功能类型，涵盖数学运算、信号整形、逻辑与控制
enum class NodeType
{
    AddSubMulDiv = 0,
    ScaleBias = 1,
    Lerp = 2,
    Clamp = 3,
    Remap = 4,
    Compare = 5,
    InRange = 6,
    Select = 7,
    BoolSelect = 8,
    MathFunc = 9,
    DeadZone = 12,
    Curve = 13,
    Quantizer = 14,
    Hysteresis = 15,
    LogicOp = 16,
    RisingEdge = 20,
    Toggle = 22,
    SRLatch = 23,
    DelayOn = 25,
    DelayOff = 26,
    Timer = 27,
    Pulse = 28,
    UnitDelay = 29,
    SampleHold = 30,
    Accumulator = 31,
    Integrator = 32,
    Differentiator = 33,
    Counter = 34,
    RateLimiter = 35,
    LowPass = 36,
    MovingAverage = 37,
    GlobalRead = 38,
    GlobalWrite = 39,
    PID = 41,
    DeadbandComparator = 43,
    KeySource = 44,
    ConstValue = 45,
    CustomOutput = 46,
    LookupTable = 47,
    ShortcutTrigger = 48,
    TriggerTable = 49,
    RxSource = 50,
};

// ----------------------------------------------------------------------------
// 节点实例数据结构定义
// ----------------------------------------------------------------------------
// 描述编辑器中的节点实例，聚合引脚列表、配置参数与运行时状态
struct EditorNode
{
    ax::NodeEditor::NodeId  ID;
    std::string             Name;
    NodeType                Type = NodeType::ConstValue;
    NodeCategory            Category = NodeCategory::Math;
    std::vector<EditorPin>  Inputs;
    std::vector<EditorPin>  Outputs;
    ImColor                 Color = ImColor(255, 255, 255);
    float X = 0.0f;
    float Y = 0.0f;

    // ----------------------------------------------------------------------------
    // 节点参数与输入默认配置
    // ----------------------------------------------------------------------------
    float Value = 0.0f;
    float InputValues[4] = {};
    bool  InputBools[4] = {};
    float Param[8] = {};
    int   OpMode = 0;

    // ----------------------------------------------------------------------------
    // 数据源与输出目标绑定
    // ----------------------------------------------------------------------------
    std::string              KeyName;
    std::string              OutputTarget;
    int                      CommIndex = 0;
    int                      GlobalVarId = -1;
    std::vector<std::string> ModeLabels;

    // ----------------------------------------------------------------------------
    // 快捷触发与协议帧配置
    // ----------------------------------------------------------------------------
    int  ShortcutActionIndex = -1;
    int  ShortcutSendIndex = -1;
    std::string ShortcutProtocol;
    std::string ShortcutFrame;
    int  ShortcutSendMode = 0;

    // ----------------------------------------------------------------------------
    // 跨帧运行时内部状态
    // ----------------------------------------------------------------------------
    float StateF[4] = {};
    bool  StateB[4] = {};
    float StateDt = 0.0f;
    EditorNode(int id, const char* name, NodeType type, ImColor color = ImColor(255, 255, 255))
        : ID(id), Name(name), Type(type), Color(color) {
    }
};

// ----------------------------------------------------------------------------
// 节点元数据与外观查询接口
// ----------------------------------------------------------------------------
NodeCategory GetNodeCategory(NodeType type);
const char* GetCategoryName(NodeCategory cat);
const char* GetNodeTitle(NodeType type);
ImColor     GetNodeHeaderColor(NodeType type);
ImColor     GetCategoryColor(NodeCategory cat);
ImColor     GetIconColor(PinType type);

// ----------------------------------------------------------------------------
// 引脚渲染与连接校验接口
// ----------------------------------------------------------------------------
// 按引脚类型与连接状态绘制引脚图标并应用指定透明度
void        DrawPinIcon(const EditorPin& pin, bool connected, int alpha);
// 绘制引脚类型选择控件并在类型修改后触发变更回调
void        DrawPinTypeSelector(EditorPin* pin, std::function<void()> onModified);
inline bool PinTypesCompatible(PinType a, PinType b) {
    if (a == b) return true;
    // 当前对不同引脚类型也默认放行连接，未做严格类型拦截
    return true;
}

// ----------------------------------------------------------------------------
// 节点目录与操作模式查询
// ----------------------------------------------------------------------------
extern const NodeType AllNodeTypes[];
extern const int      AllNodeTypeCount;
int  GetCategoryNodeCount(NodeCategory cat);
NodeType GetCategoryNodeType(NodeCategory cat, int index);
int         GetNodeOpModeCount(NodeType type);
const char* GetNodeOpModeLabel(NodeType type, int mode);

// ----------------------------------------------------------------------------
// 节点绘制、求值与创建接口
// ----------------------------------------------------------------------------
// 渲染通用节点主体控件，绑定输入键、输出目标及引脚修改回调
void DrawGenericNodeBody(EditorNode& node,
    const std::set<std::string>& analogKeys,
    const std::vector<std::string>& availableKeys,
    const std::vector<std::string>& outputNames,
    const std::vector<std::string>& outputPaths,
    std::function<bool(int)> isPinLinked,
    std::function<void()> onModified);
// 依据节点配置、输入引脚值、按键映射、时间步长与全局变量计算输出
float ComputeNodeOutput(EditorNode& node,
    const std::map<std::string, float>& keyValues,
    const std::unordered_map<int, float>& pinVals,
    float dt = 0.0f,
    float* globals = nullptr,
    int globalsCount = 0);
// 按指定 NodeType 创建 EditorNode 并使用 nextId 分配节点与引脚 ID
EditorNode CreateEditorNode(NodeType type, std::function<int()> nextId);
// 根据 NodeType 构建对应类型的 EditorNode 实例并由 nextId 生成 ID
EditorNode CreateEditorNodeByType(NodeType type, std::function<int()> nextId);
