// ==========================================================================
// LogicGraphEditorPanels.cpp — 三栏侧栏（输入/快捷键/输出/变量）与执行器写值
// ==========================================================================
#include "LogicGraphEditor.h"
#include "..\runtime\TelemetryStore.h"
#include "..\ui\Style.h"
#include "NodeCanvasModel.h"
#include <functional>
#include <filesystem>
#include <yaml-cpp/yaml.h>
#include <set>
namespace ed = ax::NodeEditor;

namespace
{
    std::string ProtocolName(const CommView& comm)
    {
        namespace fs = std::filesystem;
        if (!comm.rbtPath.empty() && comm.protocolIndex >= 0)
        {
            try
            {
                const YAML::Node pj = YAML::LoadFile(comm.rbtPath)["project"];
                const YAML::Node ps = pj ? pj["protocols"] : YAML::Node();
                if (ps && ps.IsSequence() && comm.protocolIndex < (int)ps.size())
                    return fs::u8path(ps[(size_t)comm.protocolIndex].as<std::string>()).stem().string();
            }
            catch (...) {}
        }
        if (!comm.file.empty() && fs::exists(fs::u8path(comm.file)))
            return fs::u8path(comm.file).stem().string();
        return comm.name;
    }
}

// ==========================================================================
// DrawMenuBar — removed; Play/Stop moved inline, Add Node is right-click
// ==========================================================================
void LogicGraphEditor::DrawRxPane(LogicGraph& ng)
{
    const auto values = telemetry::Shared().Snapshot();
    EditorNode* activeRx = ng.FindNode(ng.m_ActiveRxSourceId);
    if (activeRx && activeRx->Type != NodeType::RxSource)
        activeRx = nullptr;

    for (const auto& comm : ng.m_Comms)
    {
        ImGui::TextColored(UI::Color::InfoV4(), "%s", ProtocolName(comm).c_str());
        if (comm.rxFrames.empty())
        {
            ImGui::Indent(12.0f);
            ImGui::TextDisabled("(no receive frames)");
            ImGui::Unindent(12.0f);
            continue;
        }
        for (const auto& frame : comm.rxFrames)
        {
            const std::string frameName = frame.name.empty() ? "Frame" : frame.name;
            const std::string header = frameName + "##" + ProtocolName(comm);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool frameOpen = ImGui::TreeNodeEx(header.c_str(),
                ImGuiTreeNodeFlags_DefaultOpen, "%s", frameName.c_str());
            ImGui::PopStyleColor();
            if (!frameOpen)
                continue;
            ImGui::Indent(8.0f);
            bool anyField = false;
            for (const auto& field : frame.fields)
            {
                if (field.source != proto::FieldSource::Writable)
                    continue;
                anyField = true;
                const float rowW = ImGui::GetContentRegionAvail().x;
                const std::string key = ProtocolName(comm) + "." + frameName + "." + field.name;
                auto it = values.find(key);
                if (it == values.end())
                    it = values.find(frameName + "." + field.name);
                if (it == values.end())
                    it = values.find(field.name);
                const bool selected = activeRx && activeRx->KeyName == key;
                ImGui::PushID(key.c_str());
                if (ImGui::Selectable(field.name.c_str(), selected, 0,
                        ImVec2(std::max(60.0f, rowW - 64.0f), 0.0f)))
                {
                    if (activeRx)
                        activeRx->KeyName = key;
                }
                ImGui::PopID();
                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 56.0f);
                if (it == values.end())
                    ImGui::TextDisabled("—");
                else
                    ImGui::TextColored(UI::Color::SuccessV4(), "%.3f", it->second);
            }
            if (!anyField)
                ImGui::TextDisabled("(no fields)");
            ImGui::Unindent(8.0f);
            ImGui::TreePop();
        }
    }
}

