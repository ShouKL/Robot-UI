// ============================================================================
// File   : Robot-UI/src/ui/panels/RuntimePanelInternal.h
// Module : UI / Panels
// Brief  : 提供 RuntimePanel 内部路径、链路状态与字段格式化工具函数
// Details:
//   - 在 runtimepanel_internal 定义 PathToUtf8、FieldPath 等路径工具
//   - 提供 TransportLabel、HasEndpoint、SystemRoot 与 LinkKey 链路解析
//   - 提供 LinkStateText、StreamStateText、ValueText 与 IsVisibleField
// ============================================================================
#pragma once

#include "model/ProjectModel.h"
#include "model/StreamModel.h"
#include "platform/FileService.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/comm/DriveRuntime.h"
#include "ui/common/Style.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

// RuntimePanel 内部辅助工具命名空间，提供端点校验、状态映射与值格式化
namespace runtimepanel_internal
{
    inline std::string PathToUtf8(const std::filesystem::path& p) { return FileService::PathToUtf8(p); }

    inline std::string ProtocolChannelPath(const std::string& id) { return channels::ProtocolChannelPath(id); }

    // ----------------------------------------------------------------------------
    // 传输端点与通道键辅助工具
    // ----------------------------------------------------------------------------
    // 将传输类型标识转换为大写显示标签，未知类型默认返回 UDP
    inline const char* TransportLabel(const std::string& t)
    {
        if (t == "tcp")    return "TCP";
        if (t == "serial") return "SERIAL";
        return "UDP";
    }

    // 检查 GraphBundle 是否配置了有效串口或主机端口端点
    inline bool HasEndpoint(const project::GraphBundle& b)
    {
        if (b.transport == "serial")
            return !b.comPort.empty();
        return !b.host.empty() && b.remotePort > 0;
    }

    // 获取管线系统根名称，名称为空时默认返回 system
    inline std::string SystemRoot(const project::GraphBundle& b)
    {
        return b.name.empty() ? std::string("system") : b.name;
    }

    // 获取链路唯一标识键，优先使用 protocolKey 否则回退到 name
    inline std::string LinkKey(const project::GraphBundle& b)
    {
        return !b.protocolKey.empty() ? b.protocolKey : b.name;
    }

    // 将字段键中的前两个点号替换为斜杠以生成通道路径
    inline std::string FieldPath(const std::string& key)
    {
        const size_t d1 = key.find('.');
        if (d1 == std::string::npos) return key;
        const size_t d2 = key.find('.', d1 + 1);
        if (d2 == std::string::npos) return key;
        // 仅当键中存在至少两个点号时才替换前两个点号，不足则原样返回
        std::string out = key;
        out[d1] = '/';
        out[d2] = '/';
        return out;
    }

    // ----------------------------------------------------------------------------
    // 链路与流状态展示映射
    // ----------------------------------------------------------------------------
    // 将 drive::LinkState 枚举转换为本地化状态文本
    inline const char* LinkStateText(drive::LinkState state)
    {
        switch (state)
        {
        case drive::LinkState::Connecting: return TR("Connecting...");
        case drive::LinkState::Connected:  return TR("Connected");
        case drive::LinkState::Closing:    return TR("Closing...");
        case drive::LinkState::Failed:     return TR("Failed");
        default:                           return TR("Idle");
        }
    }

    // 返回与 drive::LinkState 对应的 ImVec4 状态颜色
    inline ImVec4 LinkStateColor(drive::LinkState state)
    {
        switch (state)
        {
        case drive::LinkState::Connected:  return UI::Color::SuccessV4();
        case drive::LinkState::Connecting:
        case drive::LinkState::Closing:    return UI::Color::WarningV4();
        case drive::LinkState::Failed:     return UI::Color::DangerV4();
        default:                           return UI::Color::TextMutedV4();
        }
    }

    // 将 StreamState 枚举转换为本地化状态文本
    inline const char* StreamStateText(StreamState s)
    {
        switch (s)
        {
        case StreamState::Connecting: return TR("Connecting...");
        case StreamState::Connected:  return TR("Connected");
        case StreamState::Closing:    return TR("Closing...");
        case StreamState::Failed:     return TR("Failed");
        default:                      return TR("Idle");
        }
    }

    // 返回与 StreamState 对应的 ImVec4 状态颜色
    inline ImVec4 StreamStateColor(StreamState s)
    {
        switch (s)
        {
        case StreamState::Connected:  return UI::Color::SuccessV4();
        case StreamState::Connecting:
        case StreamState::Closing:    return UI::Color::WarningV4();
        case StreamState::Failed:     return UI::Color::DangerV4();
        default:                      return UI::Color::TextMutedV4();
        }
    }

    // ----------------------------------------------------------------------------
    // 字段值格式化与过滤工具
    // ----------------------------------------------------------------------------
    // 按枚举标签、布尔文本或小数精度将字段数值格式化为字符串
    inline std::string ValueText(const proto::FieldRow& f, double v)
    {
        // 优先匹配枚举项与布尔自定义标签，均未命中时回退到浮点格式化
        for (const auto& e : f.enums)
            if ((double)e.value == v) return e.label;
        if (f.scalar == proto::ScalarType::Bool)
        {
            if (v != 0.0 && !f.trueLabel.empty()) return f.trueLabel;
            if (v == 0.0 && !f.falseLabel.empty()) return f.falseLabel;
        }
        char buf[64] = {};
        // 使用 std::max 对小数位数取下限 0，避免负数精度
        std::snprintf(buf, sizeof(buf), "%.*f", std::max(0, f.decimals), v);
        return buf;
    }

    // 判断字段是否可见且来源为 proto::FieldSource::Writable
    inline bool IsVisibleField(const proto::FieldRow& f)
    {
        return f.visible && f.source == proto::FieldSource::Writable;
    }
}
