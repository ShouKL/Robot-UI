// ==========================================================================
// ProtocolEditor.cpp — 协议编辑器：连接、收发帧、字段表、帧格式
// ==========================================================================
#include "ProtocolEditor.h"
#include "../core/Command.h"
#include "../core/Clipboard.h"
#include "../io/SaveService.h"
#include "../runtime/ChannelHub.h"
#include "../core/RuntimeManager.h"
#include "Walnut/Core/Log.h"
#include "FilePanel.h"
#include "..\io\ComPorts.h"
#include "..\ui\YamlPane.h"
#include "..\ui\Style.h"
#include "..\plugin\PluginManager.h"
#include <yaml-cpp/yaml.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <numeric>
namespace
{
    const char* kTypeNames[] = {
        "UInt8", "UInt16", "UInt32", "Int8", "Int16", "Int32",
        "Float32", "Float64", "Bool", "Bytes"
    };
    const proto::ScalarType kTypeValues[] = {
        proto::ScalarType::U8,  proto::ScalarType::U16, proto::ScalarType::U32,
        proto::ScalarType::I8,  proto::ScalarType::I16, proto::ScalarType::I32,
        proto::ScalarType::F32, proto::ScalarType::F64, proto::ScalarType::Bool,
        proto::ScalarType::Bytes,
    };
    constexpr int kTypeCount = 10;
    static const char* TypeUi(proto::ScalarType t)
    {
        switch (t)
        {
        case proto::ScalarType::U8:   return "UInt8";
        case proto::ScalarType::U16:  return "UInt16";
        case proto::ScalarType::U32:  return "UInt32";
        case proto::ScalarType::I8:   return "Int8";
        case proto::ScalarType::I16:  return "Int16";
        case proto::ScalarType::I32:  return "Int32";
        case proto::ScalarType::F32:  return "Float32";
        case proto::ScalarType::F64:  return "Float64";
        case proto::ScalarType::Bool: return "Bool";
        case proto::ScalarType::Bytes: return "Bytes";
        }
        return "Float32";
    }
    // UI 显示用的中文标签；YAML 仍用 proto::FieldSourceName 等英文值
    static const char* SourceUi(proto::FieldSource s)
    {
        switch (s)
        {
        case proto::FieldSource::Fixed:    return "固定";
        case proto::FieldSource::Computed: return "计算";
        case proto::FieldSource::Writable: return "可写";
        default:                           return "可写";
        }
    }
    static const char* ComputeUi(proto::FieldCompute c)
    {
        switch (c)
        {
        case proto::FieldCompute::Length:       return "长度";
        case proto::FieldCompute::Sum8:         return "和校验 8";
        case proto::FieldCompute::Xor8:         return "异或 8";
        case proto::FieldCompute::Crc16:        return "CRC16";
        case proto::FieldCompute::Crc16Xmodem:  return "CRC16-XMODEM";
        default:                                return "无";
        }
    }
    static const char* CoverUi(proto::FieldCover c)
    {
        return c == proto::FieldCover::AllPrevious ? "之前全部" : "负载";
    }
    int TypeIndex(proto::ScalarType t)
    {
        for (int i = 0; i < kTypeCount; ++i)
            if (kTypeValues[i] == t)
                return i;
        return 6;
    }
} // namespace
void ProtocolEditorPanel::Open(const std::string& path)
{
    UnsubscribeLive();
    m_Path = path;
    m_Status.Clear();
    m_DockFrames = 3;   // 与其它文件窗口一样，前几帧停靠进主工作区
    m_Session.Open(path);
    m_UndoSeen.clear();
    m_UndoActiveId = 0;
    m_PendingType.clear();
    m_ProtocolType = "raw";
    m_PluginMode = false;
    m_TypeDoc = YAML::Node();
    ++m_TypeRevision;

    YAML::Node root;
    try
    {
        root = YAML::LoadFile(path);
    }
    catch (...)
    {
        root = YAML::Node();
    }
    std::string type = "raw";
    if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
    {
        try
        {
            type = root["type"].as<std::string>();
        }
        catch (...)
        {
            type = "raw";
        }
        std::string lower = type;
        std::transform(lower.begin(), lower.end(), lower.begin(),
            [](unsigned char c) { return (char)std::tolower(c); });
        if (lower == "raw")
            type = "raw";
    }
    if (type != "raw")
    {
        m_ProtocolType = type;
        m_PluginMode = true;
        if (!root || !root.IsMap())
            root = YAML::Node(YAML::NodeType::Map);
        root["type"] = type;
        m_TypeDoc = root;
        m_Model = proto::Model{};
        LoadLinkConfigFromDoc();
        LoadProfileForProtocol();
        m_UndoSeen = SerializeCurrent();
        m_UndoActiveId = 0;
        m_Session.Loaded(m_UndoSeen);
        char buf[512];
        std::snprintf(buf, sizeof(buf), "Loaded protocol type: %s", type.c_str());
        if (!m_Status.error)
            m_Status.Set(buf);
        m_FrameIndex = 0;
        m_Selected = -1;
        m_Open = true;
        return;
    }

    m_Model = proto::Model{};
    m_Profile = hostprofile::Profile{};
    if (m_Model.Load(path))
    {
        m_UndoSeen = m_Model.Serialize();
        m_UndoActiveId = 0;
        m_Session.Loaded(m_UndoSeen);
        char buf[512];
        std::snprintf(buf, sizeof(buf), TR("Loaded %d frames"), (int)m_Model.Frames().size());
        m_Status.Set(buf);
    }
    else
    {
        m_Status.Set(m_Model.Errors().empty() ? TR("Load failed") : m_Model.Errors().front());
    }
    m_FrameIndex = 0;
    m_Selected = -1;
    m_Open = true;
}

void ProtocolEditorPanel::LoadProfileForProtocol()
{
    m_Profile = hostprofile::Profile{};
    m_FixedEditIndex = -1;
    m_OpenFixedEditor = false;
    if (!m_PluginMode)
        return;
    std::string err;
    if (!hostprofile::Deserialize(YAML::Dump(m_TypeDoc), m_Profile, &err))
        m_Status.Set(err, true);
}

std::string ProtocolEditorPanel::SerializeCurrent() const
{
    if (!m_PluginMode)
        return m_Model.Serialize();
    YAML::Node root = m_TypeDoc;
    if (!root || !root.IsMap())
        root = YAML::Node(YAML::NodeType::Map);
    root["type"] = m_ProtocolType;
    const YAML::Node profileNode = YAML::Load(hostprofile::Serialize(m_Profile));
    root["read"] = profileNode["read"];
    root["writable"] = profileNode["writable"];
    return YAML::Dump(root);
}

static std::string LinkFingerprint(const proto::LinkConfig& link)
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

void ProtocolEditorPanel::LoadLinkConfigFromDoc()
{
    proto::Model tmp;
    try
    {
        if (m_TypeDoc && m_TypeDoc.IsMap() && m_TypeDoc["comm"])
            tmp.Deserialize(YAML::Dump(m_TypeDoc));
    }
    catch (...)
    {
    }
    m_Model.Link() = tmp.Link();
}

void ProtocolEditorPanel::PersistLinkConfigToDoc()
{
    if (!m_PluginMode)
        return;
    YAML::Node& root = m_TypeDoc;
    if (!root || root.IsNull())
        root = YAML::Node(YAML::NodeType::Map);
    if (!root.IsMap())
        return;
    if (!root["comm"] || root["comm"].IsNull())
        root["comm"] = YAML::Node(YAML::NodeType::Map);
    if (!root["comm"].IsMap())
        return;
    if (!root["comm"]["link"] || root["comm"]["link"].IsNull())
        root["comm"]["link"] = YAML::Node(YAML::NodeType::Map);
    if (!root["comm"]["serial"] || root["comm"]["serial"].IsNull())
        root["comm"]["serial"] = YAML::Node(YAML::NodeType::Map);
    if (!root["comm"]["link"].IsMap() || !root["comm"]["serial"].IsMap())
        return;

    const proto::LinkConfig& link = m_Model.Link();
    root["comm"]["link"]["transport"] = link.transport;
    root["comm"]["link"]["host"] = link.host;
    root["comm"]["link"]["remote_port"] = link.remotePort;
    root["comm"]["link"]["local_port"] = link.localPort;
    root["comm"]["link"]["send_freq_hz"] = link.sendFreqHz;
    root["comm"]["link"]["retry_count"] = link.retryCount;
    root["comm"]["link"]["connect_retry"] = link.connectRetry;
    root["comm"]["link"]["send_retry"] = link.sendRetry;
    root["comm"]["serial"]["com_port"] = link.comPort;
    root["comm"]["serial"]["baud_rate"] = link.baudRate;
    root["comm"]["serial"]["data_bits"] = link.dataBits;
    root["comm"]["serial"]["stop_bits"] = link.stopBits;
    root["comm"]["serial"]["parity"] = link.parity;
}

void ProtocolEditorPanel::ApplyPendingType()
{
    if (m_PendingType.empty() || m_PendingType == m_ProtocolType)
    {
        m_PendingType.clear();
        return;
    }
    const std::string newType = m_PendingType;
    m_PendingType.clear();
    if (RuntimeManager::GlobalMode() != 0)
        return;

    if (newType == "raw")
    {
        proto::Model raw;
        if (m_TypeDoc && m_TypeDoc.IsMap() && m_TypeDoc["comm"])
        {
            try
            {
                raw.Deserialize(YAML::Dump(m_TypeDoc));
            }
            catch (...)
            {
            }
        }
        m_Model = std::move(raw);
        m_PluginMode = false;
        m_TypeDoc = YAML::Node();
        m_ProtocolType = "raw";
        m_Profile = hostprofile::Profile{};
        m_FrameIndex = 0;
        m_Selected = -1;
        UnsubscribeLive();
        ++m_TypeRevision;
        m_Status.Set(TR("Protocol type: raw"));
    }
    else
    {
        YAML::Node root;
        if (m_PluginMode)
        {
            root = m_TypeDoc;
        }
        else
        {
            const std::string text = m_Model.Serialize();
            if (!text.empty())
            {
                try
                {
                    root = YAML::Load(text);
                }
                catch (...)
                {
                }
            }
        }
        if (!root || !root.IsMap())
            root = YAML::Node(YAML::NodeType::Map);
        // typed 协议只保留连接/插件设置；raw 的自定义帧字段不随类型切换带过来。
        if (root["comm"] && root["comm"].IsMap())
        {
            root["comm"].remove("send");
            root["comm"].remove("recv");
        }
        if (root["frames"])
            root.remove("frames");
        root["type"] = newType;
        m_TypeDoc = root;
        m_PluginMode = true;
        m_ProtocolType = newType;
        m_Model = proto::Model{};
        LoadLinkConfigFromDoc();
        LoadProfileForProtocol();
        UnsubscribeLive();
        ++m_TypeRevision;
        m_Status.Set(("Protocol type: " + newType).c_str());
    }
    if (m_Session.Edited(SerializeCurrent()))
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
}