void LogicGraphEditor::DrawKeyValuesSidebar(LogicGraph& ng, float sideWidth, const std::set<std::string>& analogKeys)
{
    std::map<std::string, float> snapshot = ng.GetKeyValuesSnapshot();
    // Inputs 页只列物理输入设备字段；协议遥测只在 Telemetry 页通过 RX Source 使用。
    std::set<std::string> keys(ng.m_AvailableKeys.begin(), ng.m_AvailableKeys.end());
    EditorNode* activeKS = ng.FindNode(ng.m_ActiveKeySourceId);
    if (activeKS && activeKS->Type != NodeType::KeySource) activeKS = nullptr;
    if (keys.empty())
    {
        ImGui::TextDisabled("(empty)");
    }
    else
    {
        for (const auto& name : keys)
        {
            float val = (snapshot.count(name) > 0) ? snapshot.at(name) : 0.0f;
            bool isAnalog = (analogKeys.count(name) > 0);
            bool isSelected = (activeKS && activeKS->KeyName == name);
            if (ImGui::Selectable(name.c_str(), isSelected, ImGuiSelectableFlags_AllowDoubleClick))
            {
                if (activeKS) {
                    activeKS->KeyName = name;
                }
            }
            ImGui::SameLine(sideWidth - 65);
            if (!isAnalog)
            {
                if (val >= 0.5f)
                    ImGui::TextColored(UI::Color::SuccessV4(), TR("True"));
                else
                    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), TR("False"));
            }
            else
            {
                ImVec4 color(0.4f, 0.8f, 1.0f, 1.0f);
                if (val < 0.0f) color = ImVec4(1.0f, 0.5f, 0.4f, 1.0f);
                ImGui::TextColored(color, "%.3f", val);
            }
        }
    }
}

// ==========================================================================
// DrawGlobalsSidebar — managed in RobotStatus panel "Graph Variables" section
// ==========================================================================
void LogicGraphEditor::DrawGlobalsSidebar(LogicGraph& ng, float) {}

// ==========================================================================
// DrawCommRefsSidebar — manage which RobotComm items are referenced
// ==========================================================================
void LogicGraphEditor::DrawCommRefsSidebar(LogicGraph& ng, float sideWidth)
{
    if (ng.m_Comms.empty()) {
        ImGui::TextDisabled(TR("No comm configs"));
        return;
    }
    int commCount = (int)ng.m_Comms.size();
    (void)sideWidth;
    // List all comm configs as selectable items (no dropdown)
    for (int j = 0; j < commCount; ++j) {
        ImGui::PushID(20000 + j);
        // Check if this comm is already referenced
        bool isActive = false;
        for (int ref : ng.m_CommRefs) {
            if (ref == j) { isActive = true; break; }
        }
        if (ImGui::Selectable(ng.m_Comms[(size_t)j].name.c_str(), isActive)) {
            if (isActive) {
                // Remove it
                auto it = std::find(ng.m_CommRefs.begin(), ng.m_CommRefs.end(), j);
                if (it != ng.m_CommRefs.end()) ng.m_CommRefs.erase(it);
            }
            else {
                // Add it
                ng.m_CommRefs.push_back(j);
            }
        }
        if (isActive) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    }
}

