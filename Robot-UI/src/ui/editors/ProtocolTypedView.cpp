// ============================================================================
// File   : Robot-UI/src/ui/editors/ProtocolTypedView.cpp
// Module : UI / Editors
// Brief  : 实现插件化协议字典浏览、字段映射与类型化帧设置视图
// Details:
//   - DrawDictionaryBrowser 通过 PluginManager 检索消息字段与命令参数并添加到配置
//   - DrawTypedFrameSettingsBody 展示只读与可写映射，辅助函数处理固定值 YAML 解析
//   - 提供 ProfileTextInput、ProfileFixedToText 等工具并处理外部修改重载
// ============================================================================
#include "ui/editors/ProtocolEditor.h"
#include "ui/editors/ProtocolEditorInternal.h"
#include "document/EditorRegistry.h"
#include "core/StringUtil.h"
#include "platform/FileService.h"
#include "plugin/PluginManager.h"
#include "runtime/bus/RuntimeMode.h"
#include "ui/common/Style.h"
#include "ui/common/YamlPreviewView.h"

#include <yaml-cpp/yaml.h>
#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cstdio>

using namespace protocol_editor_internal;

// ----------------------------------------------------------------------------
// 宿主配置辅助工具区
// ----------------------------------------------------------------------------
namespace
{
    // 封装带长度上限与可选宽度的 ImGui 文本输入框并将改动写回字符串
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

    inline std::string ProfileLower(std::string text) { return rui::ToLower(std::move(text)); }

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

    // 按 FixedValue 类型将固定参数值以文本、流式字节序列或数值写入 YAML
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

    // 将固定参数列表序列化为单行 YAML flow map 文本供界面展示与编辑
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

    // 解析编辑后的 YAML flow map 文本并输出对应的固定参数列表与错误信息
    bool ProfileParseFixedText(const std::string& text,
        std::vector<hostprofile::FixedValue>& fixed, std::string& error)
    {
        const std::string value = text.empty() ? std::string("{}") : text;
        hostprofile::Profile wrapper;
        // 构造最小宿主配置 YAML 骨架以复用 hostprofile::Deserialize 校验逻辑
        const std::string yaml =
            "protocol: _\nwritable:\n  - {name: _, message: _, field: _, fixed: " +
            value + "}\n";
        if (!hostprofile::Deserialize(yaml, wrapper, &error) ||
            wrapper.writable.size() != 1)
            return false;
        fixed = std::move(wrapper.writable.front().fixed);
        return true;
    }

    // 基于基础名称递增数字后缀生成不与现有可写字段冲突的唯一 HostId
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

// ----------------------------------------------------------------------------
// 协议字典与宿主配置渲染区
// ----------------------------------------------------------------------------
// 渲染插件协议字典的消息与命令页签并支持一键添加只读或可写宿主字段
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
                        // 仅标量与 char 数组支持作为只读宿主字段，可写字段则限制为数值标量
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
                            // 剥离 MAV_CMD_ 前缀并转小写以生成简洁的默认可写字段标识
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

// 双栏只读预览当前宿主配置中已绑定的 TX 可写字段与 RX 只读字段
void ProtocolEditorPanel::DrawTypedFrameSettingsBody()
{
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

// 渲染插件模式下的宿主只读与可写字段配置表及固定参数 YAML 编辑弹窗
void ProtocolEditorPanel::DrawHostProfile()
{
    if (!m_PluginMode)
        return;
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.55f, 0.78f, 0.95f, 1.0f),
        "宿主字段选择 · Host Profile");
    ImGui::TextDisabled("只引用插件协议字典；read / writable 自动保存到当前 .protocol。");
    ImGui::TextDisabled("这里不保存字节布局、帧头、校验或偏移。");

    // 非离线编辑模式下锁定宿主字段配置表以防止运行时动态修改协议映射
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
                        // 先弹出 ImGui ID 再移除元素并回退循环索引以保持 ID 栈平衡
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
    // 在表格与禁用作用域外部触发 OpenPopup 以匹配顶层模态弹窗的 ID 栈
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

// ----------------------------------------------------------------------------
// 插件协议文档主视图与生命周期
// ----------------------------------------------------------------------------
// 渲染插件模式协议文档编辑器主体并协调链路配置、实时订阅与磁盘同步
void ProtocolEditorPanel::DrawPluginDocument()
{
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    ImGui::BeginChild("##visual", ImVec2(m_ShowYaml ? avail.x - yamlW - 8.0f : 0.0f, 0), true);
    LoadLinkConfigFromDoc();
    {
        // 通过链路指纹前后对比检测编辑变更，仅在变动时写回文档并递增修订号
        const std::string before = LinkFingerprint(m_Model.Link());
        DrawCommConfig(true, false);
        ImGui::Separator();
        if (LinkFingerprint(m_Model.Link()) != before)
        {
            PersistLinkConfigToDoc();
            ++m_TypeRevision;
        }
    }
    DrawProtocolTypeCombo();
    ImGui::Separator();

    // 随全局运行模式切换实时数据订阅，确保切回离线模式时及时退订释放
    const int liveMode = RuntimeManager::GlobalMode();
    if (liveMode != 0 && !m_LiveHostProfile)
        SubscribeTypedLive();
    else if (liveMode == 0 && m_LiveHostProfile)
        UnsubscribeLive();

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
        // 基于序列化文本检测编辑脏状态以调度自动保存并在面板关闭前兜底落盘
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

    // 磁盘文件外部变更时仅在无本地脏改下热重载，若协议类型变化则整页重开
    if (m_Session.ExternalChanged())
    {
        if (!m_Session.Dirty())
        {
            try
            {
                YAML::Node root = YAML::Load(FileService::ReadTextOrThrow(m_Path));
                std::string type = "raw";
                if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
                    type = root["type"].as<std::string>();
                if (type == m_ProtocolType)
                {
                    m_TypeDoc = root;
                    if (m_PluginMode)
                        LoadProfileForProtocol();
                    ++m_TypeRevision;
                    // 热重载后同步刷新撤销基线与激活控件状态以防误判为本地新改动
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