void ProtocolEditorPanel::DrawProtocolTypeCombo()
{
    std::vector<std::pair<std::string, std::string>> options;
    options.emplace_back("raw", "自定义帧 (raw)");
    if (m_PluginMgr)
    {
        for (const auto& provider : m_PluginMgr->GetProtocolProviders())
        {
            const bool exists = std::any_of(options.begin(), options.end(),
                [&](const auto& o) { return o.first == provider.first; });
            if (!exists)
                options.emplace_back(provider.first, provider.second);
        }
    }

    std::string currentLabel;
    for (const auto& option : options)
    {
        if (option.first == m_ProtocolType)
        {
            currentLabel = (option.first == "raw")
                ? option.second
                : option.second + " (" + option.first + ")";
            break;
        }
    }
    if (currentLabel.empty())
    {
        currentLabel = m_ProtocolType + " (插件不可用)";
        options.emplace_back(m_ProtocolType, currentLabel);
    }

    ImGui::TextUnformatted("协议类型");
    ImGui::SameLine();
    const bool readOnly = RuntimeManager::GlobalMode() != 0;
    ImGui::BeginDisabled(readOnly);
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::BeginCombo("##protocol_type", currentLabel.c_str()))
    {
        for (const auto& option : options)
        {
            const bool selected = option.first == m_ProtocolType;
            std::string label = option.second;
            if (option.first == "raw")
                label = "自定义帧 (raw)";
            else if (label.find("(" + option.first + ")") == std::string::npos)
                label += " (" + option.first + ")";
            if (ImGui::Selectable(label.c_str(), selected))
            {
                if (!selected)
                    RequestTypeChange(option.first);
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

namespace
{
    bool ProfileTextInput(const char* label, std::string& value,
        size_t capacity = 128, float width = 0.0f)
    {
        char buffer[512]{};
        std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
        const size_t cap = std::min<size_t>(capacity, sizeof(buffer));
        if (width > 0.0f)
            ImGui::SetNextItemWidth(width);
        if (!ImGui::InputText(label, buffer, cap))
            return false;
        value = buffer;
        return true;
    }

    std::string ProfileLower(std::string text)
    {
        for (char& c : text)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    bool ProfileContains(const std::string& text, const std::string& queryLower)
    {
        if (queryLower.empty())
            return true;
        return ProfileLower(text).find(queryLower) != std::string::npos;
    }

    const char* ProfileSafe(const char* text)
    {
        return text ? text : "";
    }

    void EmitProfileFixedValue(YAML::Emitter& out,
        const hostprofile::FixedValue& value)
    {
        switch (value.kind)
        {
        case hostprofile::FixedValue::Text:
            out << value.text;
            break;
        case hostprofile::FixedValue::Bytes:
            out << YAML::Flow << YAML::BeginSeq;
            for (uint8_t byte : value.bytes)
                out << static_cast<int>(byte);
            out << YAML::EndSeq;
            break;
        default:
            out << value.number;
            break;
        }
    }

    std::string ProfileFixedToText(const std::vector<hostprofile::FixedValue>& fixed)
    {
        if (fixed.empty())
            return "{}";
        YAML::Emitter out;
        out << YAML::Flow << YAML::BeginMap;
        for (const auto& value : fixed)
        {
            out << YAML::Key << value.field << YAML::Value;
            EmitProfileFixedValue(out, value);
        }
        out << YAML::EndMap;
        return out.good() ? std::string(out.c_str()) : std::string("{}");
    }

    bool ProfileParseFixedText(const std::string& text,
        std::vector<hostprofile::FixedValue>& fixed, std::string& error)
    {
        const std::string value = text.empty() ? std::string("{}") : text;
        hostprofile::Profile wrapper;
        const std::string yaml =
            "protocol: _\nwritable:\n  - {name: _, message: _, field: _, fixed: " +
            value + "}\n";
        if (!hostprofile::Deserialize(yaml, wrapper, &error) ||
            wrapper.writable.size() != 1)
            return false;
        fixed = std::move(wrapper.writable.front().fixed);
        return true;
    }

    std::string UniqueWritableName(const hostprofile::Profile& profile,
        std::string base)
    {
        std::string candidate = base.empty() ? std::string("field") : base;
        int suffix = 2;
        auto used = [&](const std::string& name) {
            for (const auto& w : profile.writable)
                if (w.HostId() == name)
                    return true;
            return false;
        };
        while (used(candidate))
            candidate = base + "_" + std::to_string(suffix++);
        return candidate;
    }
}

void ProtocolEditorPanel::DrawDictionaryBrowser()
{
    if (!m_PluginMgr || !m_PluginMgr->HasProtocolProvider(m_ProtocolType))
    {
        ImGui::TextDisabled("协议插件不可用，无法浏览协议字典。");
        return;
    }
    if (!ImGui::BeginTabBar("##dictionary_tabs"))
        return;

    if (ImGui::BeginTabItem("消息"))
    {
        const uint32_t count = m_PluginMgr->ProtocolMessageCount(m_ProtocolType);
        ImGui::SetNextItemWidth(220.0f);
        ProfileTextInput("搜索消息/字段##dict_message_search", m_DictSearch, 128);
        ImGui::SameLine();
        ImGui::TextDisabled("%u 条消息", count);
        const std::string query = ProfileLower(m_DictSearch);
        ImGui::BeginChild("##dictionary_messages", ImVec2(0.0f, 310.0f), true);
        for (uint32_t mi = 0; mi < count; ++mi)
        {
            const RuiProtocolMessageDesc* message =
                m_PluginMgr->ProtocolMessageAt(m_ProtocolType, mi);
            if (!message || !message->name)
                continue;
            bool messageMatches = ProfileContains(message->name, query);
            bool anyField = messageMatches;
            for (uint32_t fi = 0; !anyField && fi < message->field_count; ++fi)
                if (message->fields && message->fields[fi].name)
                    anyField = ProfileContains(message->fields[fi].name, query);
            if (!anyField)
                continue;
            ImGui::PushID(static_cast<int>(mi));
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
            if (!query.empty())
                flags |= ImGuiTreeNodeFlags_DefaultOpen;
            if (ImGui::TreeNodeEx("##message_node", flags, "%s  #%u",
                message->name, message->id))
            {
                const ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV |
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
                if (ImGui::BeginTable("##message_fields", 6, tableFlags))
                {
                    ImGui::TableSetupColumn("只读", ImGuiTableColumnFlags_WidthFixed, 38.0f);
                    ImGui::TableSetupColumn("可写", ImGuiTableColumnFlags_WidthFixed, 42.0f);
                    ImGui::TableSetupColumn("字段", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                    ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 52.0f);
                    ImGui::TableSetupColumn("单位", ImGuiTableColumnFlags_WidthFixed, 62.0f);
                    ImGui::TableSetupColumn("说明", ImGuiTableColumnFlags_WidthStretch, 2.0f);
                    ImGui::TableHeadersRow();
                    for (uint32_t fi = 0; fi < message->field_count; ++fi)
                    {
                        if (!message->fields)
                            break;
                        const RuiProtocolMessageFieldDesc& field = message->fields[fi];
                        if (!field.name)
                            continue;
                        if (!messageMatches && !ProfileContains(field.name, query))
                            continue;
                        const std::string fieldName = field.name;
                        const std::string fieldType = ProfileSafe(field.type);
                        const bool charArray = field.array_length > 0 && fieldType == "char";
                        const bool numericScalar = field.array_length == 0 && fieldType != "char";
                        const bool readSupported = field.array_length == 0 || charArray;
                        ImGui::PushID(static_cast<int>(fi));
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        bool hasRead = false;
                        for (const auto& r : m_Profile.read)
                            if (r.message == message->name && r.field == fieldName)
                                hasRead = true;
                        bool checked = hasRead;
                        ImGui::BeginDisabled(!readSupported);
                        if (ImGui::Checkbox("##read_field", &checked))
                        {
                            if (checked && !hasRead)
                            {
                                hostprofile::ReadField r;
                                r.message = message->name;
                                r.field = fieldName;
                                m_Profile.read.push_back(std::move(r));
                            }
                            else if (!checked)
                            {
                                auto& reads = m_Profile.read;
                                reads.erase(std::remove_if(reads.begin(), reads.end(),
                                    [&](const hostprofile::ReadField& r) {
                                        return r.message == message->name && r.field == fieldName;
                                    }), reads.end());
                            }
                        }
                        if (!readSupported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("数值数组字段暂不支持作为宿主标量只读字段");
                        ImGui::EndDisabled();
                        ImGui::TableNextColumn();
                        bool writeExists = false;
                        for (const auto& w : m_Profile.writable)
                            if (w.command.empty() && w.message == message->name &&
                                w.field == fieldName)
                                writeExists = true;
                        ImGui::BeginDisabled(!numericScalar || writeExists);
                        if (ImGui::SmallButton(writeExists ? "已选" : "+W"))
                        {
                            hostprofile::WritableField w;
                            w.message = message->name;
                            w.field = fieldName;
                            w.name = UniqueWritableName(m_Profile,
                                ProfileLower(message->name) + "_" + fieldName);
                            m_Profile.writable.push_back(std::move(w));
                        }
                        ImGui::EndDisabled();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(fieldName.c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s%s", fieldType.c_str(),
                            field.array_length ? ("[" + std::to_string(field.array_length) + "]").c_str() : "");
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", ProfileSafe(field.unit));
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", ProfileSafe(field.description));
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("命令"))
    {
        const uint32_t count = m_PluginMgr->ProtocolCommandCount(m_ProtocolType);
        ImGui::SetNextItemWidth(220.0f);
        ProfileTextInput("搜索命令/参数##dict_command_search", m_DictSearch, 128);
        ImGui::SameLine();
        ImGui::TextDisabled("%u 条命令", count);
        const std::string query = ProfileLower(m_DictSearch);
        ImGui::BeginChild("##dictionary_commands", ImVec2(0.0f, 310.0f), true);
        for (uint32_t ci = 0; ci < count; ++ci)
        {
            const RuiProtocolCommandDesc* command =
                m_PluginMgr->ProtocolCommandAt(m_ProtocolType, ci);
            if (!command || !command->name)
                continue;
            bool matches = ProfileContains(command->name, query) ||
                ProfileContains(ProfileSafe(command->description), query);
            for (uint32_t pi = 0; !matches && pi < command->param_count; ++pi)
            {
                if (!command->params)
                    break;
                matches = ProfileContains(ProfileSafe(command->params[pi].name), query) ||
                    ProfileContains(ProfileSafe(command->params[pi].label), query);
            }
            if (!matches)
                continue;
            ImGui::PushID(static_cast<int>(ci));
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
            if (!query.empty())
                flags |= ImGuiTreeNodeFlags_DefaultOpen;
            if (ImGui::TreeNodeEx("##command_node", flags, "%s  #%u",
                command->name, command->id))
            {
                ImGui::TextWrapped("%s", ProfileSafe(command->description));
                const ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV |
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
                if (ImGui::BeginTable("##command_params", 5, tableFlags))
                {
                    ImGui::TableSetupColumn("选择", ImGuiTableColumnFlags_WidthFixed, 52.0f);
                    ImGui::TableSetupColumn("参数");
                    ImGui::TableSetupColumn("标签");
                    ImGui::TableSetupColumn("单位", ImGuiTableColumnFlags_WidthFixed, 52.0f);
                    ImGui::TableSetupColumn("说明");
                    ImGui::TableHeadersRow();
                    for (uint32_t pi = 0; pi < command->param_count; ++pi)
                    {
                        if (!command->params)
                            break;
                        const RuiProtocolCommandParamDesc& param = command->params[pi];
                        if (query.empty() == false && !ProfileContains(command->name, query) &&
                            !ProfileContains(ProfileSafe(command->description), query) &&
                            !ProfileContains(ProfileSafe(param.name), query) &&
                            !ProfileContains(ProfileSafe(param.label), query))
                            continue;
                        ImGui::PushID(static_cast<int>(pi));
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        bool exists = false;
                        for (const auto& w : m_Profile.writable)
                            if (!w.command.empty() && w.command == command->name &&
                                w.field == ProfileSafe(param.name))
                                exists = true;
                        ImGui::BeginDisabled(exists);
                        if (ImGui::SmallButton(exists ? "已选" : "+W"))
                        {
                            hostprofile::WritableField w;
                            w.command = command->name;
                            w.field = ProfileSafe(param.name);
                            std::string base = command->name;
                            const std::string prefix = "MAV_CMD_";
                            if (base.rfind(prefix, 0) == 0)
                                base = base.substr(prefix.size());
                            base = ProfileLower(base) + "_" + w.field;
                            w.name = UniqueWritableName(m_Profile, base);
                            m_Profile.writable.push_back(std::move(w));
                        }
                        ImGui::EndDisabled();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(ProfileSafe(param.name));
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", ProfileSafe(param.label));
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", ProfileSafe(param.unit));
                        ImGui::TableNextColumn();
                        ImGui::TextWrapped("%s", ProfileSafe(param.description));
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
}

void ProtocolEditorPanel::DrawTypedFrameSettingsBody()
{
    // typed 协议没有自定义帧；这里沿用 raw 的 Frame Settings 折叠区，把
    // Profile 选择结果按 TX（可写字段）/ RX（只读字段）列出来，方便与 raw 编辑器对照。
    std::vector<std::pair<std::string, std::string>> tx;
    std::vector<std::pair<std::string, std::string>> rx;
    for (const auto& w : m_Profile.writable)
    {
        std::string hint = !w.command.empty() ? w.command : w.message;
        hint += "." + w.field;
        tx.emplace_back(w.HostId(), std::move(hint));
    }
    for (const auto& r : m_Profile.read)
        rx.emplace_back(r.HostId(), r.message + "." + r.field);
    auto drawColumn = [&](const char* childId, const char* title,
        const std::vector<std::pair<std::string, std::string>>& rows)
    {
        ImGui::TextDisabled("%s", title);
        ImGui::BeginChild(childId, ImVec2(0, 84), true);
        if (rows.empty())
            ImGui::TextDisabled("%s", TR("(empty)"));
        for (const auto& row : rows)
        {
            ImGui::TextUnformatted(row.first.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", row.second.c_str());
        }
        ImGui::EndChild();
    };
    if (ImGui::BeginTable("##typed_framecols", 2, ImGuiTableFlags_SizingStretchSame))
    {
        ImGui::TableNextColumn();
        drawColumn("##hosttxlist", "TX", tx);
        ImGui::TableNextColumn();
        drawColumn("##hostrxlist", "RX", rx);
        ImGui::EndTable();
    }
}

void ProtocolEditorPanel::DrawHostProfile()
{
    if (!m_PluginMode)
        return;
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.55f, 0.78f, 0.95f, 1.0f),
        "宿主字段选择 · Host Profile");
    ImGui::TextDisabled("只引用插件协议字典；read / writable 自动保存到当前 .protocol。");
    ImGui::TextDisabled("这里不保存字节布局、帧头、校验或偏移。");

    const bool readOnly = RuntimeManager::GlobalMode() != 0;
    ImGui::BeginDisabled(readOnly);
    if (ImGui::BeginTabBar("##host_profile_tabs"))
    {
        if (ImGui::BeginTabItem("只读字段"))
        {
            if (m_Profile.read.empty())
                ImGui::TextDisabled("尚未选择只读字段。到「协议字典」页勾选消息字段。");
            else
            {
                const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV |
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
                if (ImGui::BeginTable("##profile_read_fields", 8, flags))
                {
                    ImGui::TableSetupColumn("字典引用", ImGuiTableColumnFlags_WidthStretch, 1.8f);
                    ImGui::TableSetupColumn("分组", ImGuiTableColumnFlags_WidthFixed, 88.0f);
                    ImGui::TableSetupColumn("字段名", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                    ImGui::TableSetupColumn("scale", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                    ImGui::TableSetupColumn("offset", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                    ImGui::TableSetupColumn("bit", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                    ImGui::TableSetupColumn("单位", ImGuiTableColumnFlags_WidthFixed, 64.0f);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 30.0f);
                    ImGui::TableHeadersRow();
                    for (size_t i = 0; i < m_Profile.read.size(); ++i)
                    {
                        ImGui::PushID(static_cast<int>(i));
                        hostprofile::ReadField& r = m_Profile.read[i];
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::Text("%s.%s", r.message.c_str(), r.field.c_str());
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("宿主完整字段: %s", r.HostId().c_str());
                        ImGui::TableNextColumn();
                        ProfileTextInput("##group", r.group, 80, -1.0f);
                        ImGui::TableNextColumn();
                        ProfileTextInput("##name", r.name, 80, -1.0f);
                        ImGui::TableNextColumn();
                        ImGui::SetNextItemWidth(-1.0f);
                        ImGui::InputDouble("##scale", &r.scale, 0.0, 0.0, "%.5g");
                        ImGui::TableNextColumn();
                        ImGui::SetNextItemWidth(-1.0f);
                        ImGui::InputDouble("##offset", &r.offset, 0.0, 0.0, "%.5g");
                        ImGui::TableNextColumn();
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputInt("##bit", &r.bit, 0, 0))
                        {
                            if (r.bit < -1)
                                r.bit = -1;
                        }
                        ImGui::TableNextColumn();
                        ProfileTextInput("##unit", r.unit, 40, -1.0f);
                        ImGui::TableNextColumn();
                        const bool remove = ImGui::SmallButton("X");
                        ImGui::PopID();
                        if (remove)
                        {
                            m_Profile.read.erase(m_Profile.read.begin() +
                                static_cast<std::ptrdiff_t>(i));
                            --i;
                        }
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("可写字段"))
        {
            if (m_Profile.writable.empty())
                ImGui::TextDisabled("尚未选择可写字段。到「协议字典」页给命令参数/消息字段点 +W。");
            else
            {
                const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV |
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
                if (ImGui::BeginTable("##profile_writable_fields", 7, flags))
                {
                    ImGui::TableSetupColumn("宿主字段名", ImGuiTableColumnFlags_WidthFixed, 120.0f);
                    ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 52.0f);
                    ImGui::TableSetupColumn("字典引用", ImGuiTableColumnFlags_WidthStretch, 2.0f);
                    ImGui::TableSetupColumn("目标字段", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                    ImGui::TableSetupColumn("默认值", ImGuiTableColumnFlags_WidthFixed, 78.0f);
                    ImGui::TableSetupColumn("固定参数", ImGuiTableColumnFlags_WidthFixed, 82.0f);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 30.0f);
                    ImGui::TableHeadersRow();
                    for (size_t i = 0; i < m_Profile.writable.size(); ++i)
                    {
                        ImGui::PushID(static_cast<int>(i));
                        hostprofile::WritableField& w = m_Profile.writable[i];
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ProfileTextInput("##write_name", w.name, 96, -1.0f);
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s", !w.command.empty() ? "命令" : "消息");
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(!w.command.empty() ? w.command.c_str() : w.message.c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(w.field.c_str());
                        ImGui::TableNextColumn();
                        ImGui::SetNextItemWidth(-1.0f);
                        ImGui::InputDouble("##write_default", &w.defaultValue, 0.0, 0.0, "%.5g");
                        ImGui::TableNextColumn();
                        const std::string fixedText = ProfileFixedToText(w.fixed);
                        if (ImGui::SmallButton("编辑##fixed"))
                        {
                            m_FixedEditIndex = static_cast<int>(i);
                            m_FixedEditText = fixedText;
                            m_OpenFixedEditor = true;
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", fixedText.c_str());
                        ImGui::TableNextColumn();
                        const bool remove = ImGui::SmallButton("X");
                        ImGui::PopID();
                        if (remove)
                        {
                            m_Profile.writable.erase(m_Profile.writable.begin() +
                                static_cast<std::ptrdiff_t>(i));
                            --i;
                        }
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("协议字典"))
        {
            DrawDictionaryBrowser();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndDisabled();

    static std::string s_fixedError;
    if (m_OpenFixedEditor)
    {
        s_fixedError.clear();
        ImGui::OpenPopup("固定参数##profile_fixed_edit");
        m_OpenFixedEditor = false;
    }
    if (ImGui::BeginPopupModal("固定参数##profile_fixed_edit", nullptr,
        ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("固定字段（YAML flow map）");
        ImGui::TextDisabled("例: {param_id: SYSID_MYGCS, param_type: 9}；不需要固定字段时填 {}。");
        char buffer[1024]{};
        std::snprintf(buffer, sizeof(buffer), "%s", m_FixedEditText.c_str());
        if (ImGui::InputTextMultiline("##profile_fixed_yaml", buffer, sizeof(buffer),
            ImVec2(480.0f, 110.0f)))
            m_FixedEditText = buffer;
        if (!s_fixedError.empty())
            ImGui::TextColored(ImVec4(0.95f, 0.4f, 0.4f, 1.0f), "%s", s_fixedError.c_str());
        if (ImGui::Button("应用"))
        {
            std::vector<hostprofile::FixedValue> fixed;
            std::string error;
            if (ProfileParseFixedText(m_FixedEditText, fixed, error))
            {
                if (m_FixedEditIndex >= 0 &&
                    m_FixedEditIndex < static_cast<int>(m_Profile.writable.size()))
                    m_Profile.writable[static_cast<size_t>(m_FixedEditIndex)].fixed = std::move(fixed);
                ImGui::CloseCurrentPopup();
                m_FixedEditIndex = -1;
            }
            else
                s_fixedError = error;
        }
        ImGui::SameLine();
        if (ImGui::Button("取消"))
        {
            ImGui::CloseCurrentPopup();
            m_FixedEditIndex = -1;
        }
        ImGui::EndPopup();
    }

}

void ProtocolEditorPanel::DrawPluginDocument()
{
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    ImGui::BeginChild("##visual", ImVec2(m_ShowYaml ? avail.x - yamlW - 8.0f : 0.0f, 0), true);
    // 公共连接配置与所有协议共用；插件页只负责类型专属内容。
    LoadLinkConfigFromDoc();
    {
        const std::string before = LinkFingerprint(m_Model.Link());
        DrawCommConfig(true, false);
        ImGui::Separator();
        if (LinkFingerprint(m_Model.Link()) != before)
        {
            PersistLinkConfigToDoc();
            // 共享 comm 配置（transport/端口/串口参数）变了，插件页也必须立即重新读取；
            // 仅改连接配置不会切换协议类型，所以不能只依赖 Open/切换类型递增修订号。
            ++m_TypeRevision;
        }
    }
    DrawProtocolTypeCombo();
    ImGui::Separator();

    const int liveMode = RuntimeManager::GlobalMode();
    if (liveMode != 0 && !m_LiveHostProfile)
        SubscribeTypedLive();
    else if (liveMode == 0 && m_LiveHostProfile)
        UnsubscribeLive();

    // 与 raw 的 Frame Settings 相同：整个 typed 协议设置（TX/RX 选择、MAVLink
    // 插件设置、Host Profile 字典选择）都放进同一个折叠区，Live Frame 留在折叠区外。
    if (ImGui::CollapsingHeader(TR("Frame Settings"), ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawTypedFrameSettingsBody();
        ImGui::Separator();
        const bool hasProvider = m_PluginMgr && m_PluginMgr->HasProtocolProvider(m_ProtocolType);
        if (!hasProvider)
        {
            ImGui::TextWrapped("协议类型 '%s' 的插件不可用。请在插件管理中启用对应插件，或切换协议类型。",
                m_ProtocolType.c_str());
        }
        else
        {
            m_PluginMgr->DrawProtocolEditor(m_ProtocolType, m_Path, m_TypeRevision, m_TypeDoc);
        }
        DrawHostProfile();
    }
    ImGui::Separator();
    DrawTypedLiveFrame();

    {
        const std::string now = SerializeCurrent();
        if (!now.empty() && m_Session.Edited(now))
            filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
    }
    bool ok = false;
    std::string err;
    if (m_Session.Poll(ok, err))
    {
        if (ok)
            m_Status.Clear();
        else
            m_Status.Set(TR("Save failed: ") + err, true);
    }
    if (!m_Open && m_Session.Dirty())
        SaveNow();
    ImGui::EndChild();
    if (m_ShowYaml)
        filewin::DrawYamlPane(m_Path, SerializeCurrent());

    if (m_Session.ExternalChanged())
    {
        if (!m_Session.Dirty())
        {
            try
            {
                YAML::Node root = YAML::LoadFile(m_Path);
                std::string type = "raw";
                if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
                    type = root["type"].as<std::string>();
                if (type == m_ProtocolType)
                {
                    m_TypeDoc = root;
                    if (m_PluginMode)
                        LoadProfileForProtocol();
                    ++m_TypeRevision;
                    m_UndoSeen = SerializeCurrent();
                    m_UndoActiveId = 0;
                    m_Session.ExternalLoaded(m_UndoSeen);
                    m_Status.Set(TR("File changed on disk, reloaded"));
                }
                else
                {
                    Open(m_Path);
                }
            }
            catch (...)
            {
                m_Status.Set(TR("File changed on disk, reload failed"), true);
            }
        }
        else
        {
            m_Status.Set(TR("File changed on disk (your edits kept)"), true);
        }
    }
    UpdateUndoHistory();
    if (m_Status.error)
        m_Status.Draw();
}

bool ProtocolEditorPanel::CanUndo() const
{
    if (m_Session.CanUndoHistory())
        return true;
    if (m_UndoSeen.empty())
        return false;
    return SerializeCurrent() != m_UndoSeen;
}
bool ProtocolEditorPanel::CanRedo() const
{
    if (!m_Session.CanRedoHistory())
        return false;
    return m_UndoSeen.empty() || SerializeCurrent() == m_UndoSeen;
}

void ProtocolEditorPanel::CommitUndoSnapshot(const std::string& state)
{
    if (state.empty() || state == m_UndoSeen)
        return;
    if (m_UndoSeen.empty())
    {
        m_UndoSeen = state;
        return;
    }
    m_Session.PushCommand(std::make_unique<SnapshotCommand>(m_UndoSeen, state,
        [this](const std::string& text) { RestoreHistoryState(text); }));
    m_UndoSeen = state;
}

void ProtocolEditorPanel::PushUndo()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    // 连续文本/拖动编辑在帧末才提交；显式离散操作前先把上一笔落栈，
    // 避免“改 A 后立刻点 B”被合并成同一条撤销。
    CommitUndoSnapshot(SerializeCurrent());
}

void ProtocolEditorPanel::TrackEditBegin()
{
    // 连续的键盘/拖动编辑由 UpdateUndoHistory 根据 ImGui ActiveId 合并。
}

void ProtocolEditorPanel::TrackEditEnd()
{
    if (ImGui::IsItemDeactivatedAfterEdit() && RuntimeManager::GlobalMode() == 0)
        CommitUndoSnapshot(SerializeCurrent());
}

void ProtocolEditorPanel::UpdateUndoHistory()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    const std::string now = SerializeCurrent();
    if (now.empty())
        return;
    if (m_UndoSeen.empty())
    {
        m_UndoSeen = now;
        m_UndoActiveId = 0;
        return;
    }
    const ImGuiID active = GImGui ? GImGui->ActiveId : 0;
    if (now == m_UndoSeen)
    {
        m_UndoActiveId = active;
        return;
    }
    // 同一个控件持续输入/拖动期间先不落栈，结束时只生成一条撤销。
    // 从一个控件直接点到另一个控件时，在激活切换的那一帧把上一笔提交。
    if (active == 0 || (m_UndoActiveId != 0 && active != m_UndoActiveId))
        CommitUndoSnapshot(now);
    m_UndoActiveId = active;
}

void ProtocolEditorPanel::RestoreHistoryState(const std::string& text)
{
    try
    {
        const YAML::Node root = YAML::Load(text);
        std::string type = "raw";
        if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
            type = root["type"].as<std::string>();
        std::string lower = type;
        std::transform(lower.begin(), lower.end(), lower.begin(),
            [](unsigned char c) { return (char)std::tolower(c); });

        UnsubscribeLive();
        m_PendingType.clear();
        m_FixedEditIndex = -1;
        m_OpenFixedEditor = false;
        if (lower == "raw" || lower.empty())
        {
            proto::Model model;
            if (!model.Deserialize(text))
            {
                m_Status.Set(TR("Undo state is not a valid protocol"), true);
                return;
            }
            m_Model = std::move(model);
            m_PluginMode = false;
            m_ProtocolType = "raw";
            m_TypeDoc = YAML::Node();
            m_Profile = hostprofile::Profile{};
            m_FrameIndex = m_Model.Frames().empty() ? 0
                : std::clamp(m_FrameIndex, 0, (int)m_Model.Frames().size() - 1);
            m_Selected = -1;
        }
        else
        {
            m_Model = proto::Model{};
            m_PluginMode = true;
            m_ProtocolType = type;
            m_TypeDoc = root;
            LoadLinkConfigFromDoc();
            LoadProfileForProtocol();
            m_FrameIndex = 0;
            m_Selected = -1;
        }
        ++m_TypeRevision;
    }
    catch (...)
    {
        m_Status.Set(TR("Undo state is not valid YAML"), true);
    }
}

void ProtocolEditorPanel::Undo()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    // 如果当前控件还在编辑，把这一笔也先落栈，再撤销它；Ctrl+Z 不会丢字。
    CommitUndoSnapshot(SerializeCurrent());
    std::string snap;
    bool command = false;
    if (!m_Session.Undo(SerializeCurrent(), snap, command))
    {
        m_Status.Set(TR("Nothing to undo"));
        return;
    }
    if (command)
    {
        ImGui::ClearActiveID();
        m_UndoSeen = SerializeCurrent();
        m_UndoActiveId = 0;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Undone"));
    }
}
void ProtocolEditorPanel::Redo()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    CommitUndoSnapshot(SerializeCurrent());
    std::string snap;
    bool command = false;
    if (!m_Session.Redo(SerializeCurrent(), snap, command))
    {
        m_Status.Set(TR("Nothing to redo"));
        return;
    }
    if (command)
    {
        ImGui::ClearActiveID();
        m_UndoSeen = SerializeCurrent();
        m_UndoActiveId = 0;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Redone"));
    }
}
void ProtocolEditorPanel::MoveRow(int delta)
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)m_Model.Frames().size())
        return;
    auto& fields = m_Model.Frames()[m_FrameIndex].fields;
    const int to = m_Selected + delta;
    if (m_Selected < 0 || to < 0 || to >= (int)fields.size())
        return;
    PushUndo();
    std::swap(fields[m_Selected], fields[to]);
    m_Selected = to;
    m_Status.Set(TR("Field moved"));
}
void ProtocolEditorPanel::DeleteRow(int index)
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)m_Model.Frames().size())
        return;
    auto& fields = m_Model.Frames()[m_FrameIndex].fields;
    if (index < 0 || index >= (int)fields.size())
        return;
    PushUndo();
    fields.erase(fields.begin() + index);
    if (m_Selected >= (int)fields.size())
        m_Selected = (int)fields.size() - 1;
    m_Status.Set(TR("Field deleted"));
}
void ProtocolEditorPanel::InsertEmptyRow(int at)
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)m_Model.Frames().size())
        return;
    auto& fields = m_Model.Frames()[m_FrameIndex].fields;
    if (at < 0 || at >(int)fields.size())
        at = (int)fields.size();
    proto::FieldRow row;
    char name[64];
    int n = 1;
    do
    {
        std::snprintf(name, sizeof(name), "field%d", n++);
    } while (m_Model.HasName(m_Model.Frames()[m_FrameIndex], name));
    row.name = name;
    PushUndo();
    fields.insert(fields.begin() + at, row);
    m_Selected = at;
    m_Status.Set(TR("Empty field inserted"));
}
// ---------------------------------------------------------------------------
void ProtocolEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Protocol (*.protocol)|*.protocol||", "protocol");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    m_UndoSeen = SerializeCurrent();
    m_UndoActiveId = 0;
    if (SaveNow())
    {
        m_Status.Set(TR("Saved as ") + picked);
    }
    else
        m_Status.Set(TR("Save As failed"), true);
}
bool ProtocolEditorPanel::SaveNow()
{
    const std::string text = SerializeCurrent();
    if (text.empty())
        return false;
    const uint64_t gen = m_Session.Save(DocumentKind::Protocol, text + "\n");
    if (gen == 0)
        return false;
    m_Status.Set(TR("Saving..."));
    return true;
}
// ---------------------------------------------------------------------------
// 连接 + 帧设置
// ---------------------------------------------------------------------------
static bool InputTextString(const char* label, std::string& s, float width = 0.0f)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s", s.c_str());
    if (width > 0.0f) ImGui::SetNextItemWidth(width);
    if (ImGui::InputText(label, buf, sizeof(buf)))
    {
        s = buf;
        return true;
    }
    return false;
}
// 固定字节编辑器："FA AF" ↔ vector<int>
static bool InputHexBytes(const char* label, std::vector<int>& bytes, float width = 0.0f)
{
    static const void* owner = nullptr;
    static char buf[256] = {};
    if (owner != (const void*)&bytes)
    {
        owner = (const void*)&bytes;
        std::string text;
        char b[16];
        for (int v : bytes)
        {
            std::snprintf(b, sizeof(b), "%02X ", (unsigned)(v & 0xFF));
            text += b;
        }
        std::snprintf(buf, sizeof(buf), "%s", text.c_str());
    }
    if (width > 0.0f) ImGui::SetNextItemWidth(width);
    ImGui::InputText(label, buf, sizeof(buf));
    if (!ImGui::IsItemDeactivatedAfterEdit())
        return false;

    std::vector<int> parsed;
    const char* p = buf;
    while (*p)
    {
        while (*p == ' ' || *p == ',') ++p;
        if (!*p) break;
        char* end = nullptr;
        const long v = std::strtol(p, &end, 16);
        if (end == p || v < 0 || v > 255)
            return false;
        parsed.push_back((int)v);
        p = end;
    }
    bytes = std::move(parsed);
    return true;
}
// COM 口只读下拉：自动枚举当前可用端口，不允许手填。
// 旧版本 UI 曾把 "(no COM ports)" 这类提示词写进 com_port，这里统一当空值。
static bool DrawComPortCombo(const char* label, std::string& value, float width,
    const std::function<void()>& beforeChange)
{
    static std::vector<std::string> s_ports;
    static bool s_portsLoaded = false;

    if (value.rfind("(no ", 0) == 0 || value == "(no COM ports)")
        value.clear();

    bool detected = false;
    for (const auto& p : s_ports)
        if (p == value) { detected = true; break; }

    std::string preview;
    if (!value.empty())
        preview = detected ? value : (value + " (not detected)");
    else
        preview = (s_portsLoaded && s_ports.empty()) ? "(no COM ports)" : "Select...";

    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(label, preview.c_str()))
    {
        // 每次展开都重新扫描；在弹窗内刷新时也不关闭弹窗
        if (!s_portsLoaded || ImGui::IsWindowAppearing())
        {
            s_ports = ListAvailableComPorts();
            s_portsLoaded = true;
        }
        if (ImGui::Selectable(TR("Refresh"), false, ImGuiSelectableFlags_DontClosePopups))
        {
            s_ports = ListAvailableComPorts();
            s_portsLoaded = true;
        }
        ImGui::Separator();
        if (!value.empty() && !detected)
            ImGui::TextDisabled("%s (not detected)", value.c_str());
        if (s_ports.empty())
            ImGui::TextDisabled("%s", TR("No COM ports detected"));
        for (const auto& port : s_ports)
        {
            const bool selected = (port == value);
            if (ImGui::Selectable(port.c_str(), selected))
            {
                if (beforeChange) beforeChange();
                value = port;
                changed = true;
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}
static bool InputIntList(const char* label, std::vector<int>& v, float width = 140.0f)
{
    std::string s;
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (i) s += ",";
        s += std::to_string(v[i]);
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s", s.c_str());
    ImGui::SetNextItemWidth(width);
    if (ImGui::InputText(label, buf, sizeof(buf)))
    {
        v.clear();
        std::string cur;
        for (const char* p = buf; ; ++p)
        {
            if (*p == ',' || *p == '\0')
            {
                if (!cur.empty()) v.push_back(std::atoi(cur.c_str()));
                cur.clear();
                if (*p == '\0') break;
            }
            else if (*p != ' ') cur += *p;
        }
        return true;
    }
    return false;
}
void ProtocolEditorPanel::DrawCommConfig(bool showConnection, bool showFrameSettings)
{
    const bool readOnly = RuntimeManager::GlobalMode() != 0;
    proto::LinkConfig& link = m_Model.Link();
    // 连接设置也算模型数据：每个控件按"获得焦点记快照 / 失焦压栈"处理，
    // 和字段表的文本编辑一致，这样 Ctrl+Z 能回退连接参数。
    if (showConnection && ImGui::CollapsingHeader(TR("Connection"), ImGuiTreeNodeFlags_DefaultOpen))
    {
        // 显示名统一大写；存储值保持小写（Driver 和工程文件都按 "udp"/"tcp"/"serial" 判断）
        static const char* kTransportLabels[] = { "UDP", "TCP", "SERIAL" };
        static const char* kTransportIds[] = { "udp", "tcp", "serial" };
        std::string transport = link.transport;
        std::transform(transport.begin(), transport.end(), transport.begin(),
            [](unsigned char c) { return (char)std::tolower(c); });
        if (transport != "udp" && transport != "tcp" && transport != "serial")
            transport = "udp";
        int ti = (transport == "tcp") ? 1 : (transport == "serial" ? 2 : 0);
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::Combo("##transport", &ti, kTransportLabels, 3))
        {
            PushUndo();
            link.transport = kTransportIds[ti];
            // 切到串口时补一组可用默认值，避免旧文件里的 0 直接进 DCB
            if (link.transport == "serial")
            {
                if (link.baudRate <= 0) link.baudRate = 115200;
                if (link.dataBits < 0 || link.dataBits > 3) link.dataBits = 3;
                if (link.stopBits < 0 || link.stopBits > 2) link.stopBits = 0;
                if (link.parity < 0 || link.parity > 4) link.parity = 0;
            }
        }
        else if (link.transport != transport)
        {
            link.transport = transport;   // 旧文件/手改的大小写归一
        }
        ImGui::SameLine();

        // 发送节奏 + 连接/发送重试（两者语义不同，分开配置）
        auto drawRate = [&]() {
            ImGui::TextDisabled("频率");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(65.0f);
            ImGui::InputInt("##freq", &link.sendFreqHz, 0, 0);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
            ImGui::SameLine();
            ImGui::TextDisabled("Hz");
            ImGui::SameLine();
            ImGui::TextDisabled("连接重试");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(55.0f);
            if (ImGui::InputInt("##connretry", &link.connectRetry, 0, 0))
                link.connectRetry = std::clamp(link.connectRetry, 1, 20);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", "连接尝试次数（含首次）");
            ImGui::SameLine();
            ImGui::TextDisabled("发送重试");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(55.0f);
            if (ImGui::InputInt("##sendretry", &link.sendRetry, 0, 0))
                link.sendRetry = std::clamp(link.sendRetry, 1, 20);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", "每帧发送次数");
        };

        if (link.transport == "serial")
        {
            // 串口参数全部放在第一行：Serial | COM | baud | data | stop | parity | Hz | conn | send
            ImGui::TextDisabled(TR("Serial"));
            ImGui::SameLine();
            DrawComPortCombo("##com", link.comPort, 125.0f, [this]() { PushUndo(); });
            ImGui::SameLine();
            // 波特率：标准值下拉，同时保留下拉内的自定义输入
            static const int kBaudRates[] = { 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600 };
            static int s_customBaud = 0;
            char baudPreview[32];
            std::snprintf(baudPreview, sizeof(baudPreview), "%d", link.baudRate);
            ImGui::SetNextItemWidth(80.0f);
            if (ImGui::BeginCombo("##baud", baudPreview, ImGuiComboFlags_HeightLarge))
            {
                if (ImGui::IsWindowAppearing())
                    s_customBaud = link.baudRate;
                for (int br : kBaudRates)
                {
                    char label[16];
                    std::snprintf(label, sizeof(label), "%d", br);
                    if (ImGui::Selectable(label, link.baudRate == br))
                    {
                        PushUndo();
                        link.baudRate = br;
                    }
                }
                ImGui::Separator();
                ImGui::TextDisabled("%s", TR("Custom"));
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::InputInt("##custombaud", &s_customBaud, 0, 0))
                {
                    if (s_customBaud >= 300 && s_customBaud <= 10000000)
                        link.baudRate = s_customBaud;
                }
                if (ImGui::IsItemActivated()) TrackEditBegin();
                TrackEditEnd();
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", TR("Baud rate"));

            ImGui::SameLine();
            static const char* kDataBits[] = { "5", "6", "7", "8" };
            int dataBits = std::clamp(link.dataBits, 0, 3);
            ImGui::SetNextItemWidth(55.0f);
            if (ImGui::Combo("##dbits", &dataBits, kDataBits, 4))
            {
                PushUndo();
                link.dataBits = dataBits;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", TR("Data bits"));

            ImGui::SameLine();
            static const char* kStopBits[] = { "1", "1.5", "2" };
            int stopBits = std::clamp(link.stopBits, 0, 2);
            ImGui::SetNextItemWidth(60.0f);
            if (ImGui::Combo("##sbits", &stopBits, kStopBits, 3))
            {
                PushUndo();
                link.stopBits = stopBits;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", TR("Stop bits"));

            ImGui::SameLine();
            static const char* kParity[] = { "None", "Odd", "Even", "Mark", "Space" };
            int parity = std::clamp(link.parity, 0, 4);
            ImGui::SetNextItemWidth(75.0f);
            if (ImGui::Combo("##parity", &parity, kParity, 5))
            {
                PushUndo();
                link.parity = parity;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", TR("Parity"));
            ImGui::NewLine();
            drawRate();
        }
        else
        {
            // UDP/TCP：local 都是"本机端口"——UDP 用于收回包，TCP 作为客户端源端口
            ImGui::TextDisabled("主机");
            ImGui::SameLine();
            InputTextString("##host", link.host, 160.0f);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
            ImGui::SameLine();
            ImGui::TextDisabled("远端");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputInt("##rport", &link.remotePort, 0, 0);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
            ImGui::SameLine();
            ImGui::TextDisabled("本地");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputInt("##lport", &link.localPort, 0, 0);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
            ImGui::NewLine();
            drawRate();
        }
    }
    if (!showFrameSettings)
        return;
    auto& frames = m_Model.Frames();
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)frames.size())
        m_FrameIndex = frames.empty() ? 0 : (int)frames.size() - 1;
    if (ImGui::CollapsingHeader(TR("Frame Settings"), ImGuiTreeNodeFlags_DefaultOpen))
    {
        int addDir = 0;        // 1=TX, 2=RX
        int deleteIndex = -1;
        auto isDir = [](const proto::Frame& fr, const char* dir) {
            return (std::string(dir) == "RX") ? fr.dir == "RX" : fr.dir != "RX";
            };
        auto drawColumn = [&](const char* childId, const char* title, const char* dir) {
            ImGui::TextDisabled("%s", title);
            ImGui::BeginChild(childId, ImVec2(0, 84), true);
            if (!readOnly && ImGui::BeginPopupContextWindow("##colctx",
                ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
            {
                if (ImGui::MenuItem(TR("Add TX Frame"))) addDir = 1;
                if (ImGui::MenuItem(TR("Add RX Frame"))) addDir = 2;
                ImGui::EndPopup();
            }
            bool any = false;
            for (int i = 0; i < (int)frames.size(); ++i)
            {
                if (!isDir(frames[i], dir))
                    continue;
                any = true;
                ImGui::PushID(i);
                if (m_RenameIndex == i)
                {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "%s", frames[i].name.c_str());
                    ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
                    const bool enter = ImGui::InputText("##rename", buf, sizeof(buf),
                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                    if (enter || ImGui::IsItemDeactivatedAfterEdit())
                    {
                        if (m_RenameIndex == i)
                        {
                            PushUndo();
                            frames[i].name = buf;
                            m_RenameIndex = -1;
                        }
                    }
                    else if (ImGui::IsItemDeactivated())
                    {
                        // Esc / 点别处放弃改名
                        m_RenameIndex = -1;
                    }
                }
                else
                {
                    const char* label = frames[i].name.empty() ? TR("(unnamed)") : frames[i].name.c_str();
                    const bool selected = (m_FrameIndex == i);
                    if (selected)
                    {
                        ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
                        accent.w = 0.30f;
                        ImGui::PushStyleColor(ImGuiCol_Header, accent);
                    }
                    if (ImGui::Selectable(label, selected,
                        ImGuiSelectableFlags_AllowDoubleClick))
                    {
                        m_FrameIndex = i;
                        m_Selected = -1;
                        if (!readOnly && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                            m_RenameIndex = i;
                    }
                    if (selected)
                        ImGui::PopStyleColor();
                    if (!readOnly && ImGui::BeginPopupContextItem("##framectx"))
                    {
                        if (ImGui::MenuItem(TR("Rename")))
                            m_RenameIndex = i;
                        if (ImGui::MenuItem(TR("Delete Frame")))
                        {
                            deleteIndex = i;
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::EndPopup();
                    }
                }
                ImGui::PopID();
            }
            if (!any)
                ImGui::TextDisabled("%s", TR("Right-click to add"));
            ImGui::EndChild();
        };

        if (ImGui::BeginTable("##framecols", 2, ImGuiTableFlags_SizingStretchSame))
        {
            ImGui::TableNextColumn();
            drawColumn("##txlist", "TX", "TX");
            ImGui::TableNextColumn();
            drawColumn("##rxlist", "RX", "RX");
            ImGui::EndTable();
        }

        if (!readOnly && deleteIndex >= 0 && deleteIndex < (int)frames.size())
        {
            PushUndo();
            frames.erase(frames.begin() + deleteIndex);
            if (deleteIndex < m_FrameIndex)
                --m_FrameIndex;
            m_RenameIndex = -1;
            m_Selected = -1;
            if (m_FrameIndex >= (int)frames.size())
                m_FrameIndex = frames.empty() ? 0 : (int)frames.size() - 1;
        }
        if (!readOnly && addDir != 0)
        {
            PushUndo();
            const bool rx = (addDir == 2);
            proto::Frame nf;
            nf.dir = rx ? "RX" : "TX";
            const std::string base = rx ? "Recv" : "Frame";
            int suffix = 1;
            for (;;)
            {
                nf.name = base + std::to_string(suffix++);
                const bool exists = std::any_of(frames.begin(), frames.end(),
                    [&](const proto::Frame& x) { return x.name == nf.name; });
                if (!exists)
                    break;
            }
            // 不再自动生成 commandBytes：命令用一个 const 字段表示即可
            frames.push_back(std::move(nf));
            m_FrameIndex = (int)frames.size() - 1;
            m_Selected = -1;
        }

        if (frames.empty())
        {
            ImGui::TextDisabled("%s", TR("No frames yet. Right-click a column to add."));
            return;
        }
        if (m_FrameIndex < 0 || m_FrameIndex >= (int)frames.size())
            m_FrameIndex = 0;
    }
}
void ProtocolEditorPanel::DrawTable()
{
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)m_Model.Frames().size())
    {
        ImGui::TextDisabled(TR("No frame"));
        return;
    }
    auto& frame = m_Model.Frames()[m_FrameIndex];
    auto& fields = frame.fields;
    const bool readOnly = RuntimeManager::GlobalMode() != 0;
    if (m_Selected >= (int)fields.size())
        m_Selected = fields.empty() ? -1 : (int)fields.size() - 1;

    // ---- 横向帧条：顺序就是线上顺序，块宽按字节数 ----
    bool addFieldRequested = false;
    ImGui::Text("%s", TR("Frame Layout"));
    ImGui::SameLine();
    if (readOnly)
        ImGui::BeginDisabled();
    if (ImGui::Checkbox(TR("Big Endian"), &frame.bigEndian))
        PushUndo();
    if (readOnly)
        ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s %d B   %s %d B", TR("Payload"),
        proto::Model::PayloadSize(frame), TR("Frame"), proto::Model::FrameSize(frame));
    ImGui::SameLine();
    ImGui::TextDisabled("· %s", TR("Right-click to add a field."));
    ImGui::BeginChild("##framestrip", ImVec2(0, 92), true,
        ImGuiWindowFlags_HorizontalScrollbar);
    if (!readOnly && ImGui::BeginPopupContextWindow("##stripctx",
        ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem(TR("Add Field")))
            addFieldRequested = true;
        if (ImGui::MenuItem(TR("Insert Snippet")))
        {
            m_ShowInsert = true;
            ImGui::OpenPopup("##insert_fragment");
        }
        ImGui::EndPopup();
    }
    if (fields.empty())
        ImGui::TextDisabled("%s", TR("Right-click to add a field."));

    int moveFrom = -1;
    int moveTo = -1;
    int insertAt = -1;
    int deleteAt = -1;
    int offset = 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < (int)fields.size(); ++i)
    {
        proto::FieldRow& row = fields[i];
        const int size = proto::Model::RowSize(row);
        const float w = 84.0f + std::min(118.0f, (float)(size > 1 ? (size - 1) * 14 : 0));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 sz(w, 66.0f);
        ImGui::PushID(i);
        ImGui::InvisibleButton("##blk", sz);
        const bool hovered = ImGui::IsItemHovered();
        const bool selected = (m_Selected == i);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            m_Selected = i;

        const bool fixed = (row.source == proto::FieldSource::Fixed);
        const ImU32 fill = selected ? ImGui::GetColorU32(ImGuiCol_Header)
            : hovered ? ImGui::GetColorU32(ImGuiCol_HeaderHovered)
            : fixed ? ImGui::GetColorU32(ImGuiCol_FrameBg)
            : ImGui::GetColorU32(ImGuiCol_ChildBg);
        const ImU32 border = selected ? UI::Color::Accent()
            : ImGui::GetColorU32(ImGuiCol_Border);
        dl->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), fill, 4.0f);
        dl->AddRect(p, ImVec2(p.x + sz.x, p.y + sz.y), border, 4.0f, 0, selected ? 2.0f : 1.0f);

        ImGui::PushClipRect(p, ImVec2(p.x + sz.x, p.y + sz.y), true);
        const ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
        const ImU32 muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        char line[96];
        std::snprintf(line, sizeof(line), "%s", row.name.empty() ? "(unnamed)" : row.name.c_str());
        dl->AddText(ImVec2(p.x + 8, p.y + 7), textCol, line);
        std::snprintf(line, sizeof(line), "%s  %dB", kTypeNames[TypeIndex(row.scalar)], size);
        dl->AddText(ImVec2(p.x + 8, p.y + 27), muted, line);
        std::snprintf(line, sizeof(line), "@%d  %s", offset,
            SourceUi(row.source));
        dl->AddText(ImVec2(p.x + 8, p.y + 46), muted, line);
        ImGui::PopClipRect();

        if (hovered)
        {
            ImGui::BeginTooltip();
            ImGui::Text("%s", row.name.c_str());
            ImGui::TextDisabled("%s  %d B  %s %d", kTypeNames[TypeIndex(row.scalar)], size,
                TR("Offset"), offset);
            if (fixed) ImGui::TextDisabled("%s", TR("Fixed Value"));
            ImGui::EndTooltip();
        }

        // 拖动排序
        if (!readOnly && ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("PROTO_FIELD", &i, sizeof(int));
            ImGui::TextUnformatted(row.name.c_str());
            ImGui::EndDragDropSource();
        }
        if (!readOnly && ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("PROTO_FIELD"))
            {
                moveFrom = *(const int*)payload->Data;
                moveTo = i;
            }
            ImGui::EndDragDropTarget();
        }

        // 右键：插入 / 删除
        if (!readOnly && ImGui::BeginPopupContextItem("##fieldctx"))
        {
            if (ImGui::MenuItem(TR("Insert Before")))
            {
                insertAt = i;
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem(TR("Add Field")))
            {
                insertAt = i + 1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(TR("Delete Field")))
            {
                deleteAt = i;
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(TR("Insert Snippet")))
            {
                m_ShowInsert = true;
                ImGui::OpenPopup("##insert_fragment");
            }
            ImGui::EndPopup();
        }

        ImGui::PopID();
        offset += size;
        if (i + 1 < (int)fields.size())
            ImGui::SameLine(0, 6);
    }

    // 右键/拖动都在绘制结束后统一改 vector，避免迭代器失效
    if (deleteAt >= 0 && deleteAt < (int)fields.size())
    {
        if (m_Selected == deleteAt)
            m_Selected = -1;
        DeleteRow(deleteAt);
    }
    else if (insertAt >= 0)
    {
        InsertEmptyRow(insertAt);
    }
    else if (!readOnly && addFieldRequested)
    {
        InsertEmptyRow(m_Selected >= 0 ? m_Selected + 1 : -1);
    }
    else if (!readOnly && moveFrom >= 0 && moveTo >= 0 && moveFrom != moveTo
        && moveFrom < (int)fields.size() && moveTo < (int)fields.size())
    {
        PushUndo();
        proto::FieldRow moved = std::move(fields[moveFrom]);
        fields.erase(fields.begin() + moveFrom);
        fields.insert(fields.begin() + moveTo, std::move(moved));
        m_Selected = moveTo;
    }
    ImGui::EndChild();

    ImGui::Text(TR("%s %s   %d fields   %d bytes"),
        TR("Current Frame"), frame.name.c_str(),
        (int)fields.size(), proto::Model::FrameSize(frame));

    // ---- 下方属性面板：只编辑当前选中的字段 ----
    ImGui::Separator();
    if (m_Selected < 0 || m_Selected >= (int)fields.size())
    {
        ImGui::TextDisabled("%s", TR("Select a field above to edit its properties."));
        return;
    }

    proto::FieldRow& row = fields[m_Selected];
    if (readOnly)
        ImGui::BeginDisabled();
    ImGui::PushID(m_Selected);
    ImGui::Separator();
    ImGui::Text("%s", TR("Field Properties"));
    if (readOnly)
    {
        const auto lit = m_LiveValues.find(row.name);
        ImGui::SameLine();
        ImGui::TextDisabled("%s %s", TR("Live:"),
            lit == m_LiveValues.end() ? "--" : std::to_string(lit->second).c_str());
    }
    static const char* kSourceNames[] = { "固定", "计算", "可写" };
    static const char* kComputeNames[] = { "长度", "和校验 8", "异或 8", "CRC16", "CRC16-XMODEM" };
    static const proto::FieldCompute kComputeValues[] = {
        proto::FieldCompute::Length, proto::FieldCompute::Sum8, proto::FieldCompute::Xor8,
        proto::FieldCompute::Crc16, proto::FieldCompute::Crc16Xmodem
    };
    static const char* kCoverNames[] = { "负载", "之前全部" };

    if (ImGui::BeginTable("##fieldprops", 3, ImGuiTableFlags_SizingStretchSame))
    {
        // 第一行：身份 + 类型 + 来源
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("%s", TR("Name"));
        ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
        InputTextString("##pname", row.name);
        if (ImGui::IsItemActivated()) TrackEditBegin();
        TrackEditEnd();

        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", TR("Type"));
        if (row.source == proto::FieldSource::Computed)
        {
            ImGui::TextDisabled("%s", TypeUi(row.scalar));
        }
        else
        {
            int ti = TypeIndex(row.scalar);
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            if (ImGui::Combo("##ptype", &ti, kTypeNames, kTypeCount))
            {
                PushUndo();
                row.scalar = kTypeValues[ti];
                if (row.scalar == proto::ScalarType::Bytes)
                {
                    row.source = proto::FieldSource::Fixed;
                }
                else
                {
                    row.rawData.clear();
                    row.source = proto::FieldSource::Writable;
                }
            }
        }

        ImGui::TableSetColumnIndex(2);
        ImGui::TextDisabled("%s", TR("Source"));
        int source = (int)row.source;
        if (row.scalar == proto::ScalarType::Bytes)
            source = (int)proto::FieldSource::Fixed;
        ImGui::BeginDisabled(row.scalar == proto::ScalarType::Bytes);
        ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
        if (ImGui::Combo("##psource", &source, kSourceNames, 3))
        {
            PushUndo();
            row.source = (proto::FieldSource)source;
            if (row.source == proto::FieldSource::Fixed)
            {
                row.compute = proto::FieldCompute::None;
            }
        else if (row.source == proto::FieldSource::Writable)
        {
            ImGui::TextDisabled("%s", TR("Default"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            float v = (float)row.defaultValue;
            if (ImGui::DragFloat("##pdefault", &v, 0.01f, 0.0f, 0.0f, "%.3f"))
                row.defaultValue = v;
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
        }
            else if (row.source == proto::FieldSource::Computed)
            {
                row.rawData.clear();
                row.visible = false;
                if (row.compute == proto::FieldCompute::None)
                    row.compute = proto::FieldCompute::Length;
                if (row.compute == proto::FieldCompute::Length)
                    row.cover = proto::FieldCover::Payload;
                row.scalar = (row.compute == proto::FieldCompute::Length ||
                    row.compute == proto::FieldCompute::Crc16 ||
                    row.compute == proto::FieldCompute::Crc16Xmodem)
                    ? proto::ScalarType::U16 : proto::ScalarType::U8;
            }
            else
            {
                row.compute = proto::FieldCompute::None;
            }
        }
        ImGui::EndDisabled();

        // 第二行：值 / 计算 / 单位 + 可见性 + 分组
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (row.source == proto::FieldSource::Fixed)
        {
            ImGui::TextDisabled("%s", TR("Value"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            if (row.scalar == proto::ScalarType::Bytes)
                InputHexBytes("##pbytes", row.rawData);
            else
            {
                float v = (float)row.fixValue;
                if (ImGui::DragFloat("##pfix", &v, 1.0f, 0.0f, 0.0f, "%.3f"))
                    row.fixValue = v;
            }
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
        }
        else if (row.source == proto::FieldSource::Computed)
        {
            int compute = 0;
            for (int i = 0; i < 5; ++i)
                if (kComputeValues[i] == row.compute) { compute = i; break; }
            ImGui::TextDisabled("%s", TR("Compute"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            if (ImGui::Combo("##pcompute", &compute, kComputeNames, 5))
            {
                PushUndo();
                row.compute = kComputeValues[compute];
                if (row.compute == proto::FieldCompute::Length)
                    row.cover = proto::FieldCover::Payload;
                row.scalar = (row.compute == proto::FieldCompute::Length ||
                    row.compute == proto::FieldCompute::Crc16 ||
                    row.compute == proto::FieldCompute::Crc16Xmodem)
                    ? proto::ScalarType::U16 : proto::ScalarType::U8;
            }
        }
        else
        {
            if (row.source == proto::FieldSource::Writable)
            {
                ImGui::TextDisabled("%s", TR("Initial"));
                ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
                float dv = (float)row.defaultValue;
                if (ImGui::DragFloat("##pinit", &dv, 0.01f, 0.0f, 0.0f, "%.3f"))
                    row.defaultValue = dv;
                if (ImGui::IsItemActivated()) TrackEditBegin();
                TrackEditEnd();
            }
            ImGui::TextDisabled("%s", TR("Unit"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            InputTextString("##punit", row.unit);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
        }

        const bool computedCover = (row.source == proto::FieldSource::Computed &&
            row.compute != proto::FieldCompute::Length);
        ImGui::TableSetColumnIndex(1);
        if (computedCover)
        {
            ImGui::TextDisabled("%s", TR("Cover"));
            int cover = (row.cover == proto::FieldCover::AllPrevious) ? 1 : 0;
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            if (ImGui::Combo("##pcover", &cover, kCoverNames, 2))
            {
                PushUndo();
                row.cover = cover ? proto::FieldCover::AllPrevious : proto::FieldCover::Payload;
            }
        }
        else
        {
            ImGui::TextDisabled("%s", TR("Visible"));
            if (ImGui::Checkbox("##pvisible", &row.visible))
                PushUndo();
        }

        ImGui::TableSetColumnIndex(2);
        if (computedCover)
        {
            ImGui::TextDisabled("%s", TR("Visible"));
            if (ImGui::Checkbox("##pvisible2", &row.visible))
                PushUndo();
        }
        else
        {
            ImGui::TextDisabled("%s", TR("Group"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            InputTextString("##pgroup", row.group);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
        }

        if (computedCover)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", TR("Group"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            InputTextString("##pgroup2", row.group);
            if (ImGui::IsItemActivated()) TrackEditBegin();
            TrackEditEnd();
        }
        // 类型属性：范围 / 步进 / 小数位 / 枚举 / Bool 标签
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("%s", TR("Range"));
        ImGui::SetNextItemWidth(90.0f);
        float rmin = (float)row.rangeMin;
        if (ImGui::DragFloat("##rmin", &rmin, 0.01f, 0.0f, 0.0f, "%.3f")) { row.rangeMin = rmin; row.hasRange = true; }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        float rmax = (float)row.rangeMax;
        if (ImGui::DragFloat("##rmax", &rmax, 0.01f, 0.0f, 0.0f, "%.3f")) { row.rangeMax = rmax; row.hasRange = true; }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", TR("Step"));
        ImGui::SetNextItemWidth(100.0f);
        float step = (float)row.step;
        if (ImGui::DragFloat("##pstep", &step, 0.01f, 0.0f, 0.0f, "%.3f")) row.step = step;
        ImGui::TableSetColumnIndex(2);
        ImGui::TextDisabled("%s", TR("Decimals"));
        ImGui::SetNextItemWidth(80.0f);
        ImGui::DragInt("##pdec", &row.decimals, 1.0f, 0, 9);

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("%s", TR("Enum"));
        static int s_EnumRow = -1;
        static char s_EnumBuf[512] = {};
        if (s_EnumRow != m_Selected)
        {
            s_EnumRow = m_Selected;
            std::string text;
            for (const auto& e : row.enums)
            {
                if (!text.empty()) text += ";";
                text += std::to_string(e.value) + "=" + e.label;
            }
            std::snprintf(s_EnumBuf, sizeof(s_EnumBuf), "%s", text.c_str());
        }
        ImGui::SetNextItemWidth(std::min(360.0f, ImGui::GetContentRegionAvail().x));
        if (ImGui::InputText("##penum", s_EnumBuf, sizeof(s_EnumBuf)))
        {
            row.enums.clear();
            std::string text = s_EnumBuf;
            size_t start = 0;
            while (start <= text.size())
            {
                const size_t semi = text.find(';', start);
                const std::string one = text.substr(start, semi == std::string::npos ? std::string::npos : semi - start);
                const size_t eq = one.find('=');
                if (eq != std::string::npos)
                {
                    proto::EnumOption opt;
                    opt.value = std::atoi(one.substr(0, eq).c_str());
                    opt.label = one.substr(eq + 1);
                    if (!opt.label.empty()) row.enums.push_back(std::move(opt));
                }
                if (semi == std::string::npos) break;
                start = semi + 1;
            }
        }

        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", TR("True / False"));
        ImGui::SetNextItemWidth(100.0f);
        InputTextString("##ptrue", row.trueLabel);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        InputTextString("##pfalse", row.falseLabel);
        ImGui::EndTable();
    }
    if (readOnly)
        ImGui::EndDisabled();
    ImGui::TextDisabled("%s %d B   %s %d", TR("Size"), proto::Model::RowSize(row),
        TR("Offset"),
        (int)std::accumulate(fields.begin(), fields.begin() + m_Selected, 0,
            [](int n, const proto::FieldRow& f) { return n + proto::Model::RowSize(f); }));
    ImGui::PopID();
}
// 帧结构 / 字段偏移一览（对应旧版 "Send Frame Format"）
namespace
{
    std::string LiveSystemStem(const std::string& protocolPath)
    {
        const std::filesystem::path file = std::filesystem::u8path(protocolPath);
        std::string sys = file.parent_path().filename().string();
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(file.parent_path(), ec))
        {
            if (e.path().extension() == ".rbt")
            {
                sys = e.path().stem().string();
                break;
            }
        }
        return sys;
    }

    std::string LiveChannelPath(std::string id)
    {
        for (char& c : id)
            if (c == '.')
                c = '/';
        return id;
    }

    // 原始帧和 typed 协议共用的 Live Frame 展示模型。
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

    void DrawLiveFrameView(const LiveFrameView& view)
    {
        ImGui::Spacing();
        if (!ImGui::CollapsingHeader(TR("Live Frame"), ImGuiTreeNodeFlags_DefaultOpen))
            return;
        if (!view.subscribed)
        {
            ImGui::TextDisabled("%s", TR("未订阅"));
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
            ImGui::TextDisabled("%s %d B", TR("完整帧:"), (int)view.bytes.size());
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

void ProtocolEditorPanel::SubscribeLive(const proto::Frame& frame)
{
    UnsubscribeLive();
    const std::filesystem::path file = std::filesystem::u8path(m_Path);
    const std::string sys = LiveSystemStem(m_Path);
    const std::string proto = file.stem().string();
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    for (const auto& field : frame.fields)
    {
        if (field.source != proto::FieldSource::Writable)
            continue;
        const std::string id = sys + "/protocol/" + proto + "/" + frame.name + "/" + field.name;
        m_LiveTokens.push_back(hub.AddValueListener(id, 0,
            [this, name = field.name](const channels::Snapshot& s) {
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

void ProtocolEditorPanel::SubscribeTypedLive()
{
    UnsubscribeLive();
    const std::filesystem::path file = std::filesystem::u8path(m_Path);
    const std::string sys = LiveSystemStem(m_Path);
    const std::string proto = file.stem().string();
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    auto listen = [&](const std::string& key)
    {
        const std::string id = sys + "/protocol/" + proto + "/" + LiveChannelPath(key);
        m_LiveTokens.push_back(hub.AddValueListener(id, 0,
            [this, key](const channels::Snapshot& s) {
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

void ProtocolEditorPanel::DrawLiveFrame(const proto::Frame& frame)
{
    LiveFrameView view;
    view.subscribed = !m_SubscribedFrame.empty();
    if (view.subscribed)
    {
        view.state = frame.name + "  " +
            (m_LiveState.empty() ? "-" : m_LiveState) + "  " +
            (m_LiveFrameBytes.empty() ? TR("等待数据") : "");
        view.bytes = m_LiveFrameBytes;
    }
    DrawLiveFrameView(view);
}

void ProtocolEditorPanel::DrawTypedLiveFrame()
{
    LiveFrameView view;
    view.subscribed = m_LiveHostProfile;
    if (view.subscribed)
    {
        const int mode = RuntimeManager::GlobalMode();
        view.state = std::filesystem::u8path(m_Path).stem().string() +
            "  ·  Host Profile  ·  " +
            (mode == (int)RuntimeManager::Mode::Preview ? "模拟中" : "运行中");
        auto addSample = [&](const std::string& key, const std::string& unit)
        {
            LiveFrameView::Sample sample;
            sample.name = key;
            sample.unit = unit;
            const auto text = m_LiveTextValues.find(key);
            const auto value = m_LiveValues.find(key);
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

void ProtocolEditorPanel::DrawFrameFormat(const proto::Frame& frame)
{
    if (RuntimeManager::GlobalMode() != 0 && m_SubscribedFrame != frame.name)
        SubscribeLive(frame);
    if (!ImGui::CollapsingHeader(TR("Frame Format"), ImGuiTreeNodeFlags_DefaultOpen))
        return;

    std::string structure;
    int total = 0;
    auto addBlock = [&](const std::string& label, int bytes) {
        if (bytes <= 0) return;
        if (!structure.empty()) structure += " ";
        structure += "[" + label + "]";
        total += bytes;
        };
    for (const auto& r : frame.fields)
    {
        std::string label = r.name;
        if (r.source == proto::FieldSource::Computed)
            label = ComputeUi(r.compute);
        addBlock(label, proto::Model::RowSize(r));
    }
    ImGui::TextWrapped("%s %s", TR("Structure:"), structure.c_str());
    ImGui::Text("%s %d   %s %d", TR("Frame size:"), total,
        TR("Payload:"), proto::Model::PayloadSize(frame));

    ImGui::Spacing();
    ImGui::TextDisabled("%s", TR("Field Layout:"));
    int offset = 0;
    for (const auto& r : frame.fields)
    {
        const int sz = proto::Model::RowSize(r);
        char line[256];
        std::snprintf(line, sizeof(line), "  [%2d-%2d] %-24s", offset, offset + sz - 1,
            r.name.empty() ? "(unnamed)" : r.name.c_str());
        ImGui::TextUnformatted(line);
        ImGui::SameLine();
        if (r.source == proto::FieldSource::Computed)
        {
            ImGui::TextDisabled("[%s, %s, %d B]", ComputeUi(r.compute),
                CoverUi(r.cover), sz);
        }
        else
        {
            ImGui::TextDisabled("[%s, %s, %d B]", TypeUi(r.scalar),
                SourceUi(r.source), sz);
        }
        offset += sz;
    }
}
void ProtocolEditorPanel::DrawInsertPopup()
{
    if (!m_ShowInsert)
        return;
    ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("##insert_fragment", nullptr, ImGuiWindowFlags_NoSavedSettings))
        return;
    // 片段库目录（插件管理，没有插件也能手放文件）
    static std::vector<std::string> snippetFiles;
    static int snippetSel = 0;
    static bool scannedOnce = false;
    auto scanSnippets = [&]() {
        snippetFiles.clear();
        for (const char* dir : { "../../../plugins/snippet_library/data/snippets",
                                "plugins/snippet_library/data/snippets",
                                "../../../asset/file/Beyond/snippets" })
        {
            std::error_code ec;
            if (!std::filesystem::exists(std::filesystem::u8path(dir), ec))
                continue;
            for (const auto& e : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec))
            {
                if (e.is_regular_file())
                    snippetFiles.push_back(e.path().string());
            }
            break;
        }
        };
    if (!scannedOnce)
    {
        scannedOnce = true;
        scanSnippets();
    }
    if (ImGui::Button(TR("Refresh Snippets")))
        scanSnippets();
    ImGui::SameLine();
    if (!snippetFiles.empty())
    {
        ImGui::SetNextItemWidth(280.0f);
        const std::string curName = std::filesystem::u8path(snippetFiles[snippetSel]).filename().string();
        const char* cur = curName.c_str();
        if (ImGui::BeginCombo("##snippetfile", cur))
        {
            for (int i = 0; i < (int)snippetFiles.size(); ++i)
            {
                const std::string label = std::filesystem::u8path(snippetFiles[i]).filename().string();
                if (ImGui::Selectable(label.c_str(), i == snippetSel))
                {
                    snippetSel = i;
                    std::FILE* fp = nullptr;
                    if (fopen_s(&fp, snippetFiles[i].c_str(), "rb") == 0 && fp)
                    {
                        char tmp[8192] = {};
                        const size_t n = std::fread(tmp, 1, sizeof(tmp) - 1, fp);
                        std::fclose(fp);
                        m_SnippetText.assign(tmp, n);
                        m_SnippetParsed = false;
                    }
                }
            }
            ImGui::EndCombo();
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled(TR("Or paste directly"));
    ImGui::TextDisabled(TR("Snippet YAML (line list, supports {i})"));
    static char buf[8192] = {};
    if (m_SnippetText.size() >= sizeof(buf))
        m_SnippetText.resize(sizeof(buf) - 1);
    std::snprintf(buf, sizeof(buf), "%s", m_SnippetText.c_str());
    if (ImGui::InputTextMultiline("##snippet", buf, sizeof(buf), ImVec2(-1, 140)))
    {
        m_SnippetText = buf;
        m_SnippetParsed = false;
    }
    if (ImGui::Button(TR("Parse")))
    {
        m_SnippetErr.clear();
        m_SnippetRows.clear();
        m_SnippetParsed = proto::Model::ParseFragment(m_SnippetText, m_SnippetRows, m_SnippetErr);
        m_SnippetPicked.assign(m_SnippetRows.size(), 1);
    }
    if (!m_SnippetErr.empty())
        ImGui::TextColored(UI::Color::WarningV4(), "%s", m_SnippetErr.c_str());
    if (m_SnippetParsed && !m_SnippetRows.empty())
    {
        ImGui::Separator();
        ImGui::Text(TR("%d rows. Select fields to insert:"), (int)m_SnippetRows.size());
        if (ImGui::BeginChild("##picks", ImVec2(0, 140), true))
        {
            for (int i = 0; i < (int)m_SnippetRows.size(); ++i)
            {
                bool on = m_SnippetPicked[i] != 0;
                if (ImGui::Checkbox(m_SnippetRows[i].name.c_str(), &on))
                    m_SnippetPicked[i] = on ? 1 : 0;
                ImGui::SameLine();
                ImGui::TextDisabled("%s", TypeUi(m_SnippetRows[i].scalar));
            }
        }
        ImGui::EndChild();
        ImGui::SetNextItemWidth(80);
        ImGui::InputInt(TR("{i} From"), &m_IdxFrom);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80);
        ImGui::InputInt(TR("{i} To"), &m_IdxTo);
    }
    // ---- 插入位置 ----
    if (m_FrameIndex >= 0 && m_FrameIndex < (int)m_Model.Frames().size())
    {
        const int total = (int)m_Model.Frames()[m_FrameIndex].fields.size();
        static int posMode = 0;   // 0 末尾 / 1 选中行之前 / 2 选中行之后
        ImGui::SetNextItemWidth(150.0f);
        ImGui::Combo("##pos", &posMode, "Append to end\0Insert before selected row\0Insert after selected row\0");
        int at = -1;
        if (posMode == 1)
            at = (m_Selected >= 0) ? m_Selected : 0;
        else if (posMode == 2)
            at = (m_Selected >= 0) ? m_Selected + 1 : total;
        if (at > total)
            at = total;
        m_InsertAt = at;
        ImGui::SameLine();
        ImGui::TextDisabled(TR("(%d rows, insert at %d)"), total, (at < 0 ? total : at));
    }
    ImGui::Separator();
    const bool canInsert = m_SnippetParsed && !m_SnippetRows.empty();
    if (!canInsert)
        ImGui::BeginDisabled();
    if (ImGui::Button(TR("Insert"), ImVec2(100, 0)))
    {
        proto::Model::InsertOptions opt;
        opt.indexFrom = m_IdxFrom;
        opt.indexTo = (m_IdxTo >= m_IdxFrom) ? m_IdxTo : m_IdxFrom;
        opt.at = m_InsertAt;
        for (int i = 0; i < (int)m_SnippetRows.size(); ++i)
            if (m_SnippetPicked[i])
                opt.onlyNames.push_back(m_SnippetRows[i].name);
        std::string err;
        PushUndo();
        if (m_Model.InsertFragment(m_FrameIndex, m_SnippetText, opt, err))
        {
            m_Status.Set(TR("Snippet inserted"));
            m_ShowInsert = false;
            ImGui::CloseCurrentPopup();
        }
        else
        {
            m_SnippetErr = err;
        }
    }
    if (!canInsert)
        ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(TR("Cancel"), ImVec2(80, 0)))
    {
        m_ShowInsert = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
// ---------------------------------------------------------------------------
void ProtocolEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    if (pOpen)
        m_Open = *pOpen;
    // 与其它文件窗口一致：标题 = 文件名；首次打开停靠进主工作区
    const size_t slash = m_Path.find_last_of("\\/");
    const std::string fileName = (slash == std::string::npos) ? m_Path : m_Path.substr(slash + 1);
    const std::string title = (fileName.empty() ? std::string(TR("Protocol (Field-level)")) : fileName) +
        "###protoeditor:" + m_Path;
    if (m_DockFrames > 0)
    {
        --m_DockFrames;
        if (ImGuiContext* ctx = ImGui::GetCurrentContext())
            if (ctx->CurrentWindow)
                ImGui::SetNextWindowDockID(ImGui::GetID("MyDockspace"), ImGuiCond_Always);
    }
    else
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f),
            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(980, 620), ImGuiCond_FirstUseEver);
    }
    m_Focus.Apply();
    if (!ImGui::Begin(title.c_str(), &m_Open))
    {
        ImGui::End();
        return;
    }
    // 统一的保存契约：获得焦点即登记，Ctrl+S 存的就是这个协议文件
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        filepanel::MarkFocused(this);
    ApplyPendingType();
    // 模式来自全局 Runtime，不在协议编辑器里切换
    const int globalMode = RuntimeManager::GlobalMode();
    if (globalMode != 0)
        ImGui::TextDisabled("%s", TR("只读：运行中"));
    else if (!m_SubscribedFrame.empty())
        UnsubscribeLive();
    if (m_PluginMode)
    {
        DrawPluginDocument();
        ImGui::End();
        return;
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float  yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    ImGui::BeginChild("##visual", ImVec2(m_ShowYaml ? avail.x - yamlW - 8.0f : 0.0f, 0),
        true);
    DrawCommConfig(true, false);
    ImGui::Separator();
    DrawProtocolTypeCombo();
    ImGui::Separator();
    DrawCommConfig(false, true);
    ImGui::Separator();
    DrawTable();
    if (m_FrameIndex >= 0 && m_FrameIndex < (int)m_Model.Frames().size())
    {
        if (RuntimeManager::GlobalMode() != 0 && m_SubscribedFrame != m_Model.Frames()[m_FrameIndex].name)
            SubscribeLive(m_Model.Frames()[m_FrameIndex]);
        DrawLiveFrame(m_Model.Frames()[m_FrameIndex]);
    }
    DrawInsertPopup();
    // 字段行复制 / 剪切 / 粘贴
    if (m_FrameIndex >= 0 && m_FrameIndex < (int)m_Model.Frames().size())
    {
        filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None; std::string reqText; filepanel::TakeClipboard(m_Path, req, reqText); const bool copy = req == filepanel::ClipboardRequest::Copy || req == filepanel::ClipboardRequest::Cut; const bool cut = req == filepanel::ClipboardRequest::Cut; const bool paste = req == filepanel::ClipboardRequest::Paste;
        auto& frame = m_Model.Frames()[m_FrameIndex];
        auto& fields = frame.fields;
        if ((copy || cut) && (m_Selected < 0 || m_Selected >= (int)fields.size()))
        {
            const std::string yaml = m_Model.SerializeFrame(frame);
            if (!yaml.empty())
            {
                clipboard::Set(yaml);
                filepanel::SetClipboardResult(true, "Copied protocol frame");
                if (cut && m_Model.Frames().size() > 1)
                {
                    PushUndo();
                    m_Model.Frames().erase(m_Model.Frames().begin() + m_FrameIndex);
                    if (m_FrameIndex >= (int)m_Model.Frames().size())
                        m_FrameIndex = (int)m_Model.Frames().size() - 1;
                    m_Selected = -1;
                }
            }
        }
        if ((copy || cut) && m_Selected >= 0 && m_Selected < (int)fields.size())
        {
            const auto& f = fields[m_Selected];
            YAML::Emitter out;
            out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "protocol_field";
            out << YAML::Key << "field" << YAML::Value << YAML::BeginMap;
            out << YAML::Key << "name" << YAML::Value << f.name;
            out << YAML::Key << "group" << YAML::Value << f.group;
            out << YAML::Key << "visible" << YAML::Value << f.visible;
            out << YAML::Key << "type" << YAML::Value << proto::ScalarName(f.scalar);
            out << YAML::Key << "source" << YAML::Value << proto::FieldSourceName(f.source);
            if (f.source == proto::FieldSource::Computed)
            {
                out << YAML::Key << "compute" << YAML::Value << proto::FieldComputeName(f.compute);
                out << YAML::Key << "cover" << YAML::Value << proto::FieldCoverName(f.cover);
            }
            if (f.source == proto::FieldSource::Fixed)
            {
                if (!f.rawData.empty())
                {
                    out << YAML::Key << "value" << YAML::Value << YAML::BeginSeq;
                    for (int b : f.rawData) out << b;
                    out << YAML::EndSeq;
                }
                else
                    out << YAML::Key << "value" << YAML::Value << f.fixValue;
            }
            if (f.source == proto::FieldSource::Writable)
                out << YAML::Key << "default" << YAML::Value << f.defaultValue;
            out << YAML::Key << "unit" << YAML::Value << f.unit;
            if (f.hasRange)
            {
                out << YAML::Key << "range" << YAML::Value
                    << YAML::BeginSeq << f.rangeMin << f.rangeMax << YAML::EndSeq;
            }
            out << YAML::Key << "step" << YAML::Value << f.step;
            out << YAML::Key << "decimals" << YAML::Value << f.decimals;
            out << YAML::Key << "true_label" << YAML::Value << f.trueLabel;
            out << YAML::Key << "false_label" << YAML::Value << f.falseLabel;
            if (!f.enums.empty())
            {
                out << YAML::Key << "enum" << YAML::Value << YAML::BeginMap;
                for (const auto& e : f.enums)
                    out << YAML::Key << e.value << YAML::Value << e.label;
                out << YAML::EndMap;
            }
            out << YAML::Key << "scale" << YAML::Value << f.scale;
            out << YAML::Key << "offset" << YAML::Value << f.offset;
            out << YAML::Key << "bit" << YAML::Value << f.bit;
            out << YAML::EndMap << YAML::EndMap;
            clipboard::Set(out.c_str());
            filepanel::SetClipboardResult(true, "Copied protocol field");
            if (cut)
            {
                PushUndo();
                fields.erase(fields.begin() + m_Selected);
                m_Selected = -1;
            }
        }
        if (paste)
        {
            bool pasted = false;
            const std::string clip = reqText; if (!clip.empty())
            {
                try
                {
                    YAML::Node root = YAML::Load(clip);
                    const std::string clipType = clipboard::TypeOf(clip);
                    if (clipType == "protocol_frame")
                    {
                        proto::Frame nf;
                        if (m_Model.DeserializeFrame(clip, nf))
                        {
                            std::string base = nf.name.empty() ? "Frame" : nf.name;
                            int k = 1;
                            auto frameUsed = [&](const std::string& name) {
                                for (const auto& f : m_Model.Frames())
                                    if (f.name == name) return true;
                                return false;
                                };
                            while (frameUsed(nf.name))
                                nf.name = base + "_" + std::to_string(k++);
                            PushUndo();
                            const int at = m_FrameIndex + 1;
                            m_Model.Frames().insert(m_Model.Frames().begin() + at, std::move(nf));
                            m_FrameIndex = at;
                            filepanel::SetClipboardResult(true, "Pasted protocol frame");
                            pasted = true;
                            m_Selected = -1;
                        }
                    }
                    else if (root["type"] && root["type"].as<std::string>() == "protocol_field" && root["field"])
                    {
                        YAML::Node wrap(YAML::NodeType::Map);
                        wrap["fields"].push_back(root["field"]);
                        std::vector<proto::FieldRow> rows;
                        std::string err;
                        if (proto::Model::ParseFragment(YAML::Dump(wrap), rows, err) &&
                            rows.size() == 1)
                        {
                            proto::FieldRow f = std::move(rows.front());
                            std::string base = f.name;
                            int k = 1;
                            while (m_Model.HasName(frame, f.name))
                                f.name = base + "_" + std::to_string(k++);
                            PushUndo();
                            const int at = (m_Selected >= 0 && m_Selected < (int)fields.size())
                                ? m_Selected + 1 : (int)fields.size();
                            fields.insert(fields.begin() + at, std::move(f));
                            m_Selected = at;
                            filepanel::SetClipboardResult(true, "Pasted protocol field");
                            pasted = true;
                        }
                    }
                }
                catch (...) {}
                if (!pasted)
                    filepanel::SetClipboardResult(false,
                        "Clipboard does not contain a protocol field or frame");
            }
        }
    }
    // 统一自动保存：内容变了停手 0.6s 写盘（与图/手柄面板同一节奏）
    {
        const std::string now = m_Model.Serialize();
        if (!now.empty() && m_Session.Edited(now))
            filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
    }
    bool ok = false;
    std::string err;
    if (m_Session.Poll(ok, err))
    {
        if (ok)
            m_Status.Clear();
        else
            m_Status.Set(TR("Save failed: ") + err, true);
    }
    if (!m_Open && m_Session.Dirty())
        SaveNow();
    ImGui::EndChild();   // ##visual
    if (m_ShowYaml)
        filewin::DrawYamlPane(m_Path, m_Model.Serialize());
    // 外部修改检测（别的程序改了它）
    if (m_Session.ExternalChanged())
    {
        if (!m_Session.Dirty())
        {
            if (m_Model.Load(m_Path))
            {
                m_UndoSeen = m_Model.Serialize();
                m_UndoActiveId = 0;
                m_Session.ExternalLoaded(m_UndoSeen);
                m_Status.Set(TR("File changed on disk, reloaded"));
            }
        }
        else
            m_Status.Set(TR("File changed on disk (your edits kept)"), true);
    }
    UpdateUndoHistory();
    // 只保留错误提示；"已保存/已插入"这类成功状态不再占一行
    if (m_Status.error)
        m_Status.Draw();
    ImGui::End();
}
