// ============================================================================
// File   : Robot-UI/src/ui/editors/LogicGraphCanvasDraw.cpp
// Module : UI / Editors
// Brief  : 实现逻辑图画布节点内容渲染与分割条交互绘制
// Details:
//   - DrawContent 与 DrawNodeContents 渲染各类节点引脚、实时值及交互目标
//   - 处理 KeySource、RxSource、全局读写与触发器等节点的专属控件绘制
//   - 提供 ManualSplitter 分隔条拖动以及 CommName 等协议名称解析辅助
// ============================================================================
#include "ui/editors/LogicGraphCanvas.h"
#include "platform/FileService.h"
#include <filesystem>
#include <yaml-cpp/yaml.h>
#include "core/ClipboardService.h"
#include "document/EditorSupport.h"
#include "platform/RecentFileService.h"
#include "runtime/bus/TelemetryStore.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include "ui/canvas/NodeCanvasView.h"
#include "ui/canvas/NodeCanvasModel.h"
#include "model/NodeLibrary.h"
#include <cstdio>
#include <functional>
#include <set>
namespace ed = ax::NodeEditor;

// ----------------------------------------------------------------------------
// 内部格式化与协议解析辅助区
// ----------------------------------------------------------------------------
namespace
{
    // 按发送字段的枚举项、布尔标签或小数精度格式化显示文本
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

    // 按工程协议配置、文件基名与通信名优先级解析显示名称
    std::string CommName(const CommView& comm)
    {
        namespace fs = std::filesystem;
        if (!comm.rbtPath.empty() && comm.protocolIndex >= 0)
        {
            // 优先读取工程文件协议表并忽略解析异常以回退到文件路径
            try
            {
                const YAML::Node pj = YAML::Load(FileService::ReadTextOrThrow(comm.rbtPath))["project"];
                const YAML::Node ps = pj ? pj["protocols"] : YAML::Node();
                if (ps && ps.IsSequence() && comm.protocolIndex < (int)ps.size())
                    return FileService::PathToUtf8(fs::u8path(ps[(size_t)comm.protocolIndex].as<std::string>()).stem());
            }
            catch (...) {}
        }
        // 使用 u8path 兼容 UTF-8 路径并提取无扩展名协议文件名
        if (!comm.file.empty() && fs::exists(fs::u8path(comm.file)))
            return FileService::PathToUtf8(fs::u8path(comm.file).stem());
        return comm.name;
    }
}

// ----------------------------------------------------------------------------
// 画布分隔条与主视图绘制区
// ----------------------------------------------------------------------------
// 绘制基于 ImGui 隐形按钮的垂直分隔条并更新关联面板尺寸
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

// 当存在选中逻辑图时触发节点编辑器主界面绘制
void LogicGraphEditor::DrawContent()
{
    if (m_SelectedGraph)
        DrawNodeGraphEditor(*m_SelectedGraph);
}

