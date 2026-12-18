// ==========================================================================
// LogicGraphEditorCanvas.cpp — 画布绘制：节点、连线、右键菜单、缩放与交互
// ==========================================================================
#include "LogicGraphEditor.h"
#include <filesystem>
#include <yaml-cpp/yaml.h>
#include "..\core\Clipboard.h"
#include "..\core\PanelSupport.h"
#include "..\io\FileManager.h"
#include "..\runtime\TelemetryStore.h"
#include "..\ui\Style.h"
#include "NodeCanvas.h"
#include "NodeCanvasModel.h"
#include "NodeLibrary.h"
#include <cstdio>
#include <functional>
#include <set>
namespace ed = ax::NodeEditor;

namespace
{
    std::string SendValueText(const SendField& f, double v)
    {
        for (const auto& e : f.spec.enums)
            if ((double)e.value == v) return e.label;
        if (f.spec.trueLabel.size() || f.spec.falseLabel.size())
        {
            if (v != 0.0 && !f.spec.trueLabel.empty()) return f.spec.trueLabel;
            if (v == 0.0 && !f.spec.falseLabel.empty()) return f.spec.falseLabel;
        }
        char buf[64] = {};
        std::snprintf(buf, sizeof(buf), "%.*f", std::max(0, f.spec.decimals), v);
        return buf;
    }

