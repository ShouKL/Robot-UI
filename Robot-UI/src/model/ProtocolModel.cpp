// ============================================================================
// File   : Robot-UI/src/model/ProtocolModel.cpp
// Module : Model / Protocol
// Brief  : 实现 proto::Model 帧编解码、YAML 读写及 hostprofile 序列化
// Details:
//   - 实现 ScalarSize、RowOffset、FrameSize、PayloadSize 等字段布局与校验和计算
//   - 实现 Model::Encode/Decode 完成字节序转换、定值写入与长度/CRC 校验
//   - 提供协议与片段 YAML 解析、索引展开插入、Validate 检查及 hostprofile 读写
// ============================================================================
#include "model/ProtocolModel.h"
#include "core/StringUtil.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
// 协议模型命名空间，涵盖标量类型转换、帧布局计算、YAML 读写与校验和
namespace proto
{
    namespace fs = std::filesystem;

    // ----------------------------------------------------------------------------
    // 标量与枚举类型映射区
    // ----------------------------------------------------------------------------
    int ScalarSize(ScalarType t)
    {
        switch (t)
        {
        case ScalarType::U8:
        case ScalarType::I8:
        case ScalarType::Bool: return 1;
        case ScalarType::U16:
        case ScalarType::I16:  return 2;
        case ScalarType::U32:
        case ScalarType::I32:
        case ScalarType::F32:  return 4;
        case ScalarType::F64:  return 8;
        case ScalarType::Bytes: return 0;
        }
        return 0;
    }
    const char* ScalarName(ScalarType t)
    {
        switch (t)
        {
        case ScalarType::U8:   return "u8";
        case ScalarType::U16:  return "u16";
        case ScalarType::U32:  return "u32";
        case ScalarType::I8:   return "i8";
        case ScalarType::I16:  return "i16";
        case ScalarType::I32:  return "i32";
        case ScalarType::F32:  return "f32";
        case ScalarType::F64:  return "f64";
        case ScalarType::Bool: return "bool";
        case ScalarType::Bytes: return "bytes";
        }
        return "f32";
    }
    bool ParseScalarType(const std::string& s, ScalarType& out)
    {
        if (s == "u8") { out = ScalarType::U8;   return true; }
        if (s == "u16") { out = ScalarType::U16;  return true; }
        if (s == "u32") { out = ScalarType::U32;  return true; }
        if (s == "i8") { out = ScalarType::I8;   return true; }
        if (s == "i16") { out = ScalarType::I16;  return true; }
        if (s == "i32") { out = ScalarType::I32;  return true; }
        if (s == "f32") { out = ScalarType::F32;  return true; }
        if (s == "f64") { out = ScalarType::F64;  return true; }
        if (s == "bool") { out = ScalarType::Bool; return true; }
        if (s == "bytes") { out = ScalarType::Bytes; return true; }
        return false;
    }
    const char* FieldSourceName(FieldSource s)
    {
        switch (s)
        {
        case FieldSource::Fixed:    return "fixed";
        case FieldSource::Computed: return "computed";
        case FieldSource::Writable: return "writable";
        default:                    return "writable";
        }
    }
    const char* FieldComputeName(FieldCompute c)
    {
        switch (c)
        {
        case FieldCompute::Length:       return "length";
        case FieldCompute::Sum8:         return "sum8";
        case FieldCompute::Xor8:         return "xor8";
        case FieldCompute::Crc16:        return "crc16";
        case FieldCompute::Crc16Xmodem:  return "crc16_xmodem";
        default:                         return "none";
        }
    }
    const char* FieldCoverName(FieldCover c)
    {
        return c == FieldCover::AllPrevious ? "all_previous" : "payload";
    }

    // ----------------------------------------------------------------------------
    // 帧字段布局与尺寸计算
    // ----------------------------------------------------------------------------
    // 计算单个字段所占字节数，优先使用 rawData 长度，否则按标量类型计算
    int Model::RowSize(const FieldRow& r)
    {
        if (!r.rawData.empty())
            return (int)r.rawData.size();
        if (r.source == FieldSource::Computed || r.scalar == ScalarType::Bytes)
            return ScalarSize(r.scalar);
        return ScalarSize(r.scalar);
    }
    // 累加指定字段索引之前所有字段的字节数，返回该字段在帧内的字节偏移
    int Model::RowOffset(const Frame& f, int index)
    {
        int off = 0;
        for (int i = 0; i < index && i < (int)f.fields.size(); ++i)
            off += RowSize(f.fields[i]);
        return off;
    }
    // 累加帧内全部字段长度，返回完整协议帧的总字节数
    int Model::FrameSize(const Frame& f)
    {
        int n = 0;
        for (const auto& r : f.fields)
            n += RowSize(r);
        return n;
    }
    // 判断 Fixed 字段是否属于 header、cmd、command 或 tail 结构固定字段
    static bool IsStructuralFixed(const FieldRow& r)
    {
        if (r.source != FieldSource::Fixed)
            return false;
        const std::string n = rui::ToLower(r.name);
        return n == "header" || n == "cmd" || n == "command" || n == "tail";
    }
    // 判断指定索引字段是否计入载荷区，包含 Writable 及非结构性 Fixed 字段
    static bool IsPayloadRow(const Frame& f, int index)
    {
        if (index < 0 || index >= (int)f.fields.size())
            return false;
        const FieldRow& r = f.fields[index];
        if (r.source == FieldSource::Writable)
            return true;
        if (r.source == FieldSource::Fixed)
            return !IsStructuralFixed(r);
        return false;
    }
    // 统计帧内所有属于载荷区的字段字节数总和
    int Model::PayloadSize(const Frame& f)
    {
        int n = 0;
        for (int i = 0; i < (int)f.fields.size(); ++i)
            if (IsPayloadRow(f, i))
                n += RowSize(f.fields[i]);
        return n;
    }
    // 查找帧首部连续前缀中首个含 rawData 的 Fixed 字段字节序列作为帧头
    std::vector<int> Model::HeaderBytes(const Frame& f)
    {
        for (const auto& r : f.fields)
        {
            if (r.source == FieldSource::Fixed && !r.rawData.empty())
                return r.rawData;
            // 遇到未配置 rawData 的 Fixed 或 Computed 字段时立即停止帧头搜索
            if (r.source != FieldSource::Writable)
                break;
        }
        return {};
    }
    static int ChecksumBytes(int cs)
    {
        if (cs == kCsNone) return 0;
        if (cs == kCsCrc16 || cs == kCsCrc16Xmodem) return 2;
        return 1;
    }

