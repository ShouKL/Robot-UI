// ============================================================================
// File   : Robot-UI/src/model/ProjectModel.h
// Module : Model / Project
// Brief  : 定义工程清单、绑定配置、GraphBundle 模型及 project::Model
// Details:
//   - 定义 GraphEntry、ProtocolBound、InputBound、NodeDef 等项目与链路绑定结构
//   - 定义 GraphBundle 聚合单条链路的协议帧、通信参数、输入设备与节点图数据
//   - 声明 project::Model 类及 ValidatePipelines、GraphToYaml、LoadGraphFile 函数
// ============================================================================
#pragma once

#include "model/ProtocolModel.h"
#include <map>
#include <set>
#include <string>
#include <vector>
// 定义工程清单、逻辑图节点、输入协议绑定及管线校验数据模型
namespace project
{
    // ----------------------------------------------------------------------------
    // 工程引用与图节点基础数据结构
    // ----------------------------------------------------------------------------
    // 描述单条链路引用的逻辑图、协议及输入配置文件路径集合
    struct LinkFiles
    {
        std::string graph;
        std::string protocol;
        std::vector<std::string> protocols;
        std::vector<std::string> inputs;
    };
    // 工程清单中单条命名链路及其关联文件入口描述
    struct GraphEntry
    {
        std::string name;
        LinkFiles   files;
    };
    // 手柄或输入设备的来源类型与设备索引匹配规则
    struct PadSourceSpec
    {
        std::string kind = "auto";
        int         index = 0;
    };
    // 视频流名称与对应流配置文件路径条目
    struct StreamEntry
    {
        std::string name;
        std::string streamFile;
    };
    // 逻辑图节点类型枚举，对应节点序列化与运行期分发标识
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
    // 逻辑图单个节点的配置参数、端口类型、快捷发送及画布坐标定义
    struct NodeDef
    {
        int         id = 0;
        int         type = 45;
        double      value = 0.0;
        std::string keyName;
        int         opMode = 0;
        std::string outputTarget;
        int         commIndex = 0;
        int         globalVarId = -1;
        int         shortcutAction = -1;
        int         shortcutSendIndex = -1;
        std::string shortcutProtocol;
        std::string shortcutFrame;
        int         shortcutSendMode = 0;
        std::vector<double>      param;
        std::vector<std::string> modeLabels;
        std::vector<double>      stateF;
        std::vector<int> inputTypes;
        std::vector<int> outputTypes;
        float posX = 0.0f;
        float posY = 0.0f;
    };
    // 逻辑图节点间单条有向连线的源与目标引脚索引描述
    struct LinkDef
    {
        int id = 0;
        int fromNode = 0;
        int fromPin = 0;
        int toNode = 0;
        int toPin = 0;
    };
    // 工程内共享全局变量的定义、初始值、可见性及枚举标签
    struct GlobalVarDef
    {
        int         id = 0;
        std::string name;
        double      value = 0.0;
        int         type = 0;
        bool        visible = false;
        std::vector<std::string> enumLabels;
    };

    // ----------------------------------------------------------------------------
    // 协议与输入设备绑定定义
    // ----------------------------------------------------------------------------
    // 绑定到链路的单个协议实例及其收发帧与传输通道配置
    struct ProtocolBound
    {
        std::string               key;
        std::string               file;
        std::string               sourcePath;
        std::string               type = "raw";
        hostprofile::Profile      profile;
        std::vector<proto::Frame> frames;
        std::vector<proto::Frame> rxFrames;
        std::string               transport = "udp";
        std::string               host;
        int                       remotePort = 0;
        int                       localPort = 0;
        int                       sendFreqHz = 100;
        int                       retryCount = 6;
        int                       connectRetry = 3;
        int                       sendRetry = 1;
        std::string               comPort;
        int                       baudRate = 115200;
        int                       dataBits = 3;
        int                       stopBits = 0;
        int                       parity = 0;
    };
    // 单个输入字段的逻辑键名、物理映射与模拟量标志
    struct InputField
    {
        std::string key;
        std::string physical;
        bool        analog = false;
    };
    // 从输入配置文件加载设备元信息与输入字段映射列表
    bool LoadInputFields(const std::string& path,
        std::string& name, std::string& type, std::string& base,
        std::vector<InputField>& out);

