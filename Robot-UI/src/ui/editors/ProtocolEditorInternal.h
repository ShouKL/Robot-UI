// ============================================================================
// File   : Robot-UI/src/ui/editors/ProtocolEditorInternal.h
// Module : UI / Editors
// Brief  : 提供协议编辑器视图共用的类型映射与链路指纹内联工具
// Details:
//   - 在 protocol_editor_internal 命名空间定义标量类型表 kTypeNames 与 kTypeValues
//   - 提供 TypeUi、SourceUi、TypeIndex 实现标量类型与字段来源文本转换
//   - LinkFingerprint 将 proto::LinkConfig 网络与串口参数序列化为比对串
// ============================================================================
#pragma once

#include "model/ProtocolModel.h"

#include <cstdio>
#include <string>

// ----------------------------------------------------------------------------
// 协议编辑器内部类型映射与工具函数
// ----------------------------------------------------------------------------
// 协议编辑器内部使用的标量类型映射、UI 标签转换与链路指纹生成工具
namespace protocol_editor_internal
{
    inline const char* const kTypeNames[] = {
        "UInt8", "UInt16", "UInt32", "Int8", "Int16", "Int32",
        "Float32", "Float64", "Bool", "Bytes"
    };
    inline const proto::ScalarType kTypeValues[] = {
        proto::ScalarType::U8,  proto::ScalarType::U16, proto::ScalarType::U32,
        proto::ScalarType::I8,  proto::ScalarType::I16, proto::ScalarType::I32,
        proto::ScalarType::F32, proto::ScalarType::F64, proto::ScalarType::Bool,
        proto::ScalarType::Bytes,
    };
    inline constexpr int kTypeCount = 10;

    // 将标量类型枚举转换为 UI 显示名称，未知值回退为 Float32
    inline const char* TypeUi(proto::ScalarType t)
    {
        switch (t)
        {
        case proto::ScalarType::U8:    return "UInt8";
        case proto::ScalarType::U16:   return "UInt16";
        case proto::ScalarType::U32:   return "UInt32";
        case proto::ScalarType::I8:    return "Int8";
        case proto::ScalarType::I16:   return "Int16";
        case proto::ScalarType::I32:   return "Int32";
        case proto::ScalarType::F32:   return "Float32";
        case proto::ScalarType::F64:   return "Float64";
        case proto::ScalarType::Bool:  return "Bool";
        case proto::ScalarType::Bytes: return "Bytes";
        }
        return "Float32";
    }

    // 将字段数据来源枚举转换为表格中展示的中文名称
    inline const char* SourceUi(proto::FieldSource s)
    {
        switch (s)
        {
        case proto::FieldSource::Fixed:    return "固定";
        case proto::FieldSource::Computed: return "计算";
        case proto::FieldSource::Writable: return "可写";
        default:                           return "可写";
        }
    }

    // 查找标量类型在 kTypeValues 中的索引，未命中时回退默认索引
    inline int TypeIndex(proto::ScalarType t)
    {
        for (int i = 0; i < kTypeCount; ++i)
            if (kTypeValues[i] == t)
                return i;
        // 索引 6 对应 kTypeValues 中的 Float32，需与数组顺序一致
        return 6;
    }

    // 拼接传输、端口及串口等链路参数生成指纹字符串，用于检测配置变更
    inline std::string LinkFingerprint(const proto::LinkConfig& link)
    {
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer),
            "%s|%s|%d|%d|%d|%d|%d|%d|%s|%d|%d|%d|%d",
            link.transport.c_str(), link.host.c_str(),
            link.remotePort, link.localPort, link.sendFreqHz,
            link.retryCount, link.connectRetry, link.sendRetry,
            link.comPort.c_str(), link.baudRate, link.dataBits,
            link.stopBits, link.parity);
        return buffer;
    }
}