    // ----------------------------------------------------------------------------
    // YAML 解析与文件加载
    // ----------------------------------------------------------------------------
    static std::vector<int> ReadIntSeq(const YAML::Node& n)
    {
        std::vector<int> out;
        if (n && n.IsSequence())
            for (const auto& x : n)
                out.push_back(x.as<int>());
        return out;
    }
    // 从 YAML 节点解析单个字段配置并校验 name 与标量类型，失败时写入 err
    static FieldRow ParseRow(const YAML::Node& n, std::string& err)
    {
        FieldRow r;
        err.clear();
        if (!n["name"])
        {
            err = "字段缺少 name";
            return r;
        }
        r.name = n["name"].as<std::string>();
        if (n["group"])       r.group = n["group"].as<std::string>();
        if (n["visible"])     r.visible = n["visible"].as<bool>();
        if (n["type"])
        {
            const std::string t = n["type"].as<std::string>();
            if (!ParseScalarType(t, r.scalar))
            {
                err = "未知类型: " + t;
                return r;
            }
        }
        if (n["unit"])        r.unit = n["unit"].as<std::string>();
        if (n["source"])
        {
            const std::string src = n["source"].as<std::string>();
            if (src == "fixed")         r.source = FieldSource::Fixed;
            else if (src == "computed") r.source = FieldSource::Computed;
            else                        r.source = FieldSource::Writable;
        }
        if (n["compute"])
        {
            const std::string c = n["compute"].as<std::string>();
            r.source = FieldSource::Computed;
            // length 仅在未指定 type 时默认 U16，其余校验类型强制覆盖标量类型
            if (c == "length")            { r.compute = FieldCompute::Length; if (!n["type"]) r.scalar = ScalarType::U16; }
            else if (c == "sum8")         { r.compute = FieldCompute::Sum8; r.scalar = ScalarType::U8; }
            else if (c == "xor8")         { r.compute = FieldCompute::Xor8; r.scalar = ScalarType::U8; }
            else if (c == "crc16")        { r.compute = FieldCompute::Crc16; r.scalar = ScalarType::U16; }
            else if (c == "crc16_xmodem") { r.compute = FieldCompute::Crc16Xmodem; r.scalar = ScalarType::U16; }
        }
        if (n["cover"])
            r.cover = (n["cover"].as<std::string>() == "all_previous")
                ? FieldCover::AllPrevious : FieldCover::Payload;
        // 长度计算字段强制限定覆盖范围为 payload，忽略外部 cover 配置
        if (r.compute == FieldCompute::Length)
            r.cover = FieldCover::Payload;
        if (n["default"])
            r.defaultValue = n["default"].as<double>();
        if (n["value"])
        {
            if (n["value"].IsSequence())
                r.rawData = ReadIntSeq(n["value"]);
            else
                r.fixValue = n["value"].as<double>();
        }
        if (n["visible"])
            r.visible = n["visible"].as<bool>();
        // 未显式配置 visible 时，Fixed 与 Computed 字段默认不在界面显示
        else if (r.source != FieldSource::Writable)
            r.visible = false;
        if (n["enum"])
        {
            const YAML::Node en = n["enum"];
            // 同时兼容键值映射 map 与含 value/label 对象的序列 sequence 两种 enum 格式
            if (en.IsMap())
            {
                for (auto it = en.begin(); it != en.end(); ++it)
                {
                    EnumOption opt;
                    try { opt.value = it->first.as<int>(); }
                    catch (...) { continue; }
                    opt.label = it->second.as<std::string>();
                    if (!opt.label.empty())
                        r.enums.push_back(std::move(opt));
                }
            }
            else if (en.IsSequence())
            {
                for (const auto& one : en)
                {
                    EnumOption opt;
                    if (one["value"]) opt.value = one["value"].as<int>();
                    if (one["label"]) opt.label = one["label"].as<std::string>();
                    if (!opt.label.empty())
                        r.enums.push_back(std::move(opt));
                }
            }
        }
        if (n["true_label"])  r.trueLabel = n["true_label"].as<std::string>();
        if (n["false_label"]) r.falseLabel = n["false_label"].as<std::string>();
        if (n["step"])        r.step = n["step"].as<double>();
        if (n["decimals"])    r.decimals = n["decimals"].as<int>();

        if (n["range"] && n["range"].IsSequence() && n["range"].size() == 2)
        {
            r.hasRange = true;
            r.rangeMin = n["range"][0].as<double>();
            r.rangeMax = n["range"][1].as<double>();
        }
        if (n["scale"])   r.scale = n["scale"].as<double>();
        if (n["offset"])  r.offset = n["offset"].as<double>();
        if (n["bit"])     r.bit = n["bit"].as<int>();
        return r;
    }
    // 解析单帧 YAML 定义及其 fields 列表，自动忽略存在解析错误的字段项
    static Frame ParseFrame(const YAML::Node& fn, const std::string& defaultDir)
    {
        Frame f;
        f.name = fn["name"] ? fn["name"].as<std::string>() : std::string("Frame");
        f.message = fn["message"] ? fn["message"].as<std::string>() : std::string();
        f.dir = fn["dir"] ? fn["dir"].as<std::string>() : defaultDir;
        if (fn["enabled"])        f.enabled = fn["enabled"].as<bool>();
        if (fn["big_endian"])     f.bigEndian = fn["big_endian"].as<bool>();
        if (const YAML::Node fs = fn["fields"]; fs && fs.IsSequence())
        {
            for (const auto& n : fs)
            {
                std::string err;
                FieldRow r = ParseRow(n, err);
                if (!err.empty())
                    continue;
                f.fields.push_back(std::move(r));
            }
        }
        return f;
    }
    // 从 link 或 serial 节点读取网络与串口链路参数，保留未配置字段默认值
    static void ParseLink(const YAML::Node& n, LinkConfig& link)
    {
        if (!n || !n.IsMap())
            return;
        if (n["transport"])    link.transport = n["transport"].as<std::string>();
        if (n["host"])         link.host = n["host"].as<std::string>();
        if (n["remote_port"])  link.remotePort = n["remote_port"].as<int>();
        if (n["local_port"])   link.localPort = n["local_port"].as<int>();
        if (n["send_freq_hz"]) link.sendFreqHz = n["send_freq_hz"].as<int>();
        if (n["retry_count"])
        {
            link.retryCount = n["retry_count"].as<int>();
            // 兼容旧版 retry_count 配置，未单独指定 connect_retry 时用其兜底
            if (!n["connect_retry"])
                link.connectRetry = link.retryCount;
        }
        if (n["connect_retry"]) link.connectRetry = n["connect_retry"].as<int>();
        if (n["send_retry"])    link.sendRetry = n["send_retry"].as<int>();
        if (n["com_port"])     link.comPort = n["com_port"].as<std::string>();
        // 过滤无串口占位提示文本，防止将其误保存为有效串口设备名
        if (link.comPort.rfind("(no ", 0) == 0 || link.comPort == "(no COM ports)")
            link.comPort.clear();
        if (n["baud_rate"])    link.baudRate = n["baud_rate"].as<int>();
        if (n["data_bits"])    link.dataBits = n["data_bits"].as<int>();
        if (n["stop_bits"])    link.stopBits = n["stop_bits"].as<int>();
        if (n["parity"])       link.parity = n["parity"].as<int>();
    }
    // 清空当前帧与错误列表并从 YAML 文件加载 comm 链路及收发帧配置
    bool Model::Load(const std::string& path)
    {
        m_Frames.clear();
        m_Errors.clear();
        YAML::Node root;
        try
        {
            // 通过 fs::u8path 转换 UTF-8 路径并以二进制模式打开，避免中文路径乱码
            std::ifstream ifs(fs::u8path(path), std::ios::binary);
            if (!ifs.is_open())
            {
                m_Errors.push_back("读取失败: 无法打开文件 " + path);
                return false;
            }
            root = YAML::Load(ifs);
        }
        catch (const std::exception& e)
        {
            m_Errors.push_back(std::string("读取失败: ") + e.what());
            return false;
        }
        if (const YAML::Node c = root["comm"]; c && c.IsMap())
        {
            ParseLink(c["link"], m_Link);
            if (const YAML::Node ser = c["serial"]; ser && ser.IsMap())
                ParseLink(ser, m_Link);
            if (const YAML::Node s = c["send"]; s && s.IsSequence())
                for (const auto& fn : s)
                    m_Frames.push_back(ParseFrame(fn, "TX"));
            if (const YAML::Node r = c["recv"]; r && r.IsSequence())
                for (const auto& fn : r)
                    m_Frames.push_back(ParseFrame(fn, "RX"));
            return true;
        }
        m_Errors.push_back("文件里没有 comm（link / serial / send / recv）");
        return false;
    }