    std::string CommName(const CommView& comm)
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
// ManualSplitter — shared resize handle helper
// ==========================================================================
static void ManualSplitter(const char* id, float* size, float minSize, float thickness, bool reverse = false)
{
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    ImRect bb(cursor.x, cursor.y, cursor.x + thickness, cursor.y + avail.y);
    ImGui::InvisibleButton("##splitter", ImVec2(thickness, avail.y));
    bool hovered = ImGui::IsItemHovered();
    bool selected = ImGui::IsItemActive();
    ImU32 col = UI::Color::RowBg(hovered, selected);
    if (col == 0)
        col = UI::Color::Overlay(0.12f);
    dl->AddRectFilled(ImVec2(cursor.x, cursor.y),
        ImVec2(cursor.x + thickness, cursor.y + avail.y), col);
    if (selected)
    {
        float delta = ImGui::GetIO().MouseDelta.x;
        if (reverse) delta = -delta;
        *size += delta;
        if (*size < minSize) *size = minSize;
        if (*size > avail.y) *size = ImGui::GetWindowWidth() * 0.5f;
    }
    ImGui::PopID();
}

// ==========================================================================
// DrawContent — delegates all drawing to DrawNodeGraphEditor
// ==========================================================================
void LogicGraphEditor::DrawContent()
{
    if (m_SelectedGraph)
        DrawNodeGraphEditor(*m_SelectedGraph);
}

void LogicGraphEditor::DrawNodeContents(LogicGraph& ng, EditorNode& node,
    const std::set<std::string>& analogKeys,
    const std::vector<OutputTargetInfo>& outputTargets)
{
    auto isLinked = [&ng](int pid) { return ng.IsPinLinked(ax::NodeEditor::PinId(pid)); };
    auto onMod = []() {};   // 文档 dirty 由 DocumentSession 计算
    auto showBool = [](float v) {
        if (v >= 0.5f) ImGui::TextColored(UI::Color::SuccessV4(), TR("True"));
        else           ImGui::TextDisabled("%s", TR("False"));
        };
    // Helper to display a pin value according to its type
    auto ShowPinValue = [&](PinType type, float v) {
        switch (type) {
        case PinType::Bool: showBool(v); break;
        case PinType::Int:  ImGui::TextDisabled("%d", (int)std::round(v)); break;
        case PinType::Enum: ImGui::TextDisabled("%d", (int)std::round(v)); break;
        default:            ImGui::TextDisabled("%.3f", v); break;
        }
        };
    // Special: KeySource
    if (node.Type == NodeType::KeySource) {
        ImGui::PushID((int)node.ID.Get());
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        std::string btnLabel = node.KeyName.empty() ? "(click to select)" : node.KeyName;
        bool isActive = (ng.m_ActiveKeySourceId == node.ID);
        ImVec4 btnCol = isActive ? UI::Color::SuccessV4() : UI::Color::ButtonV4();
        ImGui::PushStyleColor(ImGuiCol_Button, btnCol);
        if (ImGui::Button(btnLabel.c_str(), ImVec2(150, 0))) {
            ng.m_ActiveKeySourceId = (ng.m_ActiveKeySourceId == node.ID) ? ax::NodeEditor::NodeId(0) : node.ID;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            node.KeyName.clear();
        }
        ImGui::PopStyleVar();
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // Special: RxSource
    if (node.Type == NodeType::RxSource) {
        ImGui::PushID((int)node.ID.Get());
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        std::string btnLabel = node.KeyName.empty() ? "(select telemetry)" : node.KeyName;
        bool isActive = (ng.m_ActiveRxSourceId == node.ID);
        ImVec4 btnCol = isActive ? UI::Color::SuccessV4() : UI::Color::ButtonV4();
        ImGui::PushStyleColor(ImGuiCol_Button, btnCol);
        if (ImGui::Button(btnLabel.c_str(), ImVec2(150, 0))) {
            ng.m_ActiveRxSourceId = (ng.m_ActiveRxSourceId == node.ID) ? ax::NodeEditor::NodeId(0) : node.ID;
        }
        if (ImGui::IsItemHovered() && !node.KeyName.empty())
            ImGui::SetTooltip("%s", node.KeyName.c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            node.KeyName.clear();
        }
        ImGui::PopStyleVar();
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // Special: ConstValue (has drag-float on output)
    if (node.Type == NodeType::ConstValue) {
        ImGui::PushID((int)node.ID.Get());
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::SetNextItemWidth(70);
            if (ImGui::DragFloat("##Val", &node.Value, 0.01f, -100.0f, 100.0f, "%.3f"))
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // Special: CustomOutput (click to select node, right-click to clear)
    if (node.Type == NodeType::CustomOutput) {
        ImGui::PushID((int)node.ID.Get());
        for (auto& pin : node.Inputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Input);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted("Value");
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImVec2 btnSize(150, 0);
        std::string btnLabel = node.OutputTarget;
        if (!btnLabel.empty()) {
            for (const auto& t : outputTargets) {
                if (t.field_path == node.OutputTarget) { btnLabel = t.name; break; }
            }
        }
        if (btnLabel.empty()) btnLabel = "(click to select)";
        bool isActive = (ng.m_ActiveOutputId == node.ID);
        ImVec4 btnCol = isActive ? UI::Color::SuccessV4() : UI::Color::ButtonV4();
        ImGui::PushStyleColor(ImGuiCol_Button, btnCol);
        if (ImGui::Button(btnLabel.c_str(), btnSize)) {
            ng.m_ActiveOutputId = (ng.m_ActiveOutputId == node.ID) ? ax::NodeEditor::NodeId(0) : node.ID;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            node.OutputTarget.clear();
        }
        ImGui::PopID();
        return;
    }
    // Special: ShortcutTrigger (pick action via right sidebar, like Output)
    if (node.Type == NodeType::ShortcutTrigger) {
        ImGui::PushID((int)node.ID.Get());
        // Input pin (Trigger)
        for (size_t i = 0; i < node.Inputs.size(); ++i) {
            auto& pin = node.Inputs[i];
            ed::BeginPin(pin.ID, ed::PinKind::Input);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            float v = (i < 4) ? node.InputValues[i] : 0.0f;
            if (pin.Type == PinType::Bool) showBool(v);
            else ImGui::TextDisabled("%.3f", v);
        }
        // Action selection button (like Output node)
        std::string btnLabel = "(click to select)";
        if (node.ShortcutSendIndex >= 0 || !node.ShortcutProtocol.empty()) {
            const std::string prefix = node.ShortcutSendMode == 0 ? "[Toggle] " : "[OneShot] ";
            if (!node.ShortcutProtocol.empty())
                btnLabel = prefix + node.ShortcutProtocol + " / " + node.ShortcutFrame;
            else
            {
                int flatIdx = 0;
                for (const auto& cv : ng.m_Comms) {
                    for (const auto& sc : cv.sends) {
                        if (flatIdx == node.ShortcutSendIndex) {
                            btnLabel = prefix + cv.name + " / " + sc.name;
                            break;
                        }
                        ++flatIdx;
                    }
                }
            }
            if (node.ShortcutSendIndex < 0)
                btnLabel = std::string("⚠ ") + btnLabel;
        }
        else if (node.ShortcutActionIndex >= 0) {
            for (const auto& act : ng.m_ShortcutActions)
                if (act.id == node.ShortcutActionIndex) { btnLabel = act.label; break; }
        }
        bool isActive = (ng.m_ActiveTriggerId == node.ID);
        ImVec4 btnCol = isActive ? UI::Color::SuccessV4() : UI::Color::ButtonV4();
        ImGui::PushStyleColor(ImGuiCol_Button, btnCol);
        if (ImGui::Button(btnLabel.c_str(), ImVec2(155, 0))) {
            ng.m_ActiveTriggerId = (ng.m_ActiveTriggerId == node.ID) ? ax::NodeEditor::NodeId(0) : node.ID;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            node.ShortcutActionIndex = -1;
            node.ShortcutSendIndex = -1;
            node.ShortcutProtocol.clear();
            node.ShortcutFrame.clear();
        }
        // Output pin
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted("Value");
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // Special: GlobalRead / GlobalWrite (click to select variable)
    if (node.Type == NodeType::GlobalRead || node.Type == NodeType::GlobalWrite) {
        ImGui::PushID((int)node.ID.Get());
        // Look up bound global variable for enum label display
        int gvidx = -1;
        const GlobalVar* gv = nullptr;
        if (node.GlobalVarId >= 0) {
            gvidx = ng.FindGlobalIndex(node.GlobalVarId);
            if (gvidx >= 0 && gvidx < (int)ng.m_GlobalVars.size())
                gv = &ng.m_GlobalVars[gvidx];
        }
        // Helper to display a value with enum label support
        auto ShowPinVal = [&](PinType ptype, float v) {
            if (ptype == PinType::Enum && gv && !gv->enumLabels.empty()) {
                int iv = (int)std::round(v);
                const char* label = (iv >= 0 && iv < (int)gv->enumLabels.size())
                    ? gv->enumLabels[iv].c_str() : "?";
                ImGui::TextColored(UI::Color::AccentV4(), "%s", label);
            }
            else if (ptype == PinType::Bool) {
                showBool(v);
            }
            else if (ptype == PinType::Int || ptype == PinType::Enum) {
                ImGui::TextDisabled("%d", (int)std::round(v));
            }
            else {
                ImGui::TextDisabled("%.3f", v);
            }
            };
        // Draw input pins (if any) — same as generic
        for (size_t i = 0; i < node.Inputs.size(); ++i) {
            auto& pin = node.Inputs[i];
            ed::BeginPin(pin.ID, ed::PinKind::Input);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine();
            ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            float v = (i < 4) ? node.InputValues[i] : 0.0f;
            ShowPinVal(pin.Type, v);
        }
        // Variable selector button (like KeySource, uses GlobalVarId)
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        std::string btnLabel = "(click to select)";
        if (node.GlobalVarId >= 0) {
            int gidx = ng.FindGlobalIndex(node.GlobalVarId);
            if (gidx >= 0 && gidx < (int)ng.m_GlobalVars.size())
                btnLabel = ng.m_GlobalVars[gidx].name;
        }
        bool isActive = (ng.m_ActiveGlobalReadId == node.ID);
        ImVec4 btnCol = isActive ? UI::Color::SuccessV4() : UI::Color::ButtonV4();
        ImGui::PushStyleColor(ImGuiCol_Button, btnCol);
        if (ImGui::Button(btnLabel.c_str(), ImVec2(150, 0))) {
            ng.m_ActiveGlobalReadId = (ng.m_ActiveGlobalReadId == node.ID) ? ax::NodeEditor::NodeId(0) : node.ID;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            node.GlobalVarId = -1;
        }
        ImGui::PopStyleVar();
        // Output pin
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinVal(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // Special: TriggerTable — dynamic trigger pins + value table
    if (node.Type == NodeType::TriggerTable) {
        ImGui::PushID((int)node.ID.Get());
        // ---- Sync input pins to slot count ----
        int desired = (int)node.Param[0];
        if (desired < 1) { desired = 1; node.Param[0] = 1.0f; }
        if (desired > 8) { desired = 8; node.Param[0] = 8.0f; }
        // Remove excess pins (and any links to them)
        while ((int)node.Inputs.size() > desired) {
            auto& lastPin = node.Inputs.back();
            // Remove links connected to this pin
            ng.m_Links.erase(
                std::remove_if(ng.m_Links.begin(), ng.m_Links.end(),
                    [&](const EditorLink& l) {
                        return l.StartPinID == lastPin.ID || l.EndPinID == lastPin.ID;
                    }), ng.m_Links.end());
            node.Inputs.pop_back();
        }
        // Add needed pins
        while ((int)node.Inputs.size() < desired) {
            int idx = (int)node.Inputs.size();
            char nameBuf[8];
            snprintf(nameBuf, sizeof(nameBuf), "T%d", idx);
            node.Inputs.push_back(EditorPin(ng.GetNextId(), nameBuf, PinType::Float));
        }
        // ---- Draw trigger pins ----
        for (size_t i = 0; i < node.Inputs.size(); ++i) {
            auto& pin = node.Inputs[i];
            ed::BeginPin(pin.ID, ed::PinKind::Input);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine();
            ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            float v = (i < 4) ? node.InputValues[i] : 0.0f;
            ShowPinValue(pin.Type, v);
        }
        // ---- Slot controls & value table ----
        ImGui::PushID("Slots");
        auto& labels = node.ModeLabels;
        if (labels.empty()) labels.push_back("0");
        int slots = (int)node.Param[0];
        if (ImGui::Button("+ Slot") && slots < 8) {
            node.Param[0] = (float)(slots + 1);
            if ((int)labels.size() <= slots) labels.push_back("0");
            
        }
        ImGui::SameLine();
        if (ImGui::Button("- Slot") && slots > 1) {
            node.Param[0] = (float)(slots - 1);
            
        }
        int count = (int)labels.size();
        for (int s = 0; s < slots; ++s) {
            ImGui::PushID(s);
            bool trig = (s < 4) ? node.InputBools[s] : false;
            if (trig)
                ImGui::TextColored(UI::Color::SuccessV4(), "[%d]", s);
            else
                ImGui::TextDisabled("[%d]", s);
            ImGui::SameLine();
            if (s < count) {
                char buf[32];
                snprintf(buf, sizeof(buf), "%s", labels[s].c_str());
                ImGui::SetNextItemWidth(100);
                bool confirmed = ImGui::InputText("##val", buf, sizeof(buf),
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal);
                if (confirmed || ImGui::IsItemDeactivatedAfterEdit()) {
                    labels[s] = buf;
                    
                }
            }
            else {
                ImGui::TextDisabled("(no label)");
            }
            ImGui::PopID();
        }
        ImGui::PopID();
        // ---- Separator & output pin ----
        {
            float sepWidth = 140.0f;
            float padX = ImGui::GetStyle().FramePadding.x;
            ImGui::Dummy(ImVec2(sepWidth, 2));
            auto* dl = ImGui::GetWindowDrawList();
            ImVec2 cursor = ImGui::GetCursorScreenPos();
            dl->AddLine(ImVec2(cursor.x - padX, cursor.y),
                ImVec2(cursor.x + sepWidth + padX, cursor.y),
                UI::Color::Border(), 1.0f);
            ImGui::Dummy(ImVec2(sepWidth, 2));
        }
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine();
            ImGui::TextUnformatted(pin.Name.c_str());
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // Generic: all other node types
    std::vector<std::string> avKeys(ng.m_AvailableKeys.begin(), ng.m_AvailableKeys.end());
    std::vector<std::string> outNames, outPaths;
    for (auto& t : outputTargets) { outNames.push_back(t.name); outPaths.push_back(t.field_path); }
    DrawGenericNodeBody(node, analogKeys, avKeys, outNames, outPaths, isLinked, onMod);
}

// ==========================================================================
// DrawCategorySubmenus — draw "Add Node" submenus grouped by category
// ==========================================================================
static void DrawAddNodeCategoryMenus(std::function<void(NodeType)> addFn)
{
    for (int catIdx = 0; catIdx < 5; ++catIdx) {
        NodeCategory cat = (NodeCategory)(catIdx);
        int cnt = GetCategoryNodeCount(cat);
        if (cnt == 0) continue;
        // Skip KeySource/ConstValue/CustomOutput/ShortcutTrigger in categories
        if (ImGui::BeginMenu(TR(GetCategoryName(cat)))) {
            for (int i = 0; i < cnt; ++i) {
                NodeType nt = GetCategoryNodeType(cat, i);
                if (nt == NodeType::KeySource || nt == NodeType::RxSource || nt == NodeType::ConstValue ||
                    nt == NodeType::CustomOutput || nt == NodeType::ShortcutTrigger)
                    continue;
                if (ImGui::MenuItem(TR(GetNodeTitle(nt)))) addFn(nt);
            }
            ImGui::EndMenu();
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem(TR("Key Source")))  addFn(NodeType::KeySource);
    if (ImGui::MenuItem(TR("RX Source")))   addFn(NodeType::RxSource);
    if (ImGui::MenuItem(TR("Const Value"))) addFn(NodeType::ConstValue);
    ImGui::Separator();
    if (ImGui::MenuItem(TR("Output")))      addFn(NodeType::CustomOutput);
    if (ImGui::MenuItem(TR("Shortcut")))    addFn(NodeType::ShortcutTrigger);
}

// ==========================================================================
// Draw — full editor render (called from Manager)
// ==========================================================================
void LogicGraphEditor::DrawNodeGraphEditor(LogicGraph& ng)
{
    if (ng.m_IsRunning)
        ng.EvaluateForDisplay(ng.GetKeyValuesSnapshot());
    else if (!ng.IsSuppressedActions() && ng.HasUiShortcutActions() &&
        ng.ConsumeKeyValuesChanged())
    {
        // 未运行时的常驻 UI 快捷键：只触发 ShortcutTrigger 的窗口动作，不发送协议帧
        const bool oldSuppressSend = ng.IsSuppressSendActions();
        ng.SetSuppressSendActions(true);
        ng.EvaluateForDisplay(ng.GetKeyValuesSnapshot());
        ng.SetSuppressSendActions(oldSuppressSend);
    }
    // -------- Canvas width (computed early for button centering) --------
    float splitterW = 5.0f;
    float totalAvail = ImGui::GetContentRegionAvail().x;
    float canvasW = totalAvail - ng.m_LeftSideWidth - ng.m_RightSideWidth - splitterW * 2;
    if (canvasW < 100.0f) canvasW = 100.0f;
    // Play/Stop 已移到标题栏，画布内不再重复放按钮
    ed::SetCurrentEditor(m_Canvas.Context());
    bool wasRunning = ng.m_IsRunning;
    if (wasRunning)
        ed::EnableShortcuts(false);   // 运行中只禁用快捷键，不锁画布
        // 输出目标 = 协议字段名（不再依赖旧 RobotComponent 的显示名）
        ng.m_OutputTargets.clear();
        for (int ci = 0; ci < (int)ng.m_CommRefs.size(); ++ci) {
            const int realIdx = ng.m_CommRefs[ci];
            if (realIdx < 0 || realIdx >= (int)ng.m_Comms.size()) continue;
            const CommView& cv = ng.m_Comms[(size_t)realIdx];
            for (const auto& p : cv.sends) {
                for (const auto& f : p.fields) {
                    OutputTargetInfo t;
                    t.field_path = f.field_path;               // 已含协议前缀
                    t.name = f.field_path;
                    t.encoding = f.encoding;
                    t.comm_index = ci;
                    ng.m_OutputTargets.push_back(t);
                }
            }
        }
    
    // -------- interaction state --------
    static ed::NodeId contextNodeId = 0;
    static ed::LinkId contextLinkId = 0;
    static ed::PinId  contextPinId = 0;
    // -------- Resizable three-panel layout --------
    // 注意：这里不能用 GetContentRegionAvail().x —— 上面的 Play 按钮把光标推到中间了，
    // avail 会因此变小，三栏宽度算不对、右栏会被挤出窗口。
    totalAvail = ImGui::GetWindowContentRegionMax().x - ImGui::GetWindowContentRegionMin().x;
    canvasW = totalAvail - ng.m_LeftSideWidth - ng.m_RightSideWidth - splitterW * 2;
    if (canvasW < 100.0f) {
        canvasW = 100.0f;
        float excess = totalAvail - canvasW - splitterW * 2;
        float ratio = excess > 0 ? ng.m_LeftSideWidth / (ng.m_LeftSideWidth + ng.m_RightSideWidth) : 0.5f;
        ng.m_LeftSideWidth = ratio * excess;
        ng.m_RightSideWidth = (1.0f - ratio) * excess;
        if (ng.m_LeftSideWidth < 200.0f) ng.m_LeftSideWidth = 200.0f;
        if (ng.m_RightSideWidth < 80.0f) ng.m_RightSideWidth = 80.0f;
        canvasW = totalAvail - ng.m_LeftSideWidth - ng.m_RightSideWidth - splitterW * 2;
        if (canvasW < 100.0f) canvasW = 100.0f;
    }
    // 工具栏按钮已移到标题栏；这里不能再 NewLine，否则会在画布顶部留下空行

    // Left sidebar — Input Keys / RX Frames
    ImGui::BeginChild("##LeftCol", ImVec2(ng.m_LeftSideWidth, 0));
    if (ImGui::BeginTabBar("##LeftTabs"))
    {
        if (ImGui::BeginTabItem("Inputs"))
        {
            ImGui::BeginChild("##KVPane", ImVec2(0.0f, 0.0f), true);
            DrawKeyValuesSidebar(ng, ng.m_LeftSideWidth - 16.0f, ng.m_AnalogKeys);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Telemetry"))
        {
            ImGui::BeginChild("##RxPane", ImVec2(0.0f, 0.0f), true);
            DrawRxPane(ng);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild(); // ##LeftCol
    ImGui::SameLine(0, 0);
    ManualSplitter("##S1", &ng.m_LeftSideWidth, 200.0f, splitterW);
    ImGui::SameLine(0, 0);
    // Navigate BEFORE ed::Begin so NavigateToContent processes on this frame.
    if (ng.m_NavigateFrame > 0)
    {
        ng.NavigateToOrigin();
        ng.m_NavigateFrame = 0;
    }
    ed::Begin("##Canvas", ImVec2(canvasW, 0));
    // --- Draw nodes ---
    {
        std::shared_lock<std::shared_mutex> evalLock(ng.GetEvalMutex());
        for (auto& node : ng.m_Nodes)
        {
            ed::PushStyleColor(ed::StyleColor_NodeBg, ImColor(60, 60, 60, 200));
            ed::PushStyleColor(ed::StyleColor_NodeBorder, node.Color);
            ed::PushStyleColor(ed::StyleColor_PinRect, ImColor(60, 180, 255, 150));
            ed::PushStyleColor(ed::StyleColor_PinRectBorder, ImColor(60, 180, 255, 150));
            ed::BeginNode(node.ID);
            // Begin 之后设置位置才会被 node editor 保留（设置更新 bounds）
            for (size_t pi = 0; pi < ng.m_PendingPos.size(); ++pi)
            {
                if (ng.m_PendingPos[pi].nodeId != (int)node.ID.Get())
                    continue;
                ed::SetNodePosition(node.ID, ImVec2(ng.m_PendingPos[pi].x, ng.m_PendingPos[pi].y));
                ng.m_PendingPos.erase(ng.m_PendingPos.begin() + pi);
                break;
            }
            {
                float nodeWidth = 140.0f;
                int totalPins = (int)node.Inputs.size() + (int)node.Outputs.size();
                if (totalPins >= 5) nodeWidth = 200.0f;
                else if (node.Type == NodeType::CustomOutput) nodeWidth = 190.0f;
                else if (node.Type == NodeType::KeySource) nodeWidth = 190.0f;
                else if (node.Type == NodeType::RxSource)  nodeWidth = 220.0f;
                else if (node.Type == NodeType::GlobalRead ||
                         node.Type == NodeType::GlobalWrite) nodeWidth = 190.0f;
                else if (node.Type == NodeType::ShortcutTrigger) nodeWidth = 200.0f;
                else if (totalPins <= 4) nodeWidth = 160.0f;

                ImGui::PushStyleColor(ImGuiCol_Text, (ImVec4)node.Color);
                ImGui::TextUnformatted(TR(GetNodeTitle(node.Type)));
                ImGui::PopStyleColor();
                // Ensure a clickable dead-zone for node selection — interactives
                // (Button, DragFloat, etc.) eat clicks, so provide spare space.
                ImGui::Dummy(ImVec2(nodeWidth, 3));
                auto* dl = ImGui::GetWindowDrawList();
                ImVec2 cursor = ImGui::GetCursorScreenPos();
                dl->AddLine(ImVec2(cursor.x - ImGui::GetStyle().FramePadding.x, cursor.y),
                    ImVec2(cursor.x + nodeWidth - ImGui::GetStyle().FramePadding.x, cursor.y),
                    UI::Color::Border(), 1.0f);
                ImGui::Dummy(ImVec2(nodeWidth, 2));
                DrawNodeContents(ng, node, ng.m_AnalogKeys, ng.m_OutputTargets);
                // Clickable dead-zone at the bottom of every node for selection
                ImGui::Dummy(ImVec2(nodeWidth, 6.0f));
            }
            ed::EndNode();
            ed::PopStyleColor(4);
        }
        // --- Draw links ---
        for (auto& link : ng.m_Links)
            ed::Link(link.ID, link.StartPinID, link.EndPinID, link.Color, 2.0f);


    } // end shared_lock
    // --- Click-to-connect ---
    // Left-click a pin to start, left-click another to connect, right-click to cancel.
    if (!ng.m_IsRunning)
    {
        auto* drawList = ImGui::GetWindowDrawList();
        ed::PinId hoveredId = ed::GetHoveredPin();
        bool leftReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        bool rightClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        if (ng.m_LinkSourcePin.Get())
        {
            auto* srcPin = ng.FindPin(ng.m_LinkSourcePin);
            if (srcPin)
            {
                ImVec2 mouse = ImGui::GetMousePos();
                drawList->AddLine(ng.m_LinkSourceMouse, mouse, UI::Color::Accent(), 2.0f);
                drawList->AddCircleFilled(ng.m_LinkSourceMouse, 4.0f, UI::Color::Accent());
                if (leftReleased)
                {
                    if (hoveredId.Get())
                    {
                        auto* tgt = ng.FindPin(hoveredId);
                        if (tgt && tgt != srcPin && tgt->Node != srcPin->Node
                            && PinTypesCompatible(srcPin->Type, tgt->Type))
                        {
                            ed::PinId outId = ng.m_LinkSourcePin, inId = hoveredId;
                            bool si = false, ti = false;
                            for (auto& n : ng.m_Nodes) {
                                for (auto& p : n.Inputs) { if (p.ID == outId)si = true; if (p.ID == inId)ti = true; }
                            }
                            if (si && !ti) std::swap(outId, inId);
                            else if (si == ti) { ng.m_LinkSourcePin = ed::PinId(0); goto cc_end; }
                            ng.m_Links.emplace_back(ng.GetNextId(), outId, inId);
                            ng.m_Links.back().Color = GetIconColor(srcPin->Type);
                            PushLinkCommand(ng, ng.m_Links.back());
                        }
                    }
                    ng.m_LinkSourcePin = ed::PinId(0);
                }
                else if (rightClicked) { ng.m_LinkSourcePin = ed::PinId(0); }
            cc_end:;
            }
            else { ng.m_LinkSourcePin = ed::PinId(0); }
        }
        else if (hoveredId.Get() && leftReleased)
        {
            ng.m_LinkSourcePin = hoveredId;
            ng.m_LinkSourceMouse = ImGui::GetMousePos();
        }
    }
    HandleDeletes();
    bool showNewNodePopup = false;
    bool showNodePopup = false;
    bool showPinPopup = false;
    bool showLinkPopup = false;
    {
        ed::Suspend();
        if (!ng.m_IsRunning) {
            if (ed::ShowNodeContextMenu(&contextNodeId))
                showNodePopup = true;
            else if (ed::ShowPinContextMenu(&contextPinId))
                showPinPopup = true;
            else if (ed::ShowLinkContextMenu(&contextLinkId))
                showLinkPopup = true;
            else if (ed::ShowBackgroundContextMenu())
                showNewNodePopup = true;
        }
        ed::Resume();
    }
    ed::End();

    // --- 画布导航 / 全选（仅画布活跃时） ---
    // 剪贴板交给基类统一处理（请求 → 序列化选中 → 系统剪贴板 → 粘贴）
    if (!ng.m_IsRunning)
        HandleClipboard(m_ClipboardPath);
    // --- Handle node editor shortcuts (Space=create, Ctrl+D=duplicate, etc.) ---
    if (!ng.m_IsRunning && ed::BeginShortcut())
    {
        if (ed::AcceptCreateNode())
        {
            showNewNodePopup = true;
        }
        else if (ed::AcceptDuplicate())
        {
            // Duplicate selected nodes + their internal links
            int ctxSize = ed::GetActionContextSize();
            if (ctxSize > 0)
            {
                std::vector<ed::NodeId> ctxNodeIds(ctxSize);
                int nodeCount = ed::GetActionContextNodes(ctxNodeIds.data(), ctxSize);
                std::vector<ed::LinkId> ctxLinkIds(ctxSize);
                int linkCount = ed::GetActionContextLinks(ctxLinkIds.data(), ctxSize);
                // Build old→new ID maps
                std::map<int, int> oldToNewNode;  // old NodeId → new NodeId
                std::map<int, int> oldToNewPin;   // old PinId  → new PinId
                // Phase 1: Clone nodes
                for (int i = 0; i < nodeCount; ++i)
                {
                    EditorNode* src = ng.FindNode(ax::NodeEditor::NodeId(ctxNodeIds[i].Get()));
                    if (!src) continue;
                    int newId = ng.GetNextId();
                    int oldId = (int)ctxNodeIds[i].Get();
                    oldToNewNode[oldId] = newId;
                    EditorNode clone = *src;  // copy all fields
                    clone.ID = ax::NodeEditor::NodeId(newId);
                    // Remap pins
                    for (auto& pin : clone.Inputs) {
                        int newPinId = ng.GetNextId();
                        oldToNewPin[(int)pin.ID.Get()] = newPinId;
                        pin.ID = ax::NodeEditor::PinId(newPinId);
                        pin.Node = nullptr;  // will be fixed by RebuildAllNodes
                    }
                    for (auto& pin : clone.Outputs) {
                        int newPinId = ng.GetNextId();
                        oldToNewPin[(int)pin.ID.Get()] = newPinId;
                        pin.ID = ax::NodeEditor::PinId(newPinId);
                        pin.Node = nullptr;  // will be fixed by RebuildAllNodes
                    }
                    // Offset position slightly（数据 + 视图都要写）
                    ImVec2 srcPos = ed::GetNodePosition(src->ID);
                    clone.X = srcPos.x + 40.0f;
                    clone.Y = srcPos.y + 40.0f;
                    ed::SetNodePosition(clone.ID, ImVec2(clone.X, clone.Y));
                    clone.Value = 0.0f;
                    for (int j = 0; j < 4; ++j) { clone.InputValues[j] = 0.0f; clone.InputBools[j] = false; }
                    for (int j = 0; j < 4; ++j) { clone.StateF[j] = 0.0f; clone.StateB[j] = false; }
                    clone.StateDt = 0.0f;
                    ng.m_Nodes.push_back(std::move(clone));
                }
                // Phase 2: Clone internal links
                for (int i = 0; i < linkCount; ++i)
                {
                    int ctxLinkRaw = (int)ctxLinkIds[i].Get();
                    auto it = std::find_if(ng.m_Links.begin(), ng.m_Links.end(),
                        [ctxLinkRaw](const EditorLink& l) { return (int)l.ID.Get() == ctxLinkRaw; });
                    if (it == ng.m_Links.end()) continue;
                    int oldStart = (int)it->StartPinID.Get();
                    int oldEnd = (int)it->EndPinID.Get();
                    auto itStart = oldToNewPin.find(oldStart);
                    auto itEnd = oldToNewPin.find(oldEnd);
                    if (itStart != oldToNewPin.end() && itEnd != oldToNewPin.end())
                    {
                        ng.m_Links.emplace_back(ng.GetNextId(),
                            ax::NodeEditor::PinId(itStart->second),
                            ax::NodeEditor::PinId(itEnd->second));
                        ng.m_Links.back().Color = it->Color;
                    }
                }
                ng.RebuildAllNodes();
            }
        }
        ed::EndShortcut();
    }
    if (showNewNodePopup)
        ImGui::OpenPopup("Create New Node");
    if (showNodePopup)
        ImGui::OpenPopup("Node Context Menu");
    if (showPinPopup)
        ImGui::OpenPopup("Pin Context Menu");
    if (showLinkPopup)
        ImGui::OpenPopup("Link Context Menu");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
    if (ImGui::BeginPopup("Node Context Menu"))
    {
        auto* node = ng.FindNode(contextNodeId);
        if (node)
        {
            ImGui::Text("%s", TR(GetNodeTitle(node->Type)));
            ImGui::Separator();
        }
        if (ImGui::MenuItem(TR("Delete Node")))
            ed::DeleteNode(contextNodeId);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Pin Context Menu"))
    {
        if (ImGui::MenuItem(TR("Break Links")))
        {
            int pid = (int)contextPinId.Get();
            ng.m_Links.erase(
                std::remove_if(ng.m_Links.begin(), ng.m_Links.end(),
                    [pid](auto& l) { return (int)l.StartPinID.Get() == pid || (int)l.EndPinID.Get() == pid; }),
                ng.m_Links.end());
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Link Context Menu"))
    {
        if (ImGui::MenuItem(TR("Delete Link")))
            ed::DeleteLink(contextLinkId);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Create New Node"))
    {
        DrawAddNodeCategoryMenus([&ng, this](NodeType nt) { AddNodeWithCommand(ng, nt); });
        ImGui::Separator();
        if (ImGui::MenuItem(TR("Fit to View")))
            ng.RequestNavigate();   // 下一帧 NavigateToContent：缩放/平移到能看见所有节点
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (auto& cmd : dl->CmdBuffer)
        {
            if (cmd.UserCallback != nullptr && cmd.ElemCount == 0)
                cmd.UserCallback = nullptr;
        }
    }
    // Right sidebar — comm refs + output values
    ImGui::SameLine(0, 0);
    ManualSplitter("##S2", &ng.m_RightSideWidth, 80.0f, splitterW, true);
    ImGui::SameLine(0, 0);
    {
        ImGui::BeginChild("##RCol", ImVec2(ng.m_RightSideWidth, 0));
        if (ImGui::BeginTabBar("##RightTabs"))
        {
            if (ImGui::BeginTabItem("Bindings"))
            {
                ImGui::BeginChild("##TrigPane", ImVec2(0.0f, 0.0f), true);
                DrawTriggerSidebar(ng, ng.m_RightSideWidth - 16.0f);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Transmit"))
            {
                ImGui::BeginChild("##OVSide", ImVec2(0, 0), true);
                EditorNode* activeOut = ng.FindNode(ng.m_ActiveOutputId);
                if (activeOut && activeOut->Type != NodeType::CustomOutput) activeOut = nullptr;

                std::map<std::string, float> outputs;
                {
                    std::shared_lock<std::shared_mutex> lock(ng.GetEvalMutex());
                    outputs = ng.m_LastOutputs;
                }

                if (ng.m_CommRefs.empty())
                {
                    ImGui::TextDisabled("(No protocol - add one in .rbt)");
                }
                for (int ci : ng.m_CommRefs)
                {
                    if (ci < 0 || ci >= (int)ng.m_Comms.size()) continue;
                    const auto& comm = ng.m_Comms[(size_t)ci];
                    ImGui::Spacing();
                    ImGui::TextColored(UI::Color::InfoV4(), "%s", CommName(comm).c_str());
                    if (comm.sends.empty())
                    {
                        ImGui::Indent(12.0f);
                        ImGui::TextDisabled("(no send frames)");
                        ImGui::Unindent(12.0f);
                    }
                    for (const auto& sc : comm.sends)
                    {
                        ImGui::PushID((std::string(CommName(comm)) + "/" + sc.name).c_str());
                        if (ImGui::TreeNodeEx(sc.name,
                            ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                            "%s", sc.name))
                        {
                            bool anyField = false;
                            for (const auto& f : sc.fields)
                            {
                                anyField = true;
                                float val = 0.0f;
                                bool fromGraph = false;
                                const auto it = outputs.find(f.field_path);
                                if (it != outputs.end()) { val = it->second; fromGraph = true; }
                                else
                                {
                                    const auto fit = ng.m_FieldValues.find(f.field_path);
                                    if (fit != ng.m_FieldValues.end()) val = (float)fit->second;
                                }
                                const bool isSelected = (activeOut && activeOut->OutputTarget == f.field_path);
                                if (ImGui::Selectable(f.name.c_str(), isSelected))
                                {
                                    if (activeOut)
                                    {
                                        activeOut->OutputTarget = f.field_path;
                                        activeOut->CommIndex = ci;
                                    }
                                }
                                ImGui::SameLine(ImGui::GetContentRegionMax().x - 80.0f);
                                const ImVec4 color = fromGraph ? UI::Color::SuccessV4()
                                    : (val < 0.0f ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f) : ImVec4(0.4f, 0.8f, 1.0f, 1.0f));
                                ImGui::TextColored(color, "%s", SendValueText(f, val).c_str());
                            }
                            if (!anyField)
                                ImGui::TextDisabled("(all fields fixed)");
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();  // ##OVSide
        ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Variables"))
            {
                ImGui::BeginChild("##VarPane", ImVec2(0, 0), true);
                DrawVariablesPane(ng);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();  // ##RCol
    }
    // Restore editor context and editing state
    if (wasRunning) {
        ed::EnableShortcuts(true);
    }
    ed::SetCurrentEditor(nullptr);
}
