#pragma once
// ==========================================================================
// Protocol.h — 协议模型（一个文件 = 一个 comm：连接 + 发送帧 + 接收帧）
// --------------------------------------------------------------------------
// comm:   link(transport,host,ports,freq,retry) / serial(com,baud,...) /
//         send[] / recv[]
// frame:  name / dir / enabled / big_endian / fields
// field:  name / type / source / default / value / compute / cover /
//         unit / visible / group / range / scale / offset / bit
// ==========================================================================
#include "ValueSpec.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>
namespace proto
{
    enum class ScalarType { U8, U16, U32, I8, I16, I32, F32, F64, Bool, Bytes };
    using EnumOption = value::EnumOption;
    // 校验类型（与旧 ChecksumType 数值一致）
    enum ChecksumTypeId : int { kCsNone = 0, kCsSum8 = 1, kCsXor8 = 2, kCsCrc16 = 3, kCsCrc16Xmodem = 4 };
    // 字段值的来源：固定值 / 计算值 / 可写值。
    // raw 协议不再区分 Runtime：原先的 runtime 字段统一归入 writable。
    enum class FieldSource { Fixed = 0, Computed = 1, Writable = 2 };
    enum class FieldCompute { None = 0, Length = 1, Sum8 = 2, Xor8 = 3, Crc16 = 4, Crc16Xmodem = 5 };
    enum class FieldCover { Payload = 0, AllPrevious = 1 };
    int  ScalarSize(ScalarType t);
    const char* ScalarName(ScalarType t);
    bool ParseScalarType(const std::string& s, ScalarType& out);
    const char* FieldSourceName(FieldSource s);
    const char* FieldComputeName(FieldCompute c);
    const char* FieldCoverName(FieldCover c);

    // 一行字段
    struct FieldRow : value::ValueSpec
    {
        std::string name;
        std::string group;
        bool        visible = true;
        double      fixValue = 0.0;        // Fixed 字段的固定值
        double      defaultValue = 0.0;   // Writable：未写入时的初值
        std::vector<int> rawData;          // Fixed 字节（type: bytes 时使用）
        ScalarType  scalar = ScalarType::F32;
        FieldSource source = FieldSource::Writable;
        FieldCompute compute = FieldCompute::None;
        FieldCover  cover = FieldCover::Payload;
        // 插件协议字段：宿主侧别名变换。插件只返回协议原始值，
        // 宿主可按声明做线性换算或取位，避免把语义换算写进插件。
        double      scale = 1.0;
        double      offset = 0.0;
        int         bit = -1;
    };
    // 一帧
    struct Frame
    {
        std::string name;
        std::string message;               // 插件协议：对应的协议消息名；空 = raw 字节帧
        std::string dir;                   // TX / RX
        bool        enabled = true;
        bool        bigEndian = false;
        std::vector<FieldRow> fields;
    };
    // 连接参数（旧 RobotComm）
    struct LinkConfig
    {
        std::string transport = "udp";     // udp / tcp / serial
        std::string host;
        int remotePort = 0;
        int localPort = 0;
        int sendFreqHz = 100;
        int retryCount = 6;      // 旧字段：兼容读入，语义等同 connectRetry
        int connectRetry = 3;    // 连接总尝试次数
        int sendRetry = 1;       // 单帧发送次数
        std::string comPort;
        int baudRate = 115200;
        int dataBits = 3;
        int stopBits = 0;
        int parity = 0;
    };
    class Model
    {
    public:
        // ---- 读写 ----
        bool Load(const std::string& path);
        // 序列化到字符串（撤销/重做用）
        std::string Serialize() const;
        bool        Deserialize(const std::string& yaml);
        // 单帧复制/粘贴（剪贴板）
        std::string SerializeFrame(const Frame& f) const;
        bool        DeserializeFrame(const std::string& yaml, Frame& out) const;
        // ---- 查询 ----
        const std::vector<Frame>& Frames() const { return m_Frames; }
        std::vector<Frame>& Frames() { return m_Frames; }
        const std::vector<std::string>& Errors() const { return m_Errors; }
        const LinkConfig& Link() const { return m_Link; }
        LinkConfig& Link() { return m_Link; }
        static int RowSize(const FieldRow& r);
        static int RowOffset(const Frame& f, int index);   // 行起点偏移（含 fixed/computed 行）
        static int FrameSize(const Frame& f);              // 整帧字节数
        static int PayloadSize(const Frame& f);            // runtime 字段字节数
        static std::vector<int> HeaderBytes(const Frame& f); // 第一段 fixed 字节
        // ---- 名字表（给外部文件/UI/调试） ----
        std::string DumpFrame(const Frame& f) const;
        // ---- 编码：名字 → 值（command + header + 字段 + 可选长度/校验 + tail） ----
        bool Encode(const Frame& f, const std::map<std::string, double>& values,
            std::vector<uint8_t>& out) const;
        // ---- 解码：一整帧字节 → 字段值（键 = 帧名.字段名），匹配/校验失败返回 false ----
        bool Decode(const Frame& f, const std::vector<uint8_t>& bytes,
            std::map<std::string, double>& values) const;
        // ---- 片段 ----
        struct InsertOptions
        {
            int indexFrom = 0;
            int indexTo = -1;       // < indexFrom → 不替换 {i}
            int at = -1;       // -1 = 追加到末尾
            std::vector<std::string> onlyNames;
        };
        bool InsertFragment(int frameIndex, const std::string& yaml,
            const InsertOptions& opt, std::string& err);
        static bool ParseFragment(const std::string& yaml,
            std::vector<FieldRow>& rows, std::string& err);
        // ---- 校验 ----
        bool Validate() const;
        bool HasName(const Frame& f, const std::string& name) const;
    private:
        std::vector<Frame> m_Frames;
        std::vector<std::string> m_Errors;
        LinkConfig  m_Link;
    };
} // namespace proto