    // ----------------------------------------------------------------------------
    // YAML 序列化与反序列化
    // ----------------------------------------------------------------------------
    // 将单个 Frame 结构及其字段属性输出为紧凑 YAML 映射节点
    static void EmitFrame(YAML::Emitter& out, const Frame& f)
    {
        out << YAML::BeginMap;
        out << YAML::Key << "name" << YAML::Value << f.name;
        if (!f.message.empty())
            out << YAML::Key << "message" << YAML::Value << f.message;
        out << YAML::Key << "dir" << YAML::Value << f.dir;
        if (!f.enabled)
            out << YAML::Key << "enabled" << YAML::Value << false;
        out << YAML::Key << "big_endian" << YAML::Value << f.bigEndian;
        out << YAML::Key << "fields" << YAML::Value << YAML::BeginSeq;
        for (const auto& r : f.fields)
        {
            out << YAML::Flow << YAML::BeginMap;
            out << YAML::Key << "name" << YAML::Value << r.name;
            out << YAML::Key << "type" << YAML::Value << ScalarName(r.scalar);
            out << YAML::Key << "source" << YAML::Value << FieldSourceName(r.source);
            if (r.source == FieldSource::Writable)
                out << YAML::Key << "default" << YAML::Value << r.defaultValue;
            if (r.source == FieldSource::Fixed)
            {
                if (!r.rawData.empty())
                {
                    out << YAML::Key << "value" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                    for (int b : r.rawData) out << b;
                    out << YAML::EndSeq;
                }
                else
                {
                    out << YAML::Key << "value" << YAML::Value
                        << r.fixValue;
                }
            }
            if (r.source == FieldSource::Computed)
            {
                out << YAML::Key << "compute" << YAML::Value << FieldComputeName(r.compute);
                out << YAML::Key << "cover" << YAML::Value << FieldCoverName(r.cover);
            }
            // 可选展示与缩放属性仅在偏离默认值时写出，以精简生成的 YAML 体积
            if (!r.unit.empty())   out << YAML::Key << "unit" << YAML::Value << r.unit;
            if (!r.visible)        out << YAML::Key << "visible" << YAML::Value << false;
            if (!r.group.empty())  out << YAML::Key << "group" << YAML::Value << r.group;
            if (r.hasRange)
            {
                out << YAML::Key << "range" << YAML::Value
                    << YAML::BeginSeq << r.rangeMin << r.rangeMax << YAML::EndSeq;
            }
            if (!r.enums.empty())
            {
                out << YAML::Key << "enum" << YAML::Value << YAML::Flow << YAML::BeginMap;
                for (const auto& opt : r.enums)
                    out << YAML::Key << opt.value << YAML::Value << opt.label;
                out << YAML::EndMap;
            }
            if (!r.trueLabel.empty())  out << YAML::Key << "true_label" << YAML::Value << r.trueLabel;
            if (!r.falseLabel.empty()) out << YAML::Key << "false_label" << YAML::Value << r.falseLabel;
            if (r.step != 0.0)         out << YAML::Key << "step" << YAML::Value << r.step;
            if (r.decimals != 3)       out << YAML::Key << "decimals" << YAML::Value << r.decimals;
            if (r.scale != 1.0) out << YAML::Key << "scale" << YAML::Value << r.scale;
            if (r.offset != 0.0) out << YAML::Key << "offset" << YAML::Value << r.offset;
            if (r.bit >= 0) out << YAML::Key << "bit" << YAML::Value << r.bit;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::EndMap;
    }
    // 将链路配置、串口参数与收发帧集合序列化为完整 comm YAML 字符串
    static std::string EmitComm(const Model& m)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "comm" << YAML::Value << YAML::BeginMap;
        const LinkConfig& l = m.Link();
        out << YAML::Key << "link" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "transport" << YAML::Value << l.transport;
        out << YAML::Key << "host" << YAML::Value << l.host;
        out << YAML::Key << "remote_port" << YAML::Value << l.remotePort;
        out << YAML::Key << "local_port" << YAML::Value << l.localPort;
        out << YAML::Key << "send_freq_hz" << YAML::Value << l.sendFreqHz;
        // 同步写出 retry_count 与 connect_retry 以保持配置向后兼容
        out << YAML::Key << "retry_count" << YAML::Value << l.connectRetry;
        out << YAML::Key << "connect_retry" << YAML::Value << l.connectRetry;
        out << YAML::Key << "send_retry" << YAML::Value << l.sendRetry;
        out << YAML::EndMap;
        out << YAML::Key << "serial" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "com_port" << YAML::Value << l.comPort;
        out << YAML::Key << "baud_rate" << YAML::Value << l.baudRate;
        out << YAML::Key << "data_bits" << YAML::Value << l.dataBits;
        out << YAML::Key << "stop_bits" << YAML::Value << l.stopBits;
        out << YAML::Key << "parity" << YAML::Value << l.parity;
        out << YAML::EndMap;
        out << YAML::Key << "send" << YAML::Value << YAML::BeginSeq;
        // 按方向拆分帧列表，所有非 RX 帧均归入 send 序列写出
        for (const auto& f : m.Frames())
            if (f.dir != "RX")
                EmitFrame(out, f);
        out << YAML::EndSeq;
        out << YAML::Key << "recv" << YAML::Value << YAML::BeginSeq;
        for (const auto& f : m.Frames())
            if (f.dir == "RX")
                EmitFrame(out, f);
        out << YAML::EndSeq;
        out << YAML::EndMap << YAML::EndMap;
        return out.good() ? std::string(out.c_str()) : std::string();
    }
    std::string Model::Serialize() const
    {
        return EmitComm(*this);
    }
    // 重置链路与帧状态并从 YAML 文本反序列化协议模型，异常时记录错误信息
    bool Model::Deserialize(const std::string& yaml)
    {
        m_Frames.clear();
        m_Errors.clear();
        m_Link = LinkConfig{};
        try
        {
            const YAML::Node root = YAML::Load(yaml);
            if (const YAML::Node c = root["comm"]; c && c.IsMap())
            {
                ParseLink(c["link"], m_Link);
                if (const YAML::Node serial = c["serial"]; serial && serial.IsMap())
                    ParseLink(serial, m_Link);
                if (const YAML::Node s = c["send"]; s && s.IsSequence())
                    for (const auto& fn : s) m_Frames.push_back(ParseFrame(fn, "TX"));
                if (const YAML::Node r = c["recv"]; r && r.IsSequence())
                    for (const auto& fn : r) m_Frames.push_back(ParseFrame(fn, "RX"));
                return true;
            }
        }
        catch (const std::exception& e)
        {
            m_Errors.push_back(std::string("YAML 解析失败: ") + e.what());
        }
        catch (...)
        {
            m_Errors.push_back("YAML 解析失败: 未知异常");
        }
        return false;
    }
    // 将单帧包装为带 type 标记的 protocol_frame YAML 文本
    std::string Model::SerializeFrame(const Frame& f) const
    {
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "protocol_frame";
        out << YAML::Key << "frame" << YAML::Value;
        EmitFrame(out, f);
        out << YAML::EndMap;
        return out.good() ? std::string(out.c_str()) : std::string();
    }
    // 从 protocol_frame YAML 文本解析单帧定义，缺省方向为 TX
    bool Model::DeserializeFrame(const std::string& yaml, Frame& out) const
    {
        try
        {
            const YAML::Node root = YAML::Load(yaml);
            if (!root.IsMap() || !root["frame"] || !root["frame"].IsMap())
                return false;
            out = ParseFrame(root["frame"], "TX");
            return true;
        }
        catch (...) { return false; }
    }

