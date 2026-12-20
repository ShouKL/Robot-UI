// ============================================================================
// File   : Robot-UI/src/ui/editors/ProtocolRawView.cpp
// Module : UI / Editors
// Brief  : 实现原始协议连接参数配置、帧表格编辑与片段插入弹窗
// Details:
//   - DrawCommConfig 渲染 UDP/TCP/Serial 链路参数、串口下拉及收发帧列表
//   - DrawTable 与弹窗逻辑支持帧布局字段编辑及 InsertFragment 片段插入
//   - 提供 InputHexBytes 与 DrawComPortCombo 处理十六进制输入与端口刷新
// ============================================================================
#include "ui/editors/ProtocolEditor.h"
#include "platform/FileService.h"
#include "ui/editors/ProtocolEditorInternal.h"
#include "platform/SerialPorts.h"
#include "core/StringUtil.h"
#include "runtime/bus/RuntimeMode.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"

#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <numeric>

using namespace protocol_editor_internal;

// ----------------------------------------------------------------------------
// 基础输入控件辅助函数
// ----------------------------------------------------------------------------
// 绘制定长缓冲区字符串输入框并在文本变更时同步写回目标字符串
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
// 绘制十六进制字节数组输入框并在失焦提交后解析回写
static bool InputHexBytes(const char* label, std::vector<int>& bytes, float width = 0.0f)
{
    static const void* owner = nullptr;
    static char buf[256] = {};
    // 对比目标地址缓存格式化文本，避免每帧重写缓冲区覆盖输入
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
    // 仅在失焦后解析空格或逗号分隔的十六进制字节，非法值则放弃修改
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
// 绘制带自动枚举与手动刷新功能的串口选择下拉框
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
        // 首次展开或弹窗重新出现时重新枚举系统可用串口并缓存列表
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
            ImGui::TextDisabled(TR("%s (not detected)"), value.c_str());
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

// ----------------------------------------------------------------------------
// 通信参数与协议帧管理界面
// ----------------------------------------------------------------------------
// 绘制链路传输参数及收发协议帧列表，支持增删与内联重命名
void ProtocolEditorPanel::DrawCommConfig(bool showConnection, bool showFrameSettings)
{
    const bool readOnly = RuntimeManager::GlobalMode() != 0;
    proto::LinkConfig& link = m_Model.Link();
    if (showConnection && ImGui::CollapsingHeader(TR("Connection"), ImGuiTreeNodeFlags_DefaultOpen))
    {
        static const char* kTransportLabels[] = { "UDP", "TCP", "SERIAL" };
        static const char* kTransportIds[] = { "udp", "tcp", "serial" };
        std::string transport = rui::ToLower(link.transport);
        if (transport != "udp" && transport != "tcp" && transport != "serial")
            transport = "udp";
        int ti = (transport == "tcp") ? 1 : (transport == "serial" ? 2 : 0);
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::Combo("##transport", &ti, kTransportLabels, 3))
        {
            PushUndo();
            link.transport = kTransportIds[ti];
            // 切换至串口模式时为非法的波特率或帧格式字段填充默认值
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
            link.transport = transport;
        }
        ImGui::SameLine();

        auto drawRate = [&]() {
            ImGui::TextDisabled("频率");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(65.0f);
            ImGui::InputInt("##freq", &link.sendFreqHz, 0, 0);
            TrackEditEnd();
            ImGui::SameLine();
            ImGui::TextDisabled("Hz");
            ImGui::SameLine();
            ImGui::TextDisabled("连接重试");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(55.0f);
            if (ImGui::InputInt("##connretry", &link.connectRetry, 0, 0))
                link.connectRetry = std::clamp(link.connectRetry, 1, 20);
            TrackEditEnd();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", "连接尝试次数（含首次）");
            ImGui::SameLine();
            ImGui::TextDisabled("发送重试");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(55.0f);
            if (ImGui::InputInt("##sendretry", &link.sendRetry, 0, 0))
                link.sendRetry = std::clamp(link.sendRetry, 1, 20);
            TrackEditEnd();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", "每帧发送次数");
        };

        if (link.transport == "serial")
        {
            ImGui::TextDisabled(TR("Serial"));
            ImGui::SameLine();
            DrawComPortCombo("##com", link.comPort, 125.0f, [this]() { PushUndo(); });
            ImGui::SameLine();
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
            ImGui::TextDisabled("主机");
            ImGui::SameLine();
            InputTextString("##host", link.host, 160.0f);
            TrackEditEnd();
            ImGui::SameLine();
            ImGui::TextDisabled("远端");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputInt("##rport", &link.remotePort, 0, 0);
            TrackEditEnd();
            ImGui::SameLine();
            ImGui::TextDisabled("本地");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputInt("##lport", &link.localPort, 0, 0);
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
        int addDir = 0;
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
                    // 响应回车或失焦提交重命名，二次校验索引以防重复推入撤销记录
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

        // 延迟到循环外执行帧删除并修正当前选中下标，防止遍历期间容器失效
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
        // 延迟到循环外追加新帧并递增生成唯一默认名，随后自动切换选中项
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

// ----------------------------------------------------------------------------
// 帧字段布局条带绘制
// ----------------------------------------------------------------------------
// 绘制当前帧端序开关、长度统计及横向滚动的字段卡片条带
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
    {
        const ImVec2 sp = ImGui::GetWindowPos();
        const ImVec2 ss = ImGui::GetWindowSize();
        // 上报条带区域的屏幕坐标矩形供外部 UI 定位或引导高亮使用
        uitargets::Set("proto.strip", sp, ImVec2(sp.x + ss.x, sp.y + ss.y));
    }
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
        // 按字段字节数线性放大卡片宽度并设上限，避免大数组撑爆横向条带
        const float w = 84.0f + std::min(118.0f, (float)(size > 1 ? (size - 1) * 14 : 0));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 sz(w, 66.0f);
        ImGui::PushID(i);
        // 先放置 InvisibleButton 接管点击与悬停状态，再通过 DrawList 自绘卡片
        ImGui::InvisibleButton("##blk", sz);
        if (i == 0) uitargets::SetLastItem("proto.field.0");
        else if (i == 1) uitargets::SetLastItem("proto.field.1");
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

        // 启用矩形裁剪防止字段名称与偏移文本溢出卡片边界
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

    // 在字段循环结束后统一执行删除、插入与拖拽重排，避免容器迭代器失效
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

    ImGui::Separator();
    if (m_Selected < 0 || m_Selected >= (int)fields.size())
    {
        ImGui::TextDisabled("%s", TR("Select a field above to edit its properties."));
        return;
    }

    // ----------------------------------------------------------------------------
    // 选中字段属性编辑区
    // ----------------------------------------------------------------------------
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
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("%s", TR("Name"));
        ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
        InputTextString("##pname", row.name);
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
        // 切换字段来源时联动重置校验算法、隐藏属性及标量位宽
        if (ImGui::Combo("##psource", &source, kSourceNames, 3))
        {
            PushUndo();
            row.source = (proto::FieldSource)source;
            if (row.source == proto::FieldSource::Fixed)
            {
                row.compute = proto::FieldCompute::None;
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
                TrackEditEnd();
            }
            ImGui::TextDisabled("%s", TR("Unit"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            InputTextString("##punit", row.unit);
            TrackEditEnd();
        }

        // 长度字段固定覆盖负载区，仅校验类计算字段开放覆盖范围选项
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
            TrackEditEnd();
        }

        if (computedCover)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", TR("Group"));
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            InputTextString("##pgroup2", row.group);
            TrackEditEnd();
        }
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
        // 以选中行索引缓存枚举编辑缓冲，按分号与等号双向同步选项列表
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

// ----------------------------------------------------------------------------
// 协议片段插入弹窗
// ----------------------------------------------------------------------------
// 渲染协议片段插入弹窗，支持加载或粘贴YAML模板、筛选字段并按索引范围批量插入
void ProtocolEditorPanel::DrawInsertPopup()
{
    if (!m_ShowInsert)
        return;
    ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("##insert_fragment", nullptr, ImGuiWindowFlags_NoSavedSettings))
        return;
    static std::vector<std::string> snippetFiles;
    static int snippetSel = 0;
    static bool scannedOnce = false;
    auto scanSnippets = [&]() {
        snippetFiles.clear();
        // 按预设优先级探测片段目录，命中首个存在的路径后即停止扫描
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
                    snippetFiles.push_back(FileService::PathToUtf8(e.path()));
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
        const std::string curName = FileService::PathToUtf8(std::filesystem::u8path(snippetFiles[snippetSel]).filename());
        const char* cur = curName.c_str();
        if (ImGui::BeginCombo("##snippetfile", cur))
        {
            for (int i = 0; i < (int)snippetFiles.size(); ++i)
            {
                const std::string label = FileService::PathToUtf8(std::filesystem::u8path(snippetFiles[i]).filename());
                if (ImGui::Selectable(label.c_str(), i == snippetSel))
                {
                    snippetSel = i;
                    std::FILE* fp = nullptr;
                    // 将UTF-8路径转为宽字符并调用_wfopen_s以二进制读取片段，上限8KB
                    const std::wstring wpath = std::filesystem::u8path(snippetFiles[i]).wstring();
                    if (_wfopen_s(&fp, wpath.c_str(), L"rb") == 0 && fp)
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
    // 截断超长片段文本至静态缓冲区上限，避免InputTextMultiline越界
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
    if (m_FrameIndex >= 0 && m_FrameIndex < (int)m_Model.Frames().size())
    {
        const int total = (int)m_Model.Frames()[m_FrameIndex].fields.size();
        static int posMode = 0;
        ImGui::SetNextItemWidth(150.0f);
        const char* posItems[] = {
            TR("Append to end"), TR("Insert before selected row"), TR("Insert after selected row")
        };
        ImGui::Combo("##pos", &posMode, posItems, IM_ARRAYSIZE(posItems));
        // 按模式计算插入下标并限制不超过总行数，-1表示追加到末尾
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
        // 结束索引小于起始索引时回退为单次展开，并仅收集勾选的字段名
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
