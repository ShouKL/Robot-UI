// ============================================================================
// File   : Robot-UI/src/ui/editors/LogicGraphInspectorView.cpp
// Module : UI / Editors
// Brief  : 实现逻辑图编辑器接收、键值、变量与触发器侧边面板
// Details:
//   - DrawRxPane 与 DrawKeyValuesSidebar 展示遥测与键值快照并支持节点绑定
//   - DrawVariablesPane 渲染 GlobalVar 全局变量表格、类型切换及枚举编辑
//   - DrawTriggerSidebar 列出协议发送帧与动作供 ShortcutTrigger 节点分配
// ============================================================================
#include "ui/editors/LogicGraphCanvas.h"
#include "platform/FileService.h"
#include "runtime/bus/TelemetryStore.h"
#include "ui/common/Style.h"
#include "ui/canvas/NodeCanvasModel.h"
#include <functional>
#include <filesystem>
#include <yaml-cpp/yaml.h>
#include <set>
namespace ed = ax::NodeEditor;

// ----------------------------------------------------------------------------
// 内部辅助函数
// ----------------------------------------------------------------------------
namespace
{
    // 按工程配置、本地文件路径与默认名称三级回退解析 UTF-8 协议显示名
    std::string ProtocolName(const CommView& comm)
    {
        namespace fs = std::filesystem;
        // 优先按索引读取工程 YAML 中的协议路径并转 UTF-8，失败时静默回退
        if (!comm.rbtPath.empty() && comm.protocolIndex >= 0)
        {
            try
            {
                const YAML::Node pj = YAML::Load(FileService::ReadTextOrThrow(comm.rbtPath))["project"];
                const YAML::Node ps = pj ? pj["protocols"] : YAML::Node();
                if (ps && ps.IsSequence() && comm.protocolIndex < (int)ps.size())
                    return FileService::PathToUtf8(fs::u8path(ps[(size_t)comm.protocolIndex].as<std::string>()).stem());
            }
            catch (...) {}
        }
        if (!comm.file.empty() && fs::exists(fs::u8path(comm.file)))
            return FileService::PathToUtf8(fs::u8path(comm.file).stem());
        return comm.name;
    }
}

// ----------------------------------------------------------------------------
// 接收帧与键值侧栏绘制
// ----------------------------------------------------------------------------
// 绘制接收帧可写字段与实时遥测值，点击可绑定至当前 RxSource 节点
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
            ImGui::TextDisabled("%s", TR("(no receive frames)"));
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
                // 依次按协议加帧加字段、帧加字段与纯字段名三级优先级查找遥测快照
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
                ImGui::TextDisabled("%s", TR("(no fields)"));
            ImGui::Unindent(8.0f);
            ImGui::TreePop();
        }
    }
}

// 绘制输入键值侧栏展示布尔或模拟量快照，并支持绑定至 KeySource 节点
void LogicGraphEditor::DrawKeyValuesSidebar(LogicGraph& ng, float sideWidth, const std::set<std::string>& analogKeys)
{
    std::map<std::string, float> snapshot = ng.GetKeyValuesSnapshot();
    std::set<std::string> keys(ng.m_AvailableKeys.begin(), ng.m_AvailableKeys.end());
    EditorNode* activeKS = ng.FindNode(ng.m_ActiveKeySourceId);
    if (activeKS && activeKS->Type != NodeType::KeySource) activeKS = nullptr;
    if (keys.empty())
    {
        ImGui::TextDisabled("%s", TR("(empty)"));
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

// ----------------------------------------------------------------------------
// 全局变量管理与属性编辑
// ----------------------------------------------------------------------------
// 绘制全局变量表格与底部属性编辑区，支持右键增删及类型和枚举标签修改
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
        ImGui::TableSetupColumn(TR("Name"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 58.0f);
        ImGui::TableSetupColumn(TR("Value"), ImGuiTableColumnFlags_WidthFixed, 82.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < (int)ng.m_GlobalVars.size(); ++i)
        {
            // 使用固定偏移量 20000 隔离表格行 ImGui ID，避免与其余控件冲突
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
                    "%s", v >= 0.5f ? TR("True") : TR("False"));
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
    // 在表格绘制结束后延迟执行变量删除并提前返回，防止后续属性区越界访问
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
            // 仅在回车提交时按逗号分割并裁剪首尾空格来重建 Enum 标签集合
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

    ImGui::Checkbox(TR("Visible"), &gv.visible);
}

// ----------------------------------------------------------------------------
// 快捷触发器绑定面板
// ----------------------------------------------------------------------------
// 绘制预设快捷动作与通信发送帧树，为选中 ShortcutTrigger 节点分配触发目标
void LogicGraphEditor::DrawTriggerSidebar(LogicGraph& ng, float sideWidth)
{
    EditorNode* activeTrig = ng.FindNode(ng.m_ActiveTriggerId);
    if (activeTrig && activeTrig->Type != NodeType::ShortcutTrigger) {
        ng.m_ActiveTriggerId = ax::NodeEditor::NodeId(0);
        activeTrig = nullptr;
    }
    (void)sideWidth;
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
                ImGui::TextDisabled("%s", TR("(no send frames)"));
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
                    // 同时兼容新版协议加帧名匹配与旧版扁平索引 ShortcutSendIndex 匹配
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
        ImGui::TextDisabled("%s", TR("\n(click a ShortcutTrigger node to assign)"));
}