    // ----------------------------------------------------------------------------
    // 校验和计算区
    // ----------------------------------------------------------------------------
    // 按给定算法对字节流计算 Sum8、Xor8、CRC16 或 CRC16-XMODEM 校验值
    static uint16_t ComputeChecksum(int type, const uint8_t* data, size_t len)
    {
        switch (type)
        {
        case kCsSum8:
        {
            uint8_t s = 0;
            for (size_t i = 0; i < len; ++i) s = (uint8_t)(s + data[i]);
            return s;
        }
        case kCsXor8:
        {
            uint8_t x = 0;
            for (size_t i = 0; i < len; ++i) x ^= data[i];
            return x;
        }
        case kCsCrc16:
        {
            // CRC16 算法：初值 0xFFFF，低位优先右移并异或反转多项式 0xA001
            uint16_t crc = 0xFFFF;
            for (size_t i = 0; i < len; ++i)
            {
                crc ^= data[i];
                for (int j = 0; j < 8; ++j)
                    crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
            }
            return crc;
        }
        case kCsCrc16Xmodem:
        {
            // CRC16-XMODEM 算法：初值 0x0000，高位优先左移并异或多项式 0x1021
            uint16_t crc = 0x0000;
            for (size_t i = 0; i < len; ++i)
            {
                crc ^= (uint16_t)(data[i] << 8);
                for (int j = 0; j < 8; ++j)
                    crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
            }
            return crc;
        }
        default:
            return 0;
        }
    }
    static int ChecksumId(FieldCompute c)
    {
        switch (c)
        {
        case FieldCompute::Sum8:        return kCsSum8;
        case FieldCompute::Xor8:        return kCsXor8;
        case FieldCompute::Crc16:       return kCsCrc16;
        case FieldCompute::Crc16Xmodem: return kCsCrc16Xmodem;
        default:                        return kCsNone;
        }
    }