// ==========================================================================
// hostprofile — 宿主协议暴露配置
// --------------------------------------------------------------------------
// typed `.protocol` 顶层的 read / writable 保存宿主选择：引用插件协议字典里
// 的消息字段/命令参数，以及宿主侧的别名、单位换算和位提取。
// 这里没有字节布局/帧头/校验/偏移。
// ==========================================================================
namespace hostprofile
{
    struct FixedValue
    {
        enum Kind { Number = 0, Text = 1, Bytes = 2 };
        std::string field;
        Kind kind = Number;
        double number = 0.0;
        std::string text;
        std::vector<uint8_t> bytes;
    };

    struct ReadField
    {
        std::string message;
        std::string field;
        std::string group;   // 空 = message
        std::string name;    // 空 = field
        std::string unit;    // 空 = 使用字典单位
        double scale = 1.0;
        double offset = 0.0;
        int bit = -1;
        std::string HostId() const
        {
            return (group.empty() ? message : group) + "." +
                (name.empty() ? field : name);
        }
    };

    struct WritableField
    {
        std::string name;       // 宿主字段名；空 = field
        std::string command;    // MAV_CMD_*；与 message 二选一
        std::string message;    // 直接发送的协议消息；command 为空时使用
        std::string field;      // 命令参数名或消息字段名
        double defaultValue = 0.0;
        std::vector<FixedValue> fixed;
        std::string HostId() const { return name.empty() ? field : name; }
    };

    struct Profile
    {
        std::vector<ReadField> read;
        std::vector<WritableField> writable;
    };

    // 从完整 .protocol 文件解析顶层 read / writable；忽略 comm/type/插件设置。
    bool LoadFromProtocol(const std::string& protocolPath, Profile& out,
        std::string* error = nullptr);
    std::string Serialize(const Profile& profile);
    bool Deserialize(const std::string& yaml, Profile& out,
        std::string* error = nullptr);
}
