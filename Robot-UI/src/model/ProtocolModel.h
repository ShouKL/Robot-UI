// ============================================================================
// File   : Robot-UI/src/model/ProtocolModel.h
// Module : Model / Protocol
// Brief  : 定义协议帧、字段与链路结构及 proto::Model、hostprofile 接口
// Details:
//   - 在 proto 中定义 ScalarType、FieldRow、Frame 与 LinkConfig 描述协议帧结构
//   - 声明 proto::Model 提供帧布局计算、二进制编解码、YAML 读写与片段插入校验
//   - 在 hostprofile 中定义 ReadField、WritableField、Profile 及配置读写函数
// ============================================================================
#pragma once

#include "model/ValueSpec.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>
// 定义通信协议帧结构、字段属性、链路配置与模型编解码接口
namespace proto
{
    // ----------------------------------------------------------------------------
    // 基础枚举与类型辅助
    // ----------------------------------------------------------------------------
    // 标识协议字段支持的标量数值与原始字节数组类型
    enum class ScalarType { U8, U16, U32, I8, I16, I32, F32, F64, Bool, Bytes };
    using EnumOption = value::EnumOption;
    // 定义帧校验算法对应的数值标识枚举
    enum ChecksumTypeId : int { kCsNone = 0, kCsSum8 = 1, kCsXor8 = 2, kCsCrc16 = 3, kCsCrc16Xmodem = 4 };
    // 区分字段数据来源为固定常量、自动计算或外部可写
    enum class FieldSource { Fixed = 0, Computed = 1, Writable = 2 };
    // 定义自动计算字段支持的长度统计与校验和算法
    enum class FieldCompute { None = 0, Length = 1, Sum8 = 2, Xor8 = 3, Crc16 = 4, Crc16Xmodem = 5 };
    // 指定长度或校验计算所覆盖的字节范围模式
    enum class FieldCover { Payload = 0, AllPrevious = 1 };

    // ----------------------------------------------------------------------------
    // 标量尺寸与枚举名称转换
    // ----------------------------------------------------------------------------
    int  ScalarSize(ScalarType t);
    const char* ScalarName(ScalarType t);
    // 将文本形式的标量类型名称解析为对应的 ScalarType 枚举
    bool ParseScalarType(const std::string& s, ScalarType& out);
    const char* FieldSourceName(FieldSource s);
    const char* FieldComputeName(FieldCompute c);
    const char* FieldCoverName(FieldCover c);

    // ----------------------------------------------------------------------------
    // 协议帧与链路配置数据结构
    // ----------------------------------------------------------------------------
    // 描述单个协议字段的内存布局、数据源、校验属性与缩放参数
    struct FieldRow : value::ValueSpec
    {
        std::string name;
        std::string group;
        bool        visible = true;
        double      fixValue = 0.0;
        double      defaultValue = 0.0;
        std::vector<int> rawData;
        ScalarType  scalar = ScalarType::F32;
        FieldSource source = FieldSource::Writable;
        FieldCompute compute = FieldCompute::None;
        FieldCover  cover = FieldCover::Payload;
        double      scale = 1.0;
        double      offset = 0.0;
        int         bit = -1;
    };
    // 描述完整收发帧的元信息、字节序及有序字段列表
    struct Frame
    {
        std::string name;
        std::string message;
        std::string dir;
        bool        enabled = true;
        bool        bigEndian = false;
        std::vector<FieldRow> fields;
    };
    // 保存 UDP 或串口通信链路参数、收发频率及重试策略
    struct LinkConfig
    {
        std::string transport = "udp";
        std::string host;
        int remotePort = 0;
        int localPort = 0;
        int sendFreqHz = 100;
        int retryCount = 6;
        int connectRetry = 3;
        int sendRetry = 1;
        std::string comPort;
        int baudRate = 115200;
        int dataBits = 3;
        int stopBits = 0;
        int parity = 0;
    };

    // ----------------------------------------------------------------------------
    // 协议模型管理与编解码接口
    // ----------------------------------------------------------------------------
    // 管理协议帧列表与链路配置，提供 YAML 序列化、帧编解码与校验能力
    class Model
    {
    public:
        // 从指定路径加载协议模型定义并记录加载错误
        bool Load(const std::string& path);
        // 将当前协议模型与链路配置序列化为 YAML 字符串
        std::string Serialize() const;
        // 解析 YAML 文本并覆盖加载当前协议帧与链路配置
        bool        Deserialize(const std::string& yaml);
        // 将单个 Frame 结构序列化为 YAML 片段文本
        std::string SerializeFrame(const Frame& f) const;
        // 从 YAML 文本解析单个 Frame 定义并写入输出参数
        bool        DeserializeFrame(const std::string& yaml, Frame& out) const;
        const std::vector<Frame>& Frames() const { return m_Frames; }
        std::vector<Frame>& Frames() { return m_Frames; }
        const std::vector<std::string>& Errors() const { return m_Errors; }
        const LinkConfig& Link() const { return m_Link; }
        LinkConfig& Link() { return m_Link; }

