#pragma once
// ==========================================================================
// Project.h — 工程清单（.rbt）与链路装载
// --------------------------------------------------------------------------
// .rbt 记录整个文件夹的包含关系；文件之间只按名字引用（key / target）。
// 工程/
// ROV.rbt
// motion.graph/{protocol,gamepad,nodes}.yaml
// beyond-cam.stream/stream.yaml
// ==========================================================================
#include "Protocol.h"
#include <map>
#include <set>
#include <string>
#include <vector>
namespace project
{
    // 一条链路由三个平级文件组成（后缀区分），归属关系写在 .rbt 里
    struct LinkFiles
    {
        std::string graph;       // *.logic    逻辑图（nodes + links；R1 前为 *.graph）
        std::string protocol;    // *.protocol 协议帧（= protocols[0]，兼容旧写法）
        std::vector<std::string> protocols;  // 图引用的全部协议（多协议时用）
        std::vector<std::string> inputs;     // 图引用的全部输入文件（多设备命名空间）
    };
    struct GraphEntry
    {
        std::string name;
        LinkFiles   files;
    };
    // .input 里的 source: 段——这条链路读哪一个【物理设备】。
    // 缺省 auto：有 GLFW/DirectInput 手柄就用它，否则用第一个在线 XInput 设备。
    // 注意：1 graph ↔ 1 gamepad 是硬约定；但【物理设备】允许被多条链路同时读（读共享）。
    struct PadSourceSpec
    {
        std::string kind = "auto";   // auto | xinput | dinput
        int         index = 0;       // xinput 槽位 / dinput 索引
    };
    struct StreamEntry
    {
        std::string name;
        std::string streamFile;
    };
    // ----------------------------------------------------------------------------
    // 图数据：与旧编辑器（LogicGraph）完全一致，只是不再套 graph_items 外壳
    //   ——一个 .logic 文件 = 一张图（旧格式一个文件可装多张；旧名 .graph 仍可读）
    // ----------------------------------------------------------------------------
    // 节点类型编号：与旧编辑器 NodeLibrary.h 的 NodeType 数字完全一致
    // （只列常用项，其余按数字原样保存/往返）
    enum NodeTypeId : int
    {
        kNodeAddSubMulDiv = 0,
        kNodeScaleBias = 1,
        kNodeClamp = 3,
        kNodeDeadZone = 12,
        kNodeCurve = 13,
        kNodeRisingEdge = 20,
        kNodeGlobalRead = 38,
        kNodeGlobalWrite = 39,
        kNodeKeySource = 44,
        kNodeConstValue = 45,
        kNodeCustomOutput = 46,
        kNodeLookupTable = 47,
        kNodeShortcut = 48,
        kNodeTriggerTable = 49,
        kNodeRxSource = 50,
    };
    // 节点（对应旧 EditorNode 的持久化字段）
    struct NodeDef
    {
        int         id = 0;
        int         type = 45;      // NodeType 数字（44 KeySource / 45 ConstValue / 1 ScaleBias / 3 Clamp / 13 Curve / 46 CustomOutput …）
        double      value = 0.0;
        std::string keyName;           // 44 KeySource 用
        int         opMode = 0;       // 四则/数学运算的算子
        std::string outputTarget;      // 46 CustomOutput 用
        int         commIndex = 0;
        int         globalVarId = -1;
        int         shortcutAction = -1;       // ShortcutTrigger: stable UiActionId
        int         shortcutSendIndex = -1;    // ShortcutTrigger: resolved flat TX frame index
        std::string shortcutProtocol;          // ShortcutTrigger: stable protocol name
        std::string shortcutFrame;             // ShortcutTrigger: stable frame name
        int         shortcutSendMode = 0;      // 0=Toggle, 1=One-Shot
        std::vector<double>      param;       // 旧格式固定 8 个
        std::vector<std::string> modeLabels;
        std::vector<double>      stateF;      // 旧格式 4 个
        std::vector<int> inputTypes;          // 引脚类型（PinType）
        std::vector<int> outputTypes;
        // 画布位置
        float posX = 0.0f;
        float posY = 0.0f;
    };
    // 连线（对应旧 EditorLink）
    struct LinkDef
    {
        int id = 0;
        int fromNode = 0;
        int fromPin = 0;
        int toNode = 0;
        int toPin = 0;
    };
    // 全局变量（对应旧 GlobalVar）
    struct GlobalVarDef
    {
        int         id = 0;
        std::string name;
        double      value = 0.0;
        int         type = 0;      // PinType
        bool        visible = false;
        std::vector<std::string> enumLabels;
    };
    // 被图引用的一份协议（各自带端点/速率；运行时每份一个发送器）
    struct ProtocolBound
    {
        std::string               key;           // 命名空间（文件名 stem）
        std::string               file;          // .protocol 相对路径
        std::string               sourcePath;    // .protocol 绝对路径（运行时使用）
        std::string               type = "raw";  // 顶层 type；raw 为内置帧协议
        hostprofile::Profile      profile;       // 内嵌在 .protocol 的 read / writable
        std::vector<proto::Frame> frames;        // 发送帧
        std::vector<proto::Frame> rxFrames;      // 接收帧
        std::string               transport = "udp";
        std::string               host;
        int                       remotePort = 0;
        int                       localPort = 0;
        int                       sendFreqHz = 100;
        int                       retryCount = 6;   // 旧字段，兼容读入
        int                       connectRetry = 3;
        int                       sendRetry = 1;
        std::string               comPort;
        int                       baudRate = 115200;
        int                       dataBits = 3;
        int                       stopBits = 0;
        int                       parity = 0;
    };
    // .input 字段解析（唯一实现：xbox/keyboard 用模板，custom 用文件里的列表）
    struct InputField
    {
        std::string key;        // 字段名
        std::string physical;   // 物理键（custom 才有意义）；固定类型 = key
        bool        analog = false;
    };
    // 读 .input：name / type / base / 字段表；失败返回 false
    bool LoadInputFields(const std::string& path,
        std::string& name, std::string& type, std::string& base,
        std::vector<InputField>& out);

// 输入模板：xbox / keyboard 的字段是定死的，custom 才由用户自定义
    //   xbox     → axes: LT RT LSX LSY RSX RSY；buttons: A B X Y LB RB LS RS VIEW MENU UP DOWN LEFT RIGHT
    //   keyboard → buttons: Key_A … Key_Z / Key_0 … Key_9 / 常用功能键
    void TemplateFields(const std::string& type, std::set<std::string>& axes,
        std::set<std::string>& buttons);