    // ----------------------------------------------------------------------------
    // 帧数据编解码
    // ----------------------------------------------------------------------------
    // 按帧定义与字节序将字段数值编码为字节流并填充长度与校验
    bool Model::Encode(const Frame& f, const std::map<std::string, double>& values,
        std::vector<uint8_t>& out) const
    {
        out.clear();
        auto appendScalar = [&](const FieldRow& r, double val, std::vector<uint8_t>& dst) {
            auto push = [&](const void* src, int n) {
                const uint8_t* p = (const uint8_t*)src;
                if (!f.bigEndian || n == 1)
                    dst.insert(dst.end(), p, p + n);
                else
                    dst.insert(dst.end(), std::make_reverse_iterator(p + n),
                        std::make_reverse_iterator(p));
                };
            switch (r.scalar)
            {
            case ScalarType::F32: { float v = (float)val;     push(&v, 4); break; }
            case ScalarType::F64: { double v = val;           push(&v, 8); break; }
            case ScalarType::I8:  { int8_t v = (int8_t)val;   push(&v, 1); break; }
            case ScalarType::I16: { int16_t v = (int16_t)val; push(&v, 2); break; }
            case ScalarType::I32: { int32_t v = (int32_t)val; push(&v, 4); break; }
            case ScalarType::U8:  { uint8_t v = (uint8_t)val; push(&v, 1); break; }
            case ScalarType::U16: { uint16_t v = (uint16_t)val; push(&v, 2); break; }
            case ScalarType::U32: { uint32_t v = (uint32_t)val; push(&v, 4); break; }
            case ScalarType::Bool: { uint8_t v = val != 0.0;  push(&v, 1); break; }
            case ScalarType::Bytes: break;
            }
            };
        auto valueOf = [&](const FieldRow& r) -> double {
            if (r.source == FieldSource::Fixed)
                return r.fixValue;
            auto it = values.find(f.name + "." + r.name);
            if (it == values.end())
                it = values.find(r.name);
            return it == values.end() ? r.defaultValue : it->second;
            };

        // 预先组装 payload 字节供后续长度和校验字段计算使用
        std::vector<uint8_t> payload;
        for (int i = 0; i < (int)f.fields.size(); ++i)
        {
            if (!IsPayloadRow(f, i))
                continue;
            const FieldRow& r = f.fields[i];
            if (!r.rawData.empty())
            {
                for (int b : r.rawData)
                    payload.push_back((uint8_t)b);
            }
            else
            {
                appendScalar(r, valueOf(r), payload);
            }
        }

        for (const auto& r : f.fields)
        {
            if (r.source == FieldSource::Fixed)
            {
                if (!r.rawData.empty())
                {
                    for (int b : r.rawData)
                        out.push_back((uint8_t)b);
                }
                else
                {
                    appendScalar(r, valueOf(r), out);
                }
                continue;
            }

            if (r.source == FieldSource::Computed)
            {
                const size_t width = (size_t)std::max(1, RowSize(r));
                if (r.compute == FieldCompute::Length)
                {
                    const uint32_t n = (uint32_t)(r.cover == FieldCover::Payload
                        ? payload.size() : out.size());
                    if (width == 1)
                    {
                        out.push_back((uint8_t)(n & 0xFF));
                    }
                    else
                    {
                        const uint16_t len = (uint16_t)n;
                        if (f.bigEndian)
                        {
                            out.push_back((uint8_t)((len >> 8) & 0xFF));
                            out.push_back((uint8_t)(len & 0xFF));
                        }
                        else
                        {
                            out.push_back((uint8_t)(len & 0xFF));
                            out.push_back((uint8_t)((len >> 8) & 0xFF));
                        }
                    }
                    continue;
                }

                const int cs = ChecksumId(r.compute);
                if (cs == kCsNone)
                    continue;
                // 全帧覆盖模式下仅对当前校验字段之前的已编码字节计算校验
                const uint8_t* data = (r.cover == FieldCover::Payload)
                    ? payload.data() : out.data();
                const size_t len = (r.cover == FieldCover::Payload)
                    ? payload.size() : out.size();
                const uint16_t v = ComputeChecksum(cs, data, len);
                if (width >= 2)
                {
                    if (f.bigEndian)
                    {
                        out.push_back((uint8_t)((v >> 8) & 0xFF));
                        out.push_back((uint8_t)(v & 0xFF));
                    }
                    else
                    {
                        out.push_back((uint8_t)(v & 0xFF));
                        out.push_back((uint8_t)((v >> 8) & 0xFF));
                    }
                }
                else
                {
                    out.push_back((uint8_t)(v & 0xFF));
                }
                continue;
            }

            appendScalar(r, valueOf(r), out);
        }
        return true;
    }