        // ----------------------------------------------------------------------------
        // 帧布局计算与二进制编解码
        // ----------------------------------------------------------------------------
        // 计算单个字段行在二进制帧中所占用的字节长度
        static int RowSize(const FieldRow& r);
        // 计算指定索引字段在 Frame 内的起始字节偏移量
        static int RowOffset(const Frame& f, int index);
        // 累加所有字段尺寸并返回整帧的二进制总字节数
        static int FrameSize(const Frame& f);
        // 计算指定 Frame 内载荷部分的字节大小
        static int PayloadSize(const Frame& f);
        // 获取帧头部固定字节序列的字节值列表
        static std::vector<int> HeaderBytes(const Frame& f);
        // 将 Frame 的结构与字段信息格式化为可读文本
        std::string DumpFrame(const Frame& f) const;
        // 按字段定义与映射值编码生成完整的二进制帧字节流
        bool Encode(const Frame& f, const std::map<std::string, double>& values,
            std::vector<uint8_t>& out) const;
        // 依据帧结构定义从二进制字节流解码还原各字段物理值
        bool Decode(const Frame& f, const std::vector<uint8_t>& bytes,
            std::map<std::string, double>& values) const;

        // ----------------------------------------------------------------------------
        // 片段插入与协议校验
        // ----------------------------------------------------------------------------
        // 指定 YAML 字段片段插入目标帧时的切片范围与名称过滤条件
        struct InsertOptions
        {
            int indexFrom = 0;
            int indexTo = -1;
            int at = -1;
            std::vector<std::string> onlyNames;
        };
        // 解析 YAML 片段并按 InsertOptions 插入到指定帧中
        bool InsertFragment(int frameIndex, const std::string& yaml,
            const InsertOptions& opt, std::string& err);
        // 将 YAML 片段文本解析为 FieldRow 列表并返回错误信息
        static bool ParseFragment(const std::string& yaml,
            std::vector<FieldRow>& rows, std::string& err);
        // 校验当前协议模型中所有帧与字段定义的合法性
        bool Validate() const;
        // 检查指定帧内是否已存在同名字段
        bool HasName(const Frame& f, const std::string& name) const;
    private:
        std::vector<Frame> m_Frames;
        std::vector<std::string> m_Errors;
        LinkConfig  m_Link;
    };
}

// ----------------------------------------------------------------------------
// 上位机配置文件模型
// ----------------------------------------------------------------------------
// 定义上位机读写点位配置文件数据结构与加载序列化接口
namespace hostprofile
{
    // 表示写命令触发时需随帧附带的固定字段值定义
    struct FixedValue
    {
        enum Kind { Number = 0, Text = 1, Bytes = 2 };
        std::string field;
        Kind kind = Number;
        double number = 0.0;
        std::string text;
        std::vector<uint8_t> bytes;
    };

    // 描述上位机只读遥测点位与协议字段及换算参数的映射
    struct ReadField
    {
        std::string message;
        std::string field;
        std::string group;
        std::string name;
        std::string unit;
        double scale = 1.0;
        double offset = 0.0;
        int bit = -1;
        std::string HostId() const
        {
            return (group.empty() ? message : group) + "." +
                (name.empty() ? field : name);
        }
    };

    // 描述上位机可写控制点位关联的命令名、目标字段及附带固定值
    struct WritableField
    {
        std::string name;
        std::string command;
        std::string message;
        std::string field;
        double defaultValue = 0.0;
        std::vector<FixedValue> fixed;
        std::string HostId() const { return name.empty() ? field : name; }
    };

    // 聚合上位机配置文件中的只读与可写点位集合
    struct Profile
    {
        std::vector<ReadField> read;
        std::vector<WritableField> writable;
    };

    // 从协议文件加载并提取构建上位机 Profile 配置
    bool LoadFromProtocol(const std::string& protocolPath, Profile& out,
        std::string* error = nullptr);
    // 将上位机 Profile 结构序列化为 YAML 配置文本
    std::string Serialize(const Profile& profile);
    // 从 YAML 文本反序列化上位机 Profile 配置
    bool Deserialize(const std::string& yaml, Profile& out,
        std::string* error = nullptr);
}