    // 一份输入（.input/.input）：每个文件一个设备命名空间前缀
    struct InputBound
    {
        std::string             file;
        std::string             name;                    // 设备名（"XBOX"）
        std::string             device = "xbox";         // 设备类型
          // 输入类型：xbox / keyboard / custom（custom 时用 templateName 选模板）
          std::string             inputType = "xbox";
          std::string             templateName = "xbox";
        PadSourceSpec           source;                  // 物理设备
        std::set<std::string>   axes;
        std::set<std::string>   buttons;
        std::map<std::string, std::string> physical;
    };
    // 只解析一份 .input（保存后增量刷新用）
    bool LoadInputBound(const std::string& path, InputBound& out);
    // 一条加载好的数传链路
    struct GraphBundle
    {
        std::string name;
        // 协议
        proto::Frame            frame;          // 第一条发送帧（兼容旧代码）
        std::vector<proto::Frame> frames;       // 全部发送帧（驱动按顺序每帧都发）
        std::vector<proto::Frame> rxFrames;     // 全部接收帧（驱动用它们匹配回包）
        // 多协议：图引用的全部协议（protocols[0] 与上面的旧字段保持一致，兼容旧运行时代码）
        std::vector<ProtocolBound> protocols;
        std::string             protocolName;
        std::string             protocolKey;    // 输出命名空间前缀（协议名，如 ROV）
        std::string             protocolType = "raw"; // protocols[0] 的 type，兼容旧单协议代码
        std::string             protocolPath;   // 当前协议线程对应的绝对 .protocol 路径
        std::string             transport = "udp";
        std::string             host;
        int                     remotePort = 0;
        int                     localPort = 0;
        int                     sendFreqHz = 100;
        int                     retryCount = 6;      // 旧字段，兼容读入
        int                     connectRetry = 3;
        int                     sendRetry = 1;
        // 串口参数（transport == "serial" 时用）
        std::string             comPort;
        int                     baudRate = 115200;
        int                     dataBits = 3;      // 0=5 1=6 2=7 3=8
        int                     stopBits = 0;      // 0=1 1=1.5 2=2
        int                     parity = 0;      // 0=None 1=Odd 2=Even 3=Mark 4=Space
        // 手柄
        std::string             protocolFile;
        std::string             graphFile;     // 逻辑图文件名（.logic；旧工程可能是 .graph）
        std::vector<InputBound> inputs;   // 全部输入；字段名 = 文件名.字段名
        // 节点图
        std::vector<NodeDef>      nodes;
        std::vector<LinkDef>      links;
        std::vector<GlobalVarDef> globals;
        // 校验结果
        std::vector<std::string> errors;      // 结构性问题（缺文件 / id 重复 / 连线悬空）
        std::vector<std::string> warnings;    // 名字引用问题（key / 字段不存在），不阻止加载
        int                      rows = 0;
        int                      bytes = 0;
        bool Ok() const { return errors.empty(); }
    };
    class Model
    {
    public:
        bool Load(const std::string& rbtPath);
        std::string SerializeManifest(const std::string& rbtPath = {}) const; // 只序列化清单
        void SetActiveStream(const std::string& name) { m_ActiveStream = name; }
        // 按 .rbt 里声明的路径加载某条数传链路
        bool LoadGraph(const std::string& name, GraphBundle& out) const;
        const std::string& Name() const { return m_Name; }
        void SetName(const std::string& name) { m_Name = name; }
        const std::string& Dir() const { return m_Dir; }
        const std::string& ActiveGraph() const { return m_ActiveGraph; }
        void SetActiveGraph(const std::string& name) { m_ActiveGraph = name; }
        // .video（R3）：视频节点图文件（相对 .rbt 的路径；空 = 没有）
        const std::string& VideoFile() const { return m_VideoFile; }
        void SetVideoFile(const std::string& f) { m_VideoFile = f; }
        const std::vector<GraphEntry>& Graphs() const { return m_Graphs; }
        std::vector<GraphEntry>& GraphsMutable() { return m_Graphs; }   // 链路增删改（Sidebar 用）
        const std::vector<StreamEntry>& Streams() const { return m_Streams; }
        std::vector<StreamEntry>& StreamsMutable() { return m_Streams; }
        const std::vector<std::string>& Errors() const { return m_Errors; }
    private:
        std::string                m_Name;
        std::string                m_Dir;
        std::string                m_ActiveGraph;
        std::string                m_ActiveStream;
        std::string                m_VideoFile;
        std::vector<GraphEntry>    m_Graphs;
        std::vector<StreamEntry>   m_Streams;
        std::vector<std::string>   m_Errors;
    };
    // ---- 链路约定校验（1 graph ↔ 1 gamepad；物理设备允许读共享） ----
    // 检查：gamepad 必填且只能被一条链路引用、protocol+endpoint 不冲突。
    // 有 error 时该工程不应启动任何链路；warning 只提示。
    void ValidatePipelines(const std::vector<GraphBundle>& bundles,
        std::vector<std::string>& errors,
        std::vector<std::string>& warnings);
    // ---- 单个 .logic 文件的读写（画布编辑器用；不做协议/手柄校验） ----
    // ---- 单个 .logic 文件的读写（一张图一个文件） ----
    // 也接受旧 .rgraph（graph_items + editor_yaml 外壳），读时自动拆壳。
    bool LoadGraphFile(const std::string& path, GraphBundle& out, std::vector<std::string>& errors);
    // 图 JSON/YAML 字符串互转（驱动线程把 bundle 灌进 LogicGraph 用）
    std::string GraphToYaml(const GraphBundle& g);
    bool        GraphFromYaml(const std::string& yamlStr, GraphBundle& out, std::vector<std::string>& errors);
} // namespace project