    // 按帧定义解析字节流并校验固定值、长度与校验和，输出字段映射
    bool Model::Decode(const Frame& f, const std::vector<uint8_t>& bytes,
        std::map<std::string, double>& values) const
    {
        size_t off = 0;
        std::vector<uint8_t> payloadBytes;
        auto readScalar = [&](const FieldRow& r, double& v) -> bool {
            const int n = ScalarSize(r.scalar);
            if (n <= 0 || off + (size_t)n > bytes.size())
                return false;
            auto readUK = [&](int c) -> uint64_t {
                uint64_t u = 0;
                if (f.bigEndian)
                    for (int i = 0; i < c; ++i) u = (u << 8) | bytes[off + i];
                else
                    for (int i = c - 1; i >= 0; --i) u = (u << 8) | bytes[off + i];
                off += c;
                return u;
                };
            switch (r.scalar)
            {
            case ScalarType::U8:   v = (double)readUK(1); break;
            case ScalarType::U16:  v = (double)readUK(2); break;
            case ScalarType::U32:  v = (double)readUK(4); break;
            case ScalarType::I8:   v = (double)(int8_t)readUK(1); break;
            case ScalarType::I16:  v = (double)(int16_t)readUK(2); break;
            case ScalarType::I32:  v = (double)(int32_t)readUK(4); break;
            case ScalarType::Bool: v = (double)(readUK(1) != 0); break;
            case ScalarType::F32:
            {
                const uint32_t u = (uint32_t)readUK(4);
                float fv;  std::memcpy(&fv, &u, 4);
                v = (double)fv;
                break;
            }
            case ScalarType::F64:
            {
                const uint64_t u = readUK(8);
                double dv; std::memcpy(&dv, &u, 8);
                v = dv;
                break;
            }
            default:
                return false;
            }
            return true;
            };

        for (int fi = 0; fi < (int)f.fields.size(); ++fi)
        {
            const FieldRow& r = f.fields[fi];
            const size_t rowStart = off;
            if (r.source == FieldSource::Fixed)
            {
                if (r.rawData.empty() && ScalarSize(r.scalar) <= 0)
                    continue;
                if (!r.rawData.empty())
                {
                    if (off + r.rawData.size() > bytes.size())
                        return false;
                    for (size_t i = 0; i < r.rawData.size(); ++i)
                        if (bytes[off + i] != (uint8_t)r.rawData[i])
                            return false;
                    off += r.rawData.size();
                }
                else
                {
                    double got = 0.0;
                    if (!readScalar(r, got))
                        return false;
                    const double want = r.fixValue;
                    if (std::abs(got - want) > 1e-6)
                        return false;
                }
                if (IsPayloadRow(f, fi))
                    payloadBytes.insert(payloadBytes.end(),
                        bytes.begin() + rowStart, bytes.begin() + off);
                continue;
            }

            if (r.source == FieldSource::Computed)
            {
                const size_t width = (size_t)std::max(1, RowSize(r));
                if (r.compute == FieldCompute::Length)
                {
                    if (off + width > bytes.size())
                        return false;
                    uint32_t got = 0;
                    if (width == 1)
                    {
                        got = bytes[off];
                    }
                    else if (f.bigEndian)
                    {
                        got = ((uint32_t)bytes[off] << 8) | bytes[off + 1];
                    }
                    else
                    {
                        got = (uint32_t)bytes[off] | ((uint32_t)bytes[off + 1] << 8);
                    }
                    off += width;
                    // 全帧长度校验以当前长度字段起始偏移 off - width 为期望值
                    const size_t want = (r.cover == FieldCover::Payload)
                        ? (size_t)PayloadSize(f) : off - width;
                    if (got != want)
                        return false;
                    continue;
                }

                const int cs = ChecksumId(r.compute);
                if (cs == kCsNone)
                {
                    off += width;
                    continue;
                }
                if (off + width > bytes.size())
                    return false;
                uint16_t got = (width == 1)
                    ? (uint16_t)bytes[off]
                    : (f.bigEndian
                        ? (uint16_t)(((uint16_t)bytes[off] << 8) | bytes[off + 1])
                        : (uint16_t)((uint16_t)bytes[off] | ((uint16_t)bytes[off + 1] << 8)));
                off += width;
                // 按覆盖范围选择已解析负载缓存或当前字段前的字节前缀验算
                const uint8_t* data = (r.cover == FieldCover::Payload)
                    ? payloadBytes.data() : bytes.data();
                const size_t len = (r.cover == FieldCover::Payload)
                    ? payloadBytes.size() : off - width;
                const uint16_t want = ComputeChecksum(cs, data, len);
                if (got != want)
                    return false;
                continue;
            }

            const size_t start = off;
            double v = 0.0;
            if (!readScalar(r, v))
                return false;
            values[f.name + "." + r.name] = v;
            payloadBytes.insert(payloadBytes.end(), bytes.begin() + start, bytes.begin() + off);
        }
        return off <= bytes.size();
    }
    bool Model::HasName(const Frame& f, const std::string& name) const
    {
        for (const auto& r : f.fields)
            if (r.name == name)
                return true;
        return false;
    }
    static std::string ExpandIndex(std::string name, int index)    {
        const std::string token = "{i}";
        const std::string value = std::to_string(index);
        for (size_t p = 0; (p = name.find(token, p)) != std::string::npos; p += value.size())
            name.replace(p, token.size(), value);
        return name;
    }