// ----------------------------------------------------------------------------
// 节点内容分类型绘制实现区
// ----------------------------------------------------------------------------
// 按节点类型分发绘制输入输出引脚、交互控件与绑定按钮
void LogicGraphEditor::DrawNodeContents(LogicGraph& ng, EditorNode& node,
    const std::set<std::string>& analogKeys,
    const std::vector<OutputTargetInfo>& outputTargets)
{
    auto isLinked = [&ng](int pid) { return ng.IsPinLinked(ax::NodeEditor::PinId(pid)); };
    auto onMod = []() {};
    auto showBool = [](float v) {
        if (v >= 0.5f) ImGui::TextColored(UI::Color::SuccessV4(), TR("True"));
        else           ImGui::TextDisabled("%s", TR("False"));
        };
    auto ShowPinValue = [&](PinType type, float v) {
        switch (type) {
        case PinType::Bool: showBool(v); break;
        case PinType::Int:  ImGui::TextDisabled("%d", (int)std::round(v)); break;
        case PinType::Enum: ImGui::TextDisabled("%d", (int)std::round(v)); break;
        default:            ImGui::TextDisabled("%.3f", v); break;
        }
        };
    // KeySource 分支渲染按键绑定按钮、输出引脚与类型选择器
    if (node.Type == NodeType::KeySource) {
        ImGui::PushID((int)node.ID.Get());
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        std::string btnLabel = node.KeyName.empty() ? TR("(click to select)") : node.KeyName;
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
            const ImVec2 pinMin = ImGui::GetCursorScreenPos();
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            const ImVec2 pinMax = ImGui::GetItemRectMax();
            ed::EndPin();
            // EndPin 后将引脚画布坐标转为屏幕坐标并写入 uitargets
            uitargets::Set("logic.pin.out", ed::CanvasToScreen(pinMin), ed::CanvasToScreen(pinMax));
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // RxSource 分支渲染遥测选择按钮、完整键名悬停提示与输出引脚
    if (node.Type == NodeType::RxSource) {
        ImGui::PushID((int)node.ID.Get());
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        std::string btnLabel = node.KeyName.empty() ? TR("(select telemetry)") : node.KeyName;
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
            const ImVec2 pinMin = ImGui::GetCursorScreenPos();
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            const ImVec2 pinMax = ImGui::GetItemRectMax();
            ed::EndPin();
            uitargets::Set("logic.pin.out", ed::CanvasToScreen(pinMin), ed::CanvasToScreen(pinMax));
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // ConstValue 分支提供浮点拖拽输入与输出引脚类型选择
    if (node.Type == NodeType::ConstValue) {
        ImGui::PushID((int)node.ID.Get());
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ed::EndPin();
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(70);
            ImGui::DragFloat("##Val", &node.Value, 0.01f, -100.0f, 100.0f, "%.3f");
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // CustomOutput 分支渲染值输入引脚并把路径映射为目标名
    if (node.Type == NodeType::CustomOutput) {
        ImGui::PushID((int)node.ID.Get());
        for (auto& pin : node.Inputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Input);
            const ImVec2 pinMin = ImGui::GetCursorScreenPos();
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(TR("Value"));
            const ImVec2 pinMax = ImGui::GetItemRectMax();
            ed::EndPin();
            uitargets::Set("logic.pin.in", ed::CanvasToScreen(pinMin), ed::CanvasToScreen(pinMax));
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
        if (btnLabel.empty()) btnLabel = TR("(click to select)");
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
    // ShortcutTrigger 分支渲染多路输入、触发源选择与输出引脚
    if (node.Type == NodeType::ShortcutTrigger) {
        ImGui::PushID((int)node.ID.Get());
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
        std::string btnLabel = TR("(click to select)");
        // 优先用协议与帧名拼接标签，若发送索引失效则前置告警符号
        if (node.ShortcutSendIndex >= 0 || !node.ShortcutProtocol.empty()) {
            const std::string prefix = node.ShortcutSendMode == 0 ? TR("[Toggle] ") : TR("[OneShot] ");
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
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(TR("Value"));
            ed::EndPin();
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinValue(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // 全局变量读写分支关联 GlobalVar 枚举标签绘制输入输出引脚
    if (node.Type == NodeType::GlobalRead || node.Type == NodeType::GlobalWrite) {
        ImGui::PushID((int)node.ID.Get());
        int gvidx = -1;
        const GlobalVar* gv = nullptr;
        if (node.GlobalVarId >= 0) {
            gvidx = ng.FindGlobalIndex(node.GlobalVarId);
            if (gvidx >= 0 && gvidx < (int)ng.m_GlobalVars.size())
                gv = &ng.m_GlobalVars[gvidx];
        }
        // 枚举引脚优先匹配全局变量标签表，索引越界时回退显示问号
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
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        std::string btnLabel = TR("(click to select)");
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
        for (auto& pin : node.Outputs) {
            ed::BeginPin(pin.ID, ed::PinKind::Output);
            const ImVec2 pinMin = ImGui::GetCursorScreenPos();
            ::DrawPinIcon(pin, ng.IsPinLinked(pin.ID), 255);
            ImGui::SameLine(); ImGui::TextUnformatted(pin.Name.c_str());
            const ImVec2 pinMax = ImGui::GetItemRectMax();
            ed::EndPin();
            uitargets::Set("logic.pin.out", ed::CanvasToScreen(pinMin), ed::CanvasToScreen(pinMax));
            ImGui::SameLine(0, 6);
            DrawPinTypeSelector(&pin, onMod);
            ImGui::SameLine(0, 8);
            ShowPinVal(pin.Type, node.Value);
        }
        ImGui::PopID();
        return;
    }
    // TriggerTable 分支动态维护输入引脚数量与触发槽位文本
    if (node.Type == NodeType::TriggerTable) {
        ImGui::PushID((int)node.ID.Get());
        int desired = (int)node.Param[0];
        if (desired < 1) { desired = 1; node.Param[0] = 1.0f; }
        if (desired > 8) { desired = 8; node.Param[0] = 8.0f; }
        // 移除多余输入引脚前先清理关联连线，防止留下悬空链接
        while ((int)node.Inputs.size() > desired) {
            auto& lastPin = node.Inputs.back();
            ng.m_Links.erase(
                std::remove_if(ng.m_Links.begin(), ng.m_Links.end(),
                    [&](const EditorLink& l) {
                        return l.StartPinID == lastPin.ID || l.EndPinID == lastPin.ID;
                    }), ng.m_Links.end());
            node.Inputs.pop_back();
        }
        while ((int)node.Inputs.size() < desired) {
            int idx = (int)node.Inputs.size();
            char nameBuf[8];
            snprintf(nameBuf, sizeof(nameBuf), "T%d", idx);
            node.Inputs.push_back(EditorPin(ng.AllocPinId(), nameBuf, PinType::Float));
        }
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
        ImGui::PushID("Slots");
        auto& labels = node.ModeLabels;
        if (labels.empty()) labels.push_back("0");
        int slots = (int)node.Param[0];
        if (ImGui::Button(TR("+ Slot")) && slots < 8) {
            node.Param[0] = (float)(slots + 1);
            if ((int)labels.size() <= slots) labels.push_back("0");

        }
        ImGui::SameLine();
        if (ImGui::Button(TR("- Slot")) && slots > 1) {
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
                // 仅在回车确认或控件失焦后写回标签，避免编辑中频繁变更
                bool confirmed = ImGui::InputText("##val", buf, sizeof(buf),
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal);
                if (confirmed || ImGui::IsItemDeactivatedAfterEdit()) {
                    labels[s] = buf;

                }
            }
            else {
                ImGui::TextDisabled("%s", TR("(no label)"));
            }
            ImGui::PopID();
        }
        ImGui::PopID();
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
    // 其余通用节点提取可用键与输出目标列表后交由通用函数绘制
    std::vector<std::string> avKeys(ng.m_AvailableKeys.begin(), ng.m_AvailableKeys.end());
    std::vector<std::string> outNames, outPaths;
    for (auto& t : outputTargets) { outNames.push_back(t.name); outPaths.push_back(t.field_path); }
    DrawGenericNodeBody(node, analogKeys, avKeys, outNames, outPaths, isLinked, onMod);
}

// ----------------------------------------------------------------------------
// 右键新增节点菜单绘制区
// ----------------------------------------------------------------------------
// 按分类绘制节点创建子菜单，并将特殊源与输出节点置于底部
static void DrawAddNodeCategoryMenus(std::function<void(NodeType)> addFn)
{
    for (int catIdx = 0; catIdx < 5; ++catIdx) {
        NodeCategory cat = (NodeCategory)(catIdx);
        int cnt = GetCategoryNodeCount(cat);
        if (cnt == 0) continue;
        if (ImGui::BeginMenu(TR(GetCategoryName(cat)))) {
            for (int i = 0; i < cnt; ++i) {
                NodeType nt = GetCategoryNodeType(cat, i);
                // 跳过输入源、常量与输出类特殊节点，避免与底部分隔菜单重复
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

// ----------------------------------------------------------------------------
// 节点图编辑器主渲染与交互
// ----------------------------------------------------------------------------
// 绘制LogicGraph编辑界面，协同左右边栏、节点画布与通信发送预览
void LogicGraphEditor::DrawNodeGraphEditor(LogicGraph& ng)
{
    if (ng.m_IsRunning)
        ng.EvaluateForDisplay(ng.GetKeyValuesSnapshot());
    // 停止态有UI快捷动作且输入变化时临时屏蔽发送，仅做显示求值刷新状态
    else if (!ng.IsSuppressedActions() && ng.HasUiShortcutActions() &&
        ng.ConsumeKeyValuesChanged())
    {
        const bool oldSuppressSend = ng.IsSuppressSendActions();
        ng.SetSuppressSendActions(true);
        ng.EvaluateForDisplay(ng.GetKeyValuesSnapshot());
        ng.SetSuppressSendActions(oldSuppressSend);
    }
    float splitterW = 5.0f;
    float totalAvail = ImGui::GetContentRegionAvail().x;
    float canvasW = totalAvail - ng.m_LeftSideWidth - ng.m_RightSideWidth - splitterW * 2;
    if (canvasW < 100.0f) canvasW = 100.0f;
    ed::SetCurrentEditor(m_Canvas.Context());
    bool wasRunning = ng.m_IsRunning;
    // 运行态禁用画布快捷键并在函数末尾恢复，防止误触编辑操作
    if (wasRunning)
        ed::EnableShortcuts(false);
        ng.m_OutputTargets.clear();
        for (int ci = 0; ci < (int)ng.m_CommRefs.size(); ++ci) {
            const int realIdx = ng.m_CommRefs[ci];
            if (realIdx < 0 || realIdx >= (int)ng.m_Comms.size()) continue;
            const CommView& cv = ng.m_Comms[(size_t)realIdx];
            for (const auto& p : cv.sends) {
                for (const auto& f : p.fields) {
                    OutputTargetInfo t;
                    t.field_path = f.field_path;
                    t.name = f.field_path;
                    t.encoding = f.encoding;
                    t.comm_index = ci;
                    ng.m_OutputTargets.push_back(t);
                }
            }
        }

    static ed::NodeId contextNodeId = 0;
    static ed::LinkId contextLinkId = 0;
    static ed::PinId  contextPinId = 0;
    totalAvail = ImGui::GetWindowContentRegionMax().x - ImGui::GetWindowContentRegionMin().x;
    canvasW = totalAvail - ng.m_LeftSideWidth - ng.m_RightSideWidth - splitterW * 2;
    // 画布宽度不足100时按比例缩减左右边栏并兜底最小宽度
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

    // ----------------------------------------------------------------------------
    // 左侧输入与遥测边栏
    // ----------------------------------------------------------------------------
    ImGui::BeginChild("##LeftCol", ImVec2(ng.m_LeftSideWidth, 0));
    if (ImGui::BeginTabBar("##LeftTabs"))
    {
        if (ImGui::BeginTabItem(TR("Inputs")))
        {
            ImGui::BeginChild("##KVPane", ImVec2(0.0f, 0.0f), true);
            DrawKeyValuesSidebar(ng, ng.m_LeftSideWidth - 16.0f, ng.m_AnalogKeys);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Telemetry")))
        {
            ImGui::BeginChild("##RxPane", ImVec2(0.0f, 0.0f), true);
            DrawRxPane(ng);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ManualSplitter("##S1", &ng.m_LeftSideWidth, 200.0f, splitterW);
    ImGui::SameLine(0, 0);
    if (ng.m_NavigateFrame > 0)
    {
        ng.NavigateToOrigin();
        ng.m_NavigateFrame = 0;
    }
    const ImVec2 canvasScreenMin = ImGui::GetCursorScreenPos();
    const float  canvasScreenH = ImGui::GetContentRegionAvail().y;
    uitargets::Set("logic.canvas", canvasScreenMin,
        ImVec2(canvasScreenMin.x + std::max(0.0f, canvasW), canvasScreenMin.y + std::max(0.0f, canvasScreenH)));

    // ----------------------------------------------------------------------------
    // 画布节点与连线绘制
    // ----------------------------------------------------------------------------
    ed::Begin("##Canvas", ImVec2(canvasW, 0));
    {
        // 持有EvalMutex共享锁读取节点与连线状态，避免与后台求值竞争
        std::shared_lock<std::shared_mutex> evalLock(ng.GetEvalMutex());
        for (auto& node : ng.m_Nodes)
        {
            ed::PushStyleColor(ed::StyleColor_NodeBg, ImColor(60, 60, 60, 200));
            ed::PushStyleColor(ed::StyleColor_NodeBorder, node.Color);
            ed::PushStyleColor(ed::StyleColor_PinRect, ImColor(60, 180, 255, 150));
            ed::PushStyleColor(ed::StyleColor_PinRectBorder, ImColor(60, 180, 255, 150));
            ed::BeginNode(node.ID);
            // 在BeginNode内消费m_PendingPos坐标并同步给画布后移除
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

                auto* dl = ImGui::GetWindowDrawList();
                const ImVec2 hdrStart = ImGui::GetCursorScreenPos();
                const float hdrH = ImGui::GetTextLineHeight() + 8.0f;
                const ImVec4 nc = (ImVec4)node.Color;
                dl->AddRectFilled(
                    ImVec2(hdrStart.x - 4.0f, hdrStart.y - 3.0f),
                    ImVec2(hdrStart.x + nodeWidth + 4.0f, hdrStart.y + hdrH - 1.0f),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(nc.x, nc.y, nc.z, 0.14f)), 4.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, nc);
                ImGui::TextUnformatted(TR(GetNodeTitle(node.Type)));
                ImGui::PopStyleColor();
                ImGui::Dummy(ImVec2(nodeWidth, 5.0f));
                ImVec2 cursor = ImGui::GetCursorScreenPos();
                dl->AddLine(ImVec2(cursor.x - ImGui::GetStyle().FramePadding.x, cursor.y),
                    ImVec2(cursor.x + nodeWidth - ImGui::GetStyle().FramePadding.x, cursor.y),
                    UI::Color::Border(), 1.0f);
                ImGui::Dummy(ImVec2(nodeWidth, 3.0f));
                DrawNodeContents(ng, node, ng.m_AnalogKeys, ng.m_OutputTargets);
                ImGui::Dummy(ImVec2(nodeWidth, 6.0f));
            }
            ed::EndNode();
            ed::PopStyleColor(4);
            const ImVec2 nPos = ed::GetNodePosition(node.ID);
            const ImVec2 nSz = ed::GetNodeSize(node.ID);
            // 将有效尺寸的关键节点从画布坐标转为屏幕坐标并注册UI锚点
            if (nSz.x > 10.0f && nSz.y > 10.0f)
            {
                const ImVec2 sMin = ed::CanvasToScreen(nPos);
                const ImVec2 sMax = ed::CanvasToScreen(ImVec2(nPos.x + nSz.x, nPos.y + nSz.y));
                if (node.Type == NodeType::KeySource)
                    uitargets::Set("logic.node.key", sMin, sMax);
                else if (node.Type == NodeType::CustomOutput)
                    uitargets::Set("logic.node.out", sMin, sMax);
            }
        }
        for (auto& link : ng.m_Links)
            ed::Link(link.ID, link.StartPinID, link.EndPinID, link.Color, 2.0f);

    }

    // ----------------------------------------------------------------------------
    // 连线拖拽与上下文交互
    // ----------------------------------------------------------------------------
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
                            // 校验引脚方向并在反向拖拽时交换起止端，同向引脚拒绝连线
                            bool si = false, ti = false;
                            for (auto& n : ng.m_Nodes) {
                                for (auto& p : n.Inputs) { if (p.ID == outId)si = true; if (p.ID == inId)ti = true; }
                            }
                            if (si && !ti) std::swap(outId, inId);
                            else if (si == ti) { ng.m_LinkSourcePin = ed::PinId(0); goto cc_end; }
                            ng.m_Links.emplace_back(ng.AllocLinkId(), outId, inId);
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
        // 通过Suspend暂停画布坐标系，在屏幕空间检测右键菜单并记录目标ID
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

    if (!ng.m_IsRunning)
        HandleClipboard(m_ClipboardPath);
    if (!ng.m_IsRunning && ed::BeginShortcut())
    {
        if (ed::AcceptCreateNode())
        {
            showNewNodePopup = true;
        }
        else if (ed::AcceptDuplicate())
        // 复制选中节点及其内部连线，重映射ID并清零运行态后调用RebuildAllNodes
        {
            int ctxSize = ed::GetActionContextSize();
            if (ctxSize > 0)
            {
                std::vector<ed::NodeId> ctxNodeIds(ctxSize);
                int nodeCount = ed::GetActionContextNodes(ctxNodeIds.data(), ctxSize);
                std::vector<ed::LinkId> ctxLinkIds(ctxSize);
                int linkCount = ed::GetActionContextLinks(ctxLinkIds.data(), ctxSize);
                std::map<int, int> oldToNewNode;
                std::map<int, int> oldToNewPin;
                for (int i = 0; i < nodeCount; ++i)
                {
                    EditorNode* src = ng.FindNode(ax::NodeEditor::NodeId(ctxNodeIds[i].Get()));
                    if (!src) continue;
                    int newId = ng.AllocNodeId();
                    int oldId = (int)ctxNodeIds[i].Get();
                    oldToNewNode[oldId] = newId;
                    EditorNode clone = *src;
                    clone.ID = ax::NodeEditor::NodeId(newId);
                    for (auto& pin : clone.Inputs) {
                        int newPinId = ng.AllocPinId();
                        oldToNewPin[(int)pin.ID.Get()] = newPinId;
                        pin.ID = ax::NodeEditor::PinId(newPinId);
                        pin.Node = nullptr;
                    }
                    for (auto& pin : clone.Outputs) {
                        int newPinId = ng.AllocPinId();
                        oldToNewPin[(int)pin.ID.Get()] = newPinId;
                        pin.ID = ax::NodeEditor::PinId(newPinId);
                        pin.Node = nullptr;
                    }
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
                        ng.m_Links.emplace_back(ng.AllocLinkId(),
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
            ng.RequestNavigate();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    // 清空ElemCount为0的UserCallback，避免空绘制命令触发无效回调
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (auto& cmd : dl->CmdBuffer)
        {
            if (cmd.UserCallback != nullptr && cmd.ElemCount == 0)
                cmd.UserCallback = nullptr;
        }
    }
    ImGui::SameLine(0, 0);
    ManualSplitter("##S2", &ng.m_RightSideWidth, 80.0f, splitterW, true);
    ImGui::SameLine(0, 0);

    // ----------------------------------------------------------------------------
    // 右侧绑定、发送与变量边栏
    // ----------------------------------------------------------------------------
    {
        ImGui::BeginChild("##RCol", ImVec2(ng.m_RightSideWidth, 0));
        if (ImGui::BeginTabBar("##RightTabs"))
        {
            if (ImGui::BeginTabItem(TR("Bindings")))
            {
                ImGui::BeginChild("##TrigPane", ImVec2(0.0f, 0.0f), true);
                DrawTriggerSidebar(ng, ng.m_RightSideWidth - 16.0f);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Transmit")))
            {
                ImGui::BeginChild("##OVSide", ImVec2(0, 0), true);
                EditorNode* activeOut = ng.FindNode(ng.m_ActiveOutputId);
                if (activeOut && activeOut->Type != NodeType::CustomOutput) activeOut = nullptr;

                std::map<std::string, float> outputs;
                {
                    // 加EvalMutex共享锁拷贝m_LastOutputs快照，减少UI渲染持锁时间
                    std::shared_lock<std::shared_mutex> lock(ng.GetEvalMutex());
                    outputs = ng.m_LastOutputs;
                }

                if (ng.m_CommRefs.empty())
                {
                    ImGui::TextDisabled("%s", TR("(No protocol - add one in .rbt)"));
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
                        ImGui::TextDisabled("%s", TR("(no send frames)"));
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
                                // 优先读取图求值输出并回退至m_FieldValues，点击可绑定activeOut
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
                                ImGui::TextDisabled("%s", TR("(all fields fixed)"));
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();
        ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Variables")))
            {
                ImGui::BeginChild("##VarPane", ImVec2(0, 0), true);
                DrawVariablesPane(ng);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
    }
    if (wasRunning) {
        ed::EnableShortcuts(true);
    }
    ed::SetCurrentEditor(nullptr);
}
