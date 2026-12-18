#pragma once
// ==========================================================================
// GraphProtocolTypes.h — 节点图用到的协议字段类型
// --------------------------------------------------------------------------
// 从 runtime/robot_api.h 迁出（只保留图真正需要的 5 个类型），
// 这样 robot_api.h 可以整体删除，graph 不再依赖旧机器人模型。
// 字段语义与 .protocol（model/Protocol）一一对应。
// ==========================================================================
#include <cstdint>
#include <string>
#include <vector>
#include "../model/ValueSpec.h"

// ---- 编码枚举 ----
enum class DataEncoding : uint8_t {
    Float32 = 0,
    Float64 = 1,
    Int8 = 2,
    Int16 = 3,
    Int32 = 4,
    Int64 = 5,
    Uint8 = 6,
    Uint16 = 7,
    Uint32 = 8,
    Uint64 = 9,
    Bool = 10,
};

// ---- 发送帧字段 ----
struct SendField {
    std::string name;
    std::string field_path;
    DataEncoding encoding = DataEncoding::Float32;
    value::ValueSpec spec;
    std::string group;
    bool visible = true;
};

// ---- 发送帧 ----
struct ProtocolSendConfig {
    char    name[32] = "Send";
    bool    enabled = true;
    bool big_endian = false;
    std::vector<SendField> fields;
};