    // ----------------------------------------------------------------------------
    // 片段扩展与帧校验
    // ----------------------------------------------------------------------------
    // 解析 YAML 片段中的 fields 序列并转换为 FieldRow 列表
    bool Model::ParseFragment(const std::string& yaml,
        std::vector<FieldRow>& rows, std::string& err)
    {
        err.clear();
        rows.clear();
        try
        {
            YAML::Node root = YAML::Load(yaml);
            const YAML::Node fs = root["fields"] ? root["fields"] : root;
            if (!fs || !fs.IsSequence())
            {
                err = "片段缺少 fields 序列";
                return false;
            }
            for (const auto& n : fs)
            {
                FieldRow r = ParseRow(n, err);
                if (!err.empty())
                    return false;
                rows.push_back(std::move(r));
            }
            return true;
        }
        catch (const std::exception& e)
        {
            err = std::string("片段 YAML 解析失败: ") + e.what();
            return false;
        }
    }
    // 按索引范围展开片段字段并查重后插入到指定帧的字段列表中
    bool Model::InsertFragment(int frameIndex, const std::string& yaml,
        const InsertOptions& opt, std::string& err)
    {
        err.clear();
        if (frameIndex < 0 || frameIndex >= (int)m_Frames.size())
        {
            err = "帧序号越界";
            return false;
        }
        std::vector<FieldRow> parsed;
        if (!ParseFragment(yaml, parsed, err))
            return false;
        const int indexFrom = opt.indexFrom;
        const int indexTo = opt.indexTo;
        int at = opt.at;
        Frame& frame = m_Frames[frameIndex];
        std::vector<FieldRow> rows;
        const int last = (indexTo >= indexFrom) ? indexTo : indexFrom;
        for (int i = indexFrom; i <= last; ++i)
        {
            for (FieldRow row : parsed)
            {
                const std::string templateName = row.name;
                if (indexTo >= indexFrom)
                    row.name = ExpandIndex(row.name, i);
                if (!opt.onlyNames.empty())
                {
                    bool picked = false;
                    for (const auto& n : opt.onlyNames)
                        if (n == templateName || n == row.name)
                            picked = true;
                    if (!picked)
                        continue;
                }
                if (HasName(frame, row.name))
                {
                    err = "字段名已存在: " + row.name;
                    return false;
                }
                rows.push_back(std::move(row));
            }
        }
        // 插入位置为负或越界时自动兜底追加到字段列表末尾
        if (at < 0 || at >(int)frame.fields.size())
            at = (int)frame.fields.size();
        frame.fields.insert(frame.fields.begin() + at, rows.begin(), rows.end());
        return true;
    }
    // 校验所有帧的字段完整性与名称唯一性并向 stderr 输出诊断
    bool Model::Validate() const
    {
        bool ok = m_Errors.empty();
        for (const auto& f : m_Frames)
        {
            if (FrameSize(f) <= 0 && f.fields.empty())
            {
                std::fprintf(stderr, "[proto] 帧 '%s' 没有任何字段\n", f.name.c_str());
                ok = false;
            }
            std::map<std::string, bool> seen;
            for (const auto& r : f.fields)
            {
                if (r.name.empty())
                {
                    std::fprintf(stderr, "[proto] 帧 '%s' 存在空名字段\n", f.name.c_str());
                    ok = false;
                }
                if (seen.count(r.name))
                {
                    std::fprintf(stderr, "[proto] 帧 '%s' 字段名重复: %s\n", f.name.c_str(), r.name.c_str());
                    ok = false;
                }
                seen[r.name] = true;
            }
        }
        return ok;
    }
}

// ----------------------------------------------------------------------------
// HostProfile 配置与加载
// ----------------------------------------------------------------------------
// 提供宿主机配置 Profile 的字段解析与 YAML 持久化能力
namespace hostprofile
{
    namespace
    {
        bool Fail(std::string* error, const std::string& message)
        {
            if (error)
                *error = message;
            return false;
        }

        // 将固定值 YAML 节点解析为数值、文本或 0 到 255 字节序列
        bool ParseFixed(const YAML::Node& node, const std::string& field,
            FixedValue& out)
        {
            out = FixedValue{};
            out.field = field;
            try
            {
                if (node.IsScalar())
                {
                    // 标量优先尝试解析为浮点数，失败后兜底按文本字符串处理
                    try
                    {
                        out.number = node.as<double>();
                        out.kind = FixedValue::Number;
                        return true;
                    }
                    catch (...)
                    {
                        out.text = node.as<std::string>();
                        out.kind = FixedValue::Text;
                        return true;
                    }
                }
                if (node.IsSequence())
                {
                    out.kind = FixedValue::Bytes;
                    for (const auto& item : node)
                    {
                        const int v = item.as<int>();
                        if (v < 0 || v > 255)
                            return false;
                        out.bytes.push_back(static_cast<uint8_t>(v));
                    }
                    return true;
                }
            }
            catch (...)
            {
            }
            return false;
        }

        // 按固定值类型将 FixedValue 序列化输出到 YAML 流
        void EmitFixed(YAML::Emitter& out, const FixedValue& value)
        {
            switch (value.kind)
            {
            case FixedValue::Text:  out << value.text; break;
            case FixedValue::Bytes:
                out << YAML::Flow << YAML::BeginSeq;
                for (uint8_t b : value.bytes)
                    out << static_cast<int>(b);
                out << YAML::EndSeq;
                break;
            default:                out << value.number; break;
            }
        }
    }

    // 按 UTF-8 路径读取协议文件内容并反序列化为 Profile 对象
    bool LoadFromProtocol(const std::string& protocolPath, Profile& out, std::string* error)
    {
        try
        {
            const std::string text = [&]() {
                // 通过 u8path 构造路径以兼容含非 ASCII 字符的文件名
                std::ifstream ifs(std::filesystem::u8path(protocolPath), std::ios::binary);
                if (!ifs.is_open())
                    return std::string();
                return std::string((std::istreambuf_iterator<char>(ifs)),
                    std::istreambuf_iterator<char>());
            }();
            if (text.empty())
                return Fail(error, "无法读取协议文件: " + protocolPath);
            return Deserialize(text, out, error);
        }
        catch (const std::exception& e)
        {
            return Fail(error, std::string("读取协议文件失败: ") + e.what());
        }
    }

