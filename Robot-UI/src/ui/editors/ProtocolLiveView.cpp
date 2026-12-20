// ============================================================================
// File   : Robot-UI/src/ui/editors/ProtocolLiveView.cpp
// Module : UI / Editors
// Brief  : 实现协议编辑器实时通信帧订阅与在线数据面板绘制
// Details:
//   - SubscribeLive 与 SubscribeTypedLive 向 ChannelHub 注册字段及帧监听
//   - UnsubscribeLive 清理 m_LiveTokens 监听器及缓存的实时键值与帧字节
//   - DrawLiveFrame、DrawTypedLiveFrame 与 DrawLiveFrameView 展示十六进制帧与样本值
// ============================================================================
#include "ui/editors/ProtocolEditor.h"
#include "platform/FileService.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/bus/RuntimeMode.h"
#include "ui/common/Style.h"
#include "Walnut/Core/Log.h"

#include <imgui.h>
#include <cstdio>
#include <cstring>
#include <filesystem>

// ----------------------------------------------------------------------------
// 实时视图内部辅助函数与数据结构
// ----------------------------------------------------------------------------
// 本单元内部使用的系统名解析、路径转换与实时帧视图渲染工具
namespace
{
    // 扫描协议同级目录查找 .rbt 文件以提取系统名，缺省时回退为目录名
    std::string LiveSystemStem(const std::string& protocolPath)
    {
        // 通过 u8path 与 PathToUtf8 显式处理 UTF-8 编码的文件路径
        const std::filesystem::path file = std::filesystem::u8path(protocolPath);
        std::string sys = FileService::PathToUtf8(file.parent_path().filename());
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(file.parent_path(), ec))
        {
            if (e.path().extension() == ".rbt")
            {
                sys = FileService::PathToUtf8(e.path().stem());
                break;
            }
        }
        return sys;
    }

    // 将点分通道标识符转换为斜杠分隔的 ChannelHub 订阅路径
    std::string LiveChannelPath(std::string id)
    {
        for (char& c : id)
            if (c == '.')
                c = '/';
        return id;
    }

    // 统一封装原始帧模式与 Host Profile 模式的实时预览渲染数据
    struct LiveFrameView
    {
        struct Sample
        {
            std::string name;
            std::string value;
            std::string unit;
        };
        bool subscribed = false;
        std::string state;
        std::vector<uint8_t> bytes;
        std::vector<Sample> samples;
    };

    std::string LiveFormatNumber(double value)
    {
        char text[64];
        std::snprintf(text, sizeof(text), "%.6g", value);
        return text;
    }

    // 在折叠区域内统一绘制连接状态、十六进制报文与实时采样列表
    void DrawLiveFrameView(const LiveFrameView& view)
    {
        ImGui::Spacing();
        if (!ImGui::CollapsingHeader(TR("Live Frame"), ImGuiTreeNodeFlags_DefaultOpen))
            return;
        if (!view.subscribed)
        {
            ImGui::TextDisabled("%s", TR("Not subscribed"));
            return;
        }
        if (!view.state.empty())
            ImGui::TextDisabled("%s", view.state.c_str());
        if (!view.bytes.empty())
        {
            std::string hex;
            char b[4] = {};
            for (uint8_t v : view.bytes)
            {
                std::snprintf(b, sizeof(b), "%02X ", v);
                hex += b;
            }
            ImGui::TextDisabled("%s %d B", TR("Full frame:"), (int)view.bytes.size());
            ImGui::TextWrapped("%s", hex.c_str());
        }
        if (!view.samples.empty())
        {
            ImGui::BeginChild("##live_frame_samples", ImVec2(0.0f, 190.0f), true);
            for (const auto& sample : view.samples)
            {
                ImGui::TextDisabled("%s", sample.name.c_str());
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 170.0f);
                ImGui::TextUnformatted(sample.value.c_str());
                if (!sample.unit.empty())
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", sample.unit.c_str());
                }
            }
            ImGui::EndChild();
        }
    }
}

// ----------------------------------------------------------------------------
// ChannelHub 实时通道订阅管理
// ----------------------------------------------------------------------------
// 注销全部 ChannelHub 监听令牌并重置实时值、文本与报文缓冲
void ProtocolEditorPanel::UnsubscribeLive()
{
    if (!m_LiveTokens.empty())
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        for (int token : m_LiveTokens)
            hub.RemoveValueListener(token);
        WL_INFO_TAG("PROTO", "退订 '{}' ({} 个监听)",
            m_LiveHostProfile ? std::string("host profile") : m_SubscribedFrame,
            (int)m_LiveTokens.size());
        m_LiveTokens.clear();
    }
    m_SubscribedFrame.clear();
    m_LiveHostProfile = false;
    m_LiveValues.clear();
    m_LiveTextValues.clear();
    m_LiveFrameBytes.clear();
    m_LiveState.clear();
}