    // 根据设备类型填充默认模板轴与按键键名集合
    void TemplateFields(const std::string& type, std::set<std::string>& axes,
        std::set<std::string>& buttons);

    // 已绑定的输入设备配置，包含轴、按键集合及物理按键映射
    struct InputBound
    {
        std::string             file;
        std::string             name;
        std::string             device = "xbox";
          std::string             inputType = "xbox";
          std::string             templateName = "xbox";
        PadSourceSpec           source;
        std::set<std::string>   axes;
        std::set<std::string>   buttons;
        std::map<std::string, std::string> physical;
    };
    // 读取并解析输入配置文件为完整的 InputBound 结构
    bool LoadInputBound(const std::string& path, InputBound& out);

    // ----------------------------------------------------------------------------
    // 聚合链路包与工程模型
    // ----------------------------------------------------------------------------
    // 单条链路的完整运行时聚合包，汇总协议、输入、图结构及校验结果
    struct GraphBundle
    {
        std::string name;
        proto::Frame            frame;
        std::vector<proto::Frame> frames;
        std::vector<proto::Frame> rxFrames;
        std::vector<ProtocolBound> protocols;
        std::string             protocolName;
        std::string             protocolKey;
        std::string             protocolType = "raw";
        std::string             protocolPath;
        std::string             transport = "udp";
        std::string             host;
        int                     remotePort = 0;
        int                     localPort = 0;
        int                     sendFreqHz = 100;
        int                     retryCount = 6;
        int                     connectRetry = 3;
        int                     sendRetry = 1;
        std::string             comPort;
        int                     baudRate = 115200;
        int                     dataBits = 3;
        int                     stopBits = 0;
        int                     parity = 0;
        std::string             protocolFile;
        std::string             graphFile;
        std::vector<InputBound> inputs;
        std::vector<NodeDef>      nodes;
        std::vector<LinkDef>      links;
        std::vector<GlobalVarDef> globals;
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        int                      rows = 0;
        int                      bytes = 0;
        bool Ok() const { return errors.empty(); }
    };
    // 工程主模型，负责加载解析 rbt 清单、管理链路流配置与序列化
    class Model
    {
    public:
        // 从指定工程清单路径加载工程元数据、链路及流列表，失败信息写入 Errors
        bool Load(const std::string& rbtPath);
        // 将当前工程状态序列化为 YAML 清单文本，rbtPath 用于推导默认逻辑图名
        std::string SerializeManifest(const std::string& rbtPath = {}) const;
        void SetActiveStream(const std::string& name) { m_ActiveStream = name; }
        // 按名称加载指定链路对应的协议、输入及逻辑图至 GraphBundle
        bool LoadGraph(const std::string& name, GraphBundle& out) const;
        const std::string& Name() const { return m_Name; }
        void SetName(const std::string& name) { m_Name = name; }
        const std::string& Dir() const { return m_Dir; }
        const std::string& ActiveGraph() const { return m_ActiveGraph; }
        void SetActiveGraph(const std::string& name) { m_ActiveGraph = name; }
        const std::string& VideoFile() const { return m_VideoFile; }
        void SetVideoFile(const std::string& f) { m_VideoFile = f; }
        const std::vector<GraphEntry>& Graphs() const { return m_Graphs; }
        std::vector<GraphEntry>& GraphsMutable() { return m_Graphs; }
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

    // ----------------------------------------------------------------------------
    // 管线校验与图文件序列化接口
    // ----------------------------------------------------------------------------
    // 跨链路校验输出端口冲突与空输入配置，分别输出错误与告警
    void ValidatePipelines(const std::vector<GraphBundle>& bundles,
        std::vector<std::string>& errors,
        std::vector<std::string>& warnings);
    // 从文件读取并解析单个逻辑图至 GraphBundle
    bool LoadGraphFile(const std::string& path, GraphBundle& out, std::vector<std::string>& errors);
    // 将 GraphBundle 的节点、连线与全局变量导出为 YAML 字符串
    std::string GraphToYaml(const GraphBundle& g);
    // 从 YAML 字符串反序列化逻辑图数据并收集格式错误
    bool        GraphFromYaml(const std::string& yamlStr, GraphBundle& out, std::vector<std::string>& errors);
}
