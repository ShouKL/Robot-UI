// ============================================================================
// File   : Robot-UI/src/model/GraphProtocolTypes.h
// Module : Model / Protocol
// Brief  : 定义图协议发送配置、字段描述及数据编码枚举类型
// Details:
//   - DataEncoding 枚举定义浮点、整数与布尔二进制编码
//   - SendField 描述字段名、路径、编码、ValueSpec 及可见性
//   - ProtocolSendConfig 封装通道名、端序开关与字段列表
// ============================================================================
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "model/ValueSpec.h"

// ----------------------------------------------------------------------------
// 图节点协议编码与发送配置
// ----------------------------------------------------------------------------
// 定义协议发送字段的底层二进制数值与布尔编码类型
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

// 描述单个待发送信号字段的显示名、源路径、编码与数值约束
struct SendField {
    std::string name;
    std::string field_path;
    DataEncoding encoding = DataEncoding::Float32;
    value::ValueSpec spec;
    std::string group;
    bool visible = true;
};

// 封装协议发送通道名称、启用状态、字节序及字段列表配置
struct ProtocolSendConfig {
    char    name[32] = "Send";
    bool    enabled = true;
    bool big_endian = false;
    std::vector<SendField> fields;
};