// 为原始协议帧的所有 Writable 字段及底层链路状态注册实时监听
void ProtocolEditorPanel::SubscribeLive(const proto::Frame& frame)
{
    UnsubscribeLive();
    const std::filesystem::path file = std::filesystem::u8path(m_Path);
    const std::string sys = LiveSystemStem(m_Path);
    const std::string proto = FileService::PathToUtf8(file.stem());
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    for (const auto& field : frame.fields)
    {
        // 仅订阅 Writable 可写字段，跳过固定与计算字段的协议通道
        if (field.source != proto::FieldSource::Writable)
            continue;
        const std::string id = sys + "/protocol/" + proto + "/" + frame.name + "/" + field.name;
        m_LiveTokens.push_back(hub.AddValueListener(id, 0,
            [this, name = field.name](const channels::Snapshot& s) {
                double v = 0.0;
                // 使用 memcpy 按长度校验后解码 F64、I64 或首字节布尔值
                if (s.type == channels::Type::F64 && s.data.size() >= sizeof(double))
                    std::memcpy(&v, s.data.data(), sizeof(double));
                else if (s.type == channels::Type::I64 && s.data.size() >= sizeof(int64_t))
                {
                    int64_t i = 0;
                    std::memcpy(&i, s.data.data(), sizeof(int64_t));
                    v = (double)i;
                }
                else if (!s.data.empty())
                    v = s.data[0] ? 1.0 : 0.0;
                m_LiveValues[name] = v;
            }, "ProtocolEditor"));
    }
    const std::string frameId = sys + "/link/" + proto + "/" + frame.name + "/frame";
    m_LiveTokens.push_back(hub.AddValueListener(frameId, 0,
        [this](const channels::Snapshot& s) { m_LiveFrameBytes = s.data; }, "ProtocolEditor"));
    const std::string stateId = sys + "/link/" + proto + "/" + frame.name + "/state";
    m_LiveTokens.push_back(hub.AddValueListener(stateId, 0,
        [this](const channels::Snapshot& s) {
            m_LiveState.assign((const char*)s.data.data(), s.data.size());
        }, "ProtocolEditor"));
    m_SubscribedFrame = frame.name;
    WL_INFO_TAG("PROTO", "订阅 '{}' ({} 个监听)", frame.name, (int)m_LiveTokens.size());
}

// 遍历 Host Profile 读写字段集合并订阅对应的类型化实时通道
void ProtocolEditorPanel::SubscribeTypedLive()
{
    UnsubscribeLive();
    const std::filesystem::path file = std::filesystem::u8path(m_Path);
    const std::string sys = LiveSystemStem(m_Path);
    const std::string proto = FileService::PathToUtf8(file.stem());
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    auto listen = [&](const std::string& key)
    {
        const std::string id = sys + "/protocol/" + proto + "/" + LiveChannelPath(key);
        m_LiveTokens.push_back(hub.AddValueListener(id, 0,
            [this, key](const channels::Snapshot& s) {
                // String 通道直接写入文本映射，其余数值通道解码为 double
                if (s.type == channels::Type::String)
                {
                    m_LiveTextValues[key].assign(
                        reinterpret_cast<const char*>(s.data.data()), s.data.size());
                    return;
                }
                double v = 0.0;
                if (s.type == channels::Type::F64 && s.data.size() >= sizeof(double))
                    std::memcpy(&v, s.data.data(), sizeof(double));
                else if (s.type == channels::Type::I64 && s.data.size() >= sizeof(int64_t))
                {
                    int64_t i = 0;
                    std::memcpy(&i, s.data.data(), sizeof(int64_t));
                    v = (double)i;
                }
                else if (!s.data.empty())
                    v = s.data[0] ? 1.0 : 0.0;
                m_LiveValues[key] = v;
            }, "ProtocolEditor"));
    };
    for (const auto& field : m_Profile.read)
        listen(field.HostId());
    for (const auto& field : m_Profile.writable)
        listen(field.HostId());
    m_LiveHostProfile = true;
    m_SubscribedFrame.clear();
    WL_INFO_TAG("PROTO", "订阅 Host Profile Live Frame ({} 个监听)", (int)m_LiveTokens.size());
}

// ----------------------------------------------------------------------------
// 实时视图组装与绘制入口
// ----------------------------------------------------------------------------
// 组装原始协议帧的实时状态与字节报文视图并触发界面渲染
void ProtocolEditorPanel::DrawLiveFrame(const proto::Frame& frame)
{
    LiveFrameView view;
    view.subscribed = !m_SubscribedFrame.empty();
    if (view.subscribed)
    {
        view.state = frame.name + "  " +
            (m_LiveState.empty() ? "-" : m_LiveState) + "  " +
            (m_LiveFrameBytes.empty() ? TR("Waiting for data") : "");
        view.bytes = m_LiveFrameBytes;
    }
    DrawLiveFrameView(view);
}

// 组装 Host Profile 读写字段的实时采样条目并触发界面渲染
void ProtocolEditorPanel::DrawTypedLiveFrame()
{
    LiveFrameView view;
    view.subscribed = m_LiveHostProfile;
    if (view.subscribed)
    {
        const int mode = RuntimeManager::GlobalMode();
        view.state = FileService::PathToUtf8(std::filesystem::u8path(m_Path).stem()) +
            TR("  ·  Host Profile  ·  ") +
            (mode == (int)RuntimeManager::Mode::Preview ? TR("Simulating") : TR("Running"));
        auto addSample = [&](const std::string& key, const std::string& unit)
        {
            LiveFrameView::Sample sample;
            sample.name = key;
            sample.unit = unit;
            const auto text = m_LiveTextValues.find(key);
            const auto value = m_LiveValues.find(key);
            // 优先显示文本通道值，其次格式化数值通道，缺省时显示占位符
            if (text != m_LiveTextValues.end())
                sample.value = text->second;
            else if (value != m_LiveValues.end())
                sample.value = LiveFormatNumber(value->second);
            else
                sample.value = "--";
            view.samples.push_back(std::move(sample));
        };
        for (const auto& field : m_Profile.read)
            addSample(field.HostId(), field.unit);
        for (const auto& field : m_Profile.writable)
            addSample(field.HostId(), "");
    }
    DrawLiveFrameView(view);
}