    // ----------------------------------------------------------------------------
    // Profile 序列化与反序列化
    // ----------------------------------------------------------------------------
    // 将 Profile 中的只读与可写字段配置序列化为 YAML 文本
    std::string Serialize(const Profile& profile)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "read" << YAML::Value << YAML::BeginSeq;
        for (const auto& r : profile.read)
        {
            out << YAML::Flow << YAML::BeginMap;
            out << YAML::Key << "message" << YAML::Value << r.message;
            out << YAML::Key << "field" << YAML::Value << r.field;
            if (!r.group.empty() && r.group != r.message)
                out << YAML::Key << "group" << YAML::Value << r.group;
            if (!r.name.empty() && r.name != r.field)
                out << YAML::Key << "name" << YAML::Value << r.name;
            if (!r.unit.empty())
                out << YAML::Key << "unit" << YAML::Value << r.unit;
            if (r.scale != 1.0)
                out << YAML::Key << "scale" << YAML::Value << r.scale;
            if (r.offset != 0.0)
                out << YAML::Key << "offset" << YAML::Value << r.offset;
            if (r.bit >= 0)
                out << YAML::Key << "bit" << YAML::Value << r.bit;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::Key << "writable" << YAML::Value << YAML::BeginSeq;
        for (const auto& w : profile.writable)
        {
            out << YAML::Flow << YAML::BeginMap;
            if (!w.name.empty())
                out << YAML::Key << "name" << YAML::Value << w.name;
            if (!w.command.empty())
                out << YAML::Key << "command" << YAML::Value << w.command;
            if (!w.message.empty())
                out << YAML::Key << "message" << YAML::Value << w.message;
            out << YAML::Key << "field" << YAML::Value << w.field;
            if (w.defaultValue != 0.0)
                out << YAML::Key << "default" << YAML::Value << w.defaultValue;
            if (!w.fixed.empty())
            {
                out << YAML::Key << "fixed" << YAML::Value
                    << YAML::Flow << YAML::BeginMap;
                for (const auto& f : w.fixed)
                {
                    out << YAML::Key << f.field << YAML::Value;
                    EmitFixed(out, f);
                }
                out << YAML::EndMap;
            }
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::EndMap;
        return out.good() ? std::string(out.c_str()) + "\n" : std::string();
    }

    // 从 YAML 文本解析 Profile 并校验字段必填项与标识唯一性
    bool Deserialize(const std::string& yaml, Profile& out, std::string* error)
    {
        out = Profile{};
        try
        {
            const YAML::Node root = YAML::Load(yaml);
            if (!root || !root.IsMap())
                return Fail(error, "host profile 必须是一个 YAML 映射");
            if (const YAML::Node reads = root["read"]; reads && !reads.IsNull())
            {
                if (!reads.IsSequence())
                    return Fail(error, "host profile read 必须是序列");
                for (const auto& node : reads)
                {
                    if (!node.IsMap())
                        return Fail(error, "host profile read 条目必须是映射");
                    ReadField r;
                    if (node["message"] && node["message"].IsScalar())
                        r.message = node["message"].as<std::string>();
                    if (node["field"] && node["field"].IsScalar())
                        r.field = node["field"].as<std::string>();
                    if (node["group"] && node["group"].IsScalar())
                        r.group = node["group"].as<std::string>();
                    if (node["name"] && node["name"].IsScalar())
                        r.name = node["name"].as<std::string>();
                    if (node["unit"] && node["unit"].IsScalar())
                        r.unit = node["unit"].as<std::string>();
                    if (r.message.empty() || r.field.empty())
                        return Fail(error, "host profile read 条目缺少 message 或 field");
                    if (node["scale"]) r.scale = node["scale"].as<double>();
                    if (node["offset"]) r.offset = node["offset"].as<double>();
                    if (node["bit"]) r.bit = node["bit"].as<int>();
                    out.read.push_back(std::move(r));
                }
            }
            if (const YAML::Node writes = root["writable"]; writes && !writes.IsNull())
            {
                if (!writes.IsSequence())
                    return Fail(error, "host profile writable 必须是序列");
                for (const auto& node : writes)
                {
                    if (!node.IsMap())
                        return Fail(error, "host profile writable 条目必须是映射");
                    WritableField w;
                    if (node["name"] && node["name"].IsScalar())
                        w.name = node["name"].as<std::string>();
                    if (node["command"] && node["command"].IsScalar())
                        w.command = node["command"].as<std::string>();
                    if (node["message"] && node["message"].IsScalar())
                        w.message = node["message"].as<std::string>();
                    if (node["field"] && node["field"].IsScalar())
                        w.field = node["field"].as<std::string>();
                    if (w.field.empty())
                        return Fail(error, "host profile writable 条目缺少 field");
                    // 可写字段强制互斥约束：command 与 message 须且仅填一项
                    if (w.command.empty() == w.message.empty())
                        return Fail(error, "host profile writable 条目必须且只能指定 command 或 message");
                    if (node["default"]) w.defaultValue = node["default"].as<double>();
                    if (const YAML::Node fixed = node["fixed"]; fixed && !fixed.IsNull())
                    {
                        if (!fixed.IsMap())
                            return Fail(error, "host profile fixed 必须是映射");
                        for (const auto& kv : fixed)
                        {
                            FixedValue f;
                            if (!ParseFixed(kv.second, kv.first.as<std::string>(), f))
                                return Fail(error, "host profile fixed 值不合法: " +
                                    kv.first.as<std::string>());
                            w.fixed.push_back(std::move(f));
                        }
                    }
                    out.writable.push_back(std::move(w));
                }
            }
            // 分别检查 read 与 writable 各自内部的 HostId 是否重复
            std::set<std::string> readIds;
            for (const auto& r : out.read)
                if (!readIds.insert(r.HostId()).second)
                    return Fail(error, "host profile 只读字段重复: " + r.HostId());
            std::set<std::string> writeIds;
            for (const auto& w : out.writable)
                if (!writeIds.insert(w.HostId()).second)
                    return Fail(error, "host profile 可写字段重复: " + w.HostId());
            return true;
        }
        catch (const std::exception& e)
        {
            return Fail(error, std::string("host profile 解析失败: ") + e.what());
        }
    }
}