void LogicGraphEditor::DrawVariablesPane(LogicGraph& ng)
{
    int addVar = 0, delIdx = -1;
    if (ImGui::BeginPopupContextWindow("##VarCtx", ImGuiPopupFlags_MouseButtonRight))
    {
        if (ImGui::MenuItem(TR("New Variable"))) addVar = 1;
        ImGui::EndPopup();
    }
    if (addVar)
    {
        int n = 0; std::string dn;
        do { dn = "var" + std::to_string(n++); } while (ng.FindGlobalByName(dn) >= 0);
        ng.AddGlobal(dn, 0.0f, PinType::Float);
        ng.m_SelectedGlobalIdx = (int)ng.m_GlobalVars.size() - 1;
    }

    const float varTableH = std::max(96.0f, ImGui::GetContentRegionAvail().y * 0.55f);
    if (ImGui::BeginTable("##VarTable", 3,
        ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
        ImVec2(0, varTableH)))
    {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 58.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 82.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < (int)ng.m_GlobalVars.size(); ++i)
        {
            ImGui::PushID(i + 20000);
            auto& gv = ng.m_GlobalVars[i];
            ImGui::TableNextRow(0, 28.0f);
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(gv.name.c_str(), ng.m_SelectedGlobalIdx == i, 0, ImVec2(0, 22)))
                ng.m_SelectedGlobalIdx = i;
            if (ImGui::BeginPopupContextItem("##VarRowCtx"))
            {
                if (ImGui::MenuItem(TR("Delete Variable"))) delIdx = i;
                ImGui::EndPopup();
            }
            ImGui::TableSetColumnIndex(1);
            static const char* typeLabels[] = { "Float", "Int", "Bool", "Enum" };
            static PinType typeValues[] = { PinType::Float, PinType::Int, PinType::Bool, PinType::Enum };
            int ti = 0;
            for (int k = 0; k < 4; ++k)
                if (gv.type == typeValues[k]) { ti = k; break; }
            ImGui::TextDisabled("%s", typeLabels[ti]);
            ImGui::TableSetColumnIndex(2);
            const float v = gv.value;
            if (gv.type == PinType::Bool)
                ImGui::TextColored(v >= 0.5f ? UI::Color::SuccessV4() : ImVec4(1, .4f, .4f, 1),
                    "%s", v >= 0.5f ? "True" : "False");
            else if (gv.type == PinType::Int)
                ImGui::TextDisabled("%d", (int)v);
            else if (gv.type == PinType::Enum && !gv.enumLabels.empty() &&
                (int)v >= 0 && (int)v < (int)gv.enumLabels.size())
                ImGui::TextColored(UI::Color::AccentV4(), "%s", gv.enumLabels[(int)v].c_str());
            else
                ImGui::TextDisabled("%.2f", v);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (delIdx >= 0)
    {
        if (delIdx < (int)ng.m_GlobalVars.size())
            ng.RemoveGlobal(ng.m_GlobalVars[delIdx].id);
        ng.m_SelectedGlobalIdx = -1;
        return;
    }

    const int si = ng.m_SelectedGlobalIdx;
    if (si < 0 || si >= (int)ng.m_GlobalVars.size())
        return;
    auto& gv = ng.m_GlobalVars[si];
    ImGui::Separator();
    char nameBuf[64];
    strncpy_s(nameBuf, gv.name.c_str(), sizeof(nameBuf) - 1);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##varname", nameBuf, sizeof(nameBuf), ImGuiInputTextFlags_EnterReturnsTrue) && nameBuf[0])
    {
        gv.name = nameBuf;
    }

    static const char* typeLabels[] = { "Float", "Int", "Bool", "Enum" };
    static PinType typeValues[] = { PinType::Float, PinType::Int, PinType::Bool, PinType::Enum };
    int ti = 0;
    for (int k = 0; k < 4; ++k)
        if (gv.type == typeValues[k]) { ti = k; break; }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##vartype", &ti, typeLabels, 4))
    {
        gv.type = typeValues[ti];
    }

    if (gv.type == PinType::Enum)
    {
        std::string labels;
        for (size_t i = 0; i < gv.enumLabels.size(); ++i)
        {
            if (i) labels += ", ";
            labels += gv.enumLabels[i];
        }
        char labBuf[256] = {};
        strncpy_s(labBuf, labels.c_str(), sizeof(labBuf) - 1);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##varlabels", "Idle, Run, ...", labBuf,
            sizeof(labBuf), ImGuiInputTextFlags_EnterReturnsTrue))
        {
            gv.enumLabels.clear();
            std::string s(labBuf);
            size_t pos = 0;
            while (pos < s.size())
            {
                while (pos < s.size() && s[pos] == ' ') ++pos;
                size_t end = s.find(',', pos);
                if (end == std::string::npos) end = s.size();
                std::string one = s.substr(pos, end - pos);
                while (!one.empty() && one.back() == ' ') one.pop_back();
                if (!one.empty()) gv.enumLabels.push_back(one);
                pos = end + 1;
            }
        }
    }

    ImGui::Checkbox("Visible", &gv.visible);
}

// ==========================================================================
// DrawShortcutSidebar — always shows all shortcuts; click to assign to active ShortcutTrigger
// ==========================================================================
void LogicGraphEditor::DrawTriggerSidebar(LogicGraph& ng, float sideWidth)
{
    EditorNode* activeTrig = ng.FindNode(ng.m_ActiveTriggerId);
    if (activeTrig && activeTrig->Type != NodeType::ShortcutTrigger) {
        ng.m_ActiveTriggerId = ax::NodeEditor::NodeId(0);
        activeTrig = nullptr;
    }
    (void)sideWidth;
    // ---- Window / panel / run actions ----
    if (!ng.m_ShortcutActions.empty())
    {
        std::string category;
        for (const auto& act : ng.m_ShortcutActions)
        {
            if (act.category != category)
            {
                category = act.category;
                if (!category.empty())
                    ImGui::Dummy(ImVec2(0, 4));
                ImGui::TextDisabled("%s", category.c_str());
            }
            ImGui::Indent(8.0f);
            const bool sel = (activeTrig && activeTrig->ShortcutSendIndex < 0 &&
                activeTrig->ShortcutActionIndex == act.id);
            if (ImGui::Selectable(act.label.c_str(), sel))
            {
                if (activeTrig)
                {
                    activeTrig->ShortcutActionIndex = act.id;
                    activeTrig->ShortcutSendIndex = -1;
                    activeTrig->ShortcutProtocol.clear();
                    activeTrig->ShortcutFrame.clear();
                }
            }
            if (sel) ImGui::SetItemDefaultFocus();
            ImGui::Unindent(8.0f);
        }
    }
    // ---- Send frames：先列协议（不管有没有帧），再列帧 ----
    {
        ImGui::Spacing();
        ImGui::Separator();
        int flatIdx = 0;
        for (int ci : ng.m_CommRefs)
        {
            if (ci < 0 || ci >= (int)ng.m_Comms.size()) continue;
            const auto& comm = ng.m_Comms[(size_t)ci];
            ImGui::TextColored(UI::Color::InfoV4(), "%s", ProtocolName(comm).c_str());
            if (comm.sends.empty())
            {
                ImGui::Indent(12.0f);
                ImGui::TextDisabled("(no send frames)");
                ImGui::Unindent(12.0f);
            }
            for (const auto& sc : comm.sends)
            {
                ImGui::PushID((std::string(ProtocolName(comm)) + "/" + sc.name).c_str());
                const bool open = ImGui::TreeNodeEx(sc.name,
                    ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                    "%s", sc.name);
                if (open)
                {
                    const bool named = activeTrig && !activeTrig->ShortcutProtocol.empty() &&
                        activeTrig->ShortcutProtocol == ProtocolName(comm) &&
                        activeTrig->ShortcutFrame == sc.name;
                    const bool legacy = activeTrig && activeTrig->ShortcutProtocol.empty() &&
                        activeTrig->ShortcutSendIndex == flatIdx;

                    const bool selToggle = (named || legacy) && activeTrig->ShortcutSendMode == 0;
                    if (ImGui::Selectable("切换发送", selToggle))
                    {
                        if (activeTrig)
                        {
                            activeTrig->ShortcutSendIndex = flatIdx;
                            activeTrig->ShortcutProtocol = ProtocolName(comm);
                            activeTrig->ShortcutFrame = sc.name;
                            activeTrig->ShortcutSendMode = 0;
                            activeTrig->ShortcutActionIndex = -1;
                        }
                    }
                    if (selToggle) ImGui::SetItemDefaultFocus();

                    const bool selOnce = (named || legacy) && activeTrig->ShortcutSendMode == 1;
                    if (ImGui::Selectable("单次发送", selOnce))
                    {
                        if (activeTrig)
                        {
                            activeTrig->ShortcutSendIndex = flatIdx;
                            activeTrig->ShortcutProtocol = ProtocolName(comm);
                            activeTrig->ShortcutFrame = sc.name;
                            activeTrig->ShortcutSendMode = 1;
                            activeTrig->ShortcutActionIndex = -1;
                        }
                    }
                    if (selOnce) ImGui::SetItemDefaultFocus();
                    ImGui::TreePop();
                }
                ImGui::PopID();
                ++flatIdx;
            }
        }
    }
    if (!activeTrig)
        ImGui::TextDisabled("\n(click a ShortcutTrigger node to assign)");
}
