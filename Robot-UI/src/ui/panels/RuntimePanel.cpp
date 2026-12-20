// ============================================================================
// File   : Robot-UI/src/ui/panels/RuntimePanel.cpp
// Module : UI / Panels
// Brief  : 实现运行状态面板的连接控制、预览启停及实时信号与诊断渲染
// Details:
//   - Connect、StartPreview 与 ReconnectNames 通过 drive 启停链路
//   - DrawContent、DrawEvents 与 DrawDiagnostics 渲染急停、事件与资源表
//   - DrawWritableControls 与 DrawSignalTable 渲染可写协议字段及动作
// ============================================================================
#include "ui/panels/RuntimePanel.h"
#include "ui/panels/RuntimePanelInternal.h"
#include "core/NotificationBus.h"
#include "model/StreamModel.h"
#include "platform/DirectoryWatcher.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/bus/RobotStateView.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "runtime/video/VideoRuntime.h"
#include "ui/common/Style.h"
#include "Walnut/Core/Log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

using namespace runtimepanel_internal;

// ----------------------------------------------------------------------------
// 链路连接与运行控制
// ----------------------------------------------------------------------------
// 获取当前选中的链路名，为空时回退到首个正在运行的链路
std::string RuntimePanel::CurPipeline() const
{
    if (!m_CurrentPipeline.empty())
        return m_CurrentPipeline;
    const auto names = drive::RunningNames();
    return names.empty() ? std::string() : names.front();
}
// 按当前传输类型生成串口名或 host:port 格式的连接端点文本
std::string RuntimePanel::Endpoint() const
{
    if (m_Bundle.transport == "serial")
        return m_Bundle.comPort;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s:%d", m_Bundle.host.c_str(), m_Bundle.remotePort);
    return buf;
}
// 在工程重载后遍历给定链路名，自动重连未运行且端点有效的链路
void RuntimePanel::ReconnectNames(const std::vector<std::string>& names)
{
    for (const auto& n : names)
    {
        if (drive::IsRunningNamed(n))
            continue;
        const project::GraphBundle* target = nullptr;
        for (const auto& b : m_Pipelines)
            if (b.name == n) { target = &b; break; }
        if (!target)
        {
            WL_WARN_TAG("RUNTIME", "重载后找不到链路 '{}'，未自动重连", n);
            continue;
        }
        const std::string ep = (target->transport == "serial")
            ? target->comPort
            : (target->host + ":" + std::to_string(target->remotePort));
        if (!HasEndpoint(*target))
            continue;
        if (drive::StartNamed(target->name, *target, ep))
            WL_INFO_TAG("RUNTIME", "重载后已重连 '{}' -> {}", target->name, ep);
    }
}
// 若工程已过期则先重新加载，并以仅预览模式启动当前链路驱动
bool RuntimePanel::StartPreview()
{
    if (m_ProjectStale)
    {
        LoadProject(m_ProjectPath);
        m_ProjectStale = false;
    }
    if (!m_Loaded || m_Bundle.name.empty())
        return false;
    if (drive::IsPreviewNamed(m_Bundle.name))
        return true;
    if (drive::IsRunningNamed(m_Bundle.name))
        return false;
    return drive::StartNamed(m_Bundle.name, m_Bundle, std::string(), true);
}
void RuntimePanel::StopPreview()
{
    if (!m_Bundle.name.empty() && drive::IsPreviewNamed(m_Bundle.name))
        drive::StopNamed(m_Bundle.name);
}
bool RuntimePanel::IsPreviewing() const
{
    return !m_Bundle.name.empty() && drive::IsPreviewNamed(m_Bundle.name);
}
// 同步最新工程与帧启用状态，终止预览后启动当前链路驱动及视频流
void RuntimePanel::Connect()
{
    if (m_ProjectStale)
    {
        LoadProject(m_ProjectPath);
        m_ProjectStale = false;
    }
    if (!m_Loaded)
        return;
    // 正式连接与预览模式互斥，启动前需先停止同链路预览
    if (drive::IsPreviewNamed(m_Bundle.name))
        drive::StopNamed(m_Bundle.name);
    const drive::LinkState state = drive::GetLinkStateNamed(m_Bundle.name);
    if (state == drive::LinkState::Connecting
        || state == drive::LinkState::Connected || state == drive::LinkState::Closing)
        return;
    RefreshProjectBundles();
    // 将界面勾选的帧启用状态同步回 GraphBundle，再交由驱动加载
    for (size_t i = 0; i < m_Bundle.frames.size() && i < m_FrameEnabled.size(); ++i)
        m_Bundle.frames[i].enabled = m_FrameEnabled[i] != 0;
    const std::string ep = Endpoint();
    if (!HasEndpoint(m_Bundle))
    {
        WL_WARN_TAG("RUNTIME", "没有连接目标（协议里的 host/port 或串口名）");
        return;
    }
    if (drive::StartNamed(m_Bundle.name, m_Bundle, ep))
    {
        // 驱动启动成功后立即应用界面缓存的 EvalPolicy 评估策略
        drive::SetEvalPolicyNamed(m_Bundle.name, (drive::EvalPolicy)m_PendingEvalPolicy);
        WL_INFO_TAG("RUNTIME", "驱动已启动 {} ({})", ep, TransportLabel(m_Bundle.transport));
    }
    if (m_LiveStreamMgr)
        m_LiveStreamMgr->ConnectAll();
}
// 断开实时视频流与当前链路驱动，并在原本为正式运行态时触发停止回调
void RuntimePanel::Disconnect()
{
    // 按先视频流后底层通信驱动的顺序断开连接，预览态不触发停止回调
    if (m_LiveStreamMgr)
        m_LiveStreamMgr->DisconnectAll();
    const bool wasLive = drive::IsRunningNamed(m_Bundle.name)
        && !drive::IsPreviewNamed(m_Bundle.name);
    if (drive::IsRunningNamed(m_Bundle.name))
    {
        drive::StopNamed(m_Bundle.name);
        WL_INFO_TAG("RUNTIME", "已断开");
    }
    if (wasLive && m_OnRuntimeStopped)
        m_OnRuntimeStopped();
}
bool RuntimePanel::IsConnected() const
{
    return drive::GetLinkStateNamed(m_Bundle.name) == drive::LinkState::Connected
        && !drive::IsPreviewNamed(m_Bundle.name);
}
// 仅在当前链路正在运行时停止驱动，实际不在此处直接重启
void RuntimePanel::RestartIfRunning()
{
    if (!drive::IsRunningNamed(m_Bundle.name))
        return;
    drive::StopNamed(m_Bundle.name);
}

// ----------------------------------------------------------------------------
// 匿名空间与 UI 渲染辅助
// ----------------------------------------------------------------------------
namespace
{
    void SectionTitle(const char* title, const char* note = nullptr)
    {
        UI::SectionTitle(title, note, true);
    }
    void StatusText(const char* text, const ImVec4& color)
    {
        ImGui::TextColored(color, "%s", text);
    }
    const char* GlobalTypeName(int type)
    {
        switch (type)
        {
        case 1: return "Int";
        case 2: return "Bool";
        case 3: return "Enum";
        default: return "Float";
        }
    }
    std::string ByteText(long long bytes)
    {
        char buf[48] = {};
        if (bytes >= 1024 * 1024)
            std::snprintf(buf, sizeof(buf), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
        else if (bytes >= 1024)
            std::snprintf(buf, sizeof(buf), "%.1f KB", (double)bytes / 1024.0);
        else
            std::snprintf(buf, sizeof(buf), "%lld B", bytes);
        return buf;
    }
    std::string AgeText(double seconds)
    {
        if (seconds < 0.0)
            return "--";
        char buf[32] = {};
        if (seconds < 1.0)
            std::snprintf(buf, sizeof(buf), "%.0f ms", seconds * 1000.0);
        else
            std::snprintf(buf, sizeof(buf), "%.1f s", seconds);
        return buf;
    }
    // 按帧树形折叠展示信号字段的实时数值与可选数据耗时
    bool DrawSignalTable(const std::vector<proto::Frame>& frames,
        const std::map<std::string, double>& values,
        const std::string& prefix,
        const std::map<std::string, double>* ages = nullptr)
    {
        for (const auto& f : frames)
        {
            // 用 prefix 与帧名拼接作用域 ID，避免跨协议同名帧产生控件冲突
            ImGui::PushID((prefix + "/" + f.name).c_str());
            const bool open = ImGui::TreeNodeEx(f.name.c_str(),
                ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                "%s", f.name.c_str());
            if (open)
            {
                bool anyField = false;
                for (const auto& fld : f.fields)
                {
                    if (!IsVisibleField(fld))
                        continue;
                    anyField = true;
                    const std::string key = (prefix.empty() ? std::string() : prefix + ".")
                        + f.name + "." + fld.name;
                    const auto it = values.find(key);
                    ImGui::TextDisabled("%s", fld.name.c_str());
                    ImGui::SameLine(ImGui::GetContentRegionMax().x - 110.0f);
                    if (it == values.end())
                        ImGui::TextDisabled("--");
                    else
                        ImGui::Text("%.3f", it->second);
                    // 提供 ages 映射时右对齐绘制字段耗时，超过 1 秒切换危险色高亮
                    if (ages)
                    {
                        ImGui::SameLine(ImGui::GetContentRegionMax().x - 48.0f);
                        const auto ai = ages->find(key);
                        const double age = ai == ages->end() ? -1.0 : ai->second;
                        ImGui::TextColored(age > 1.0 ? UI::Color::DangerV4() : UI::Color::TextMutedV4(),
                            "%s", AgeText(age).c_str());
                    }
                }
                if (!anyField)
                    ImGui::TextDisabled("%s", TR("(no runtime fields)"));
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        return true;
    }
}

// ----------------------------------------------------------------------------
// 面板主渲染与急停弹窗
// ----------------------------------------------------------------------------
// 处理文档热重载与目录变更，按序绘制各运行时子区及急停确认弹窗
void RuntimePanel::DrawContent()
{
    TickDocumentReloads();
    if (m_Watcher && m_Watcher->ConsumeChange() && m_OnReloadRequest)
        m_OnReloadRequest();
    if (!m_Loaded)
    {
        ImGui::TextDisabled("%s", TR("No project open (or active link incomplete)"));
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 6.0f));
    DrawWritableControls();
    DrawDiagnostics();
    DrawEvents();
    DrawConnections();
    DrawStreams();
    DrawSendControl();
    DrawSensor();
    DrawGraphVariables();
    DrawInputs();
    DrawResources();
    ImGui::PopStyleVar();
    // 消费急停确认标志并在同帧调用 OpenPopup，满足 ImGui 模态弹窗机制
    if (m_EStopConfirm)
    {
        ImGui::OpenPopup(TR("Emergency Stop"));
        m_EStopConfirm = false;
    }
    if (ImGui::BeginPopupModal(TR("Emergency Stop"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted(TR("Stop all links immediately?"));
        ImGui::Spacing();
        if (ImGui::Button(TR("Stop All"), ImVec2(110.0f, 0.0f)))
        {
            for (const auto& p : m_Pipelines)
                drive::StopNamed(p.name);
            if (m_RobotState)
                m_RobotState->UnlinkAll();
            AddEvent(TR("Emergency Stop"), 2);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"), ImVec2(110.0f, 0.0f)))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
int RuntimePanel::SendFreqHz() const
{
    return m_Bundle.sendFreqHz > 0 ? m_Bundle.sendFreqHz : 100;
}
// 追加带时间戳的运行时事件至限长队列，并同步推送至 NotificationBus
void RuntimePanel::AddEvent(const std::string& text, int severity)
{
    UiEvent e;
    e.time = ImGui::GetTime();
    e.severity = severity;
    e.text = text;
    m_Events.push_back(std::move(e));
    // 事件缓存上限为 64 条，超出时移除队列头部最旧记录
    if (m_Events.size() > 64)
        m_Events.erase(m_Events.begin());
    NotificationBus::Get().Post(
        severity >= 2 ? NotificationBus::Level::Error :
        severity == 1 ? NotificationBus::Level::Warning : NotificationBus::Level::Info,
        text);
}

// ----------------------------------------------------------------------------
// 各功能子区块渲染
// ----------------------------------------------------------------------------
// 按严重级别着色并倒序渲染最近最多 13 条运行时事件
void RuntimePanel::DrawEvents()
{
    SectionTitle(TR("EVENTS"), std::to_string(m_Events.size()).c_str());
    if (m_Events.empty())
    {
        ImGui::TextDisabled("%s", TR("No runtime events yet."));
        return;
    }
    ImGui::BeginChild("##events", ImVec2(0.0f, 104.0f), true);
    const double now = ImGui::GetTime();
    const int begin = (int)m_Events.size() - 1;
    const int end = std::max(0, begin - 12);
    for (int i = begin; i >= end; --i)
    {
        const UiEvent& e = m_Events[(size_t)i];
        const ImVec4 col = e.severity >= 2 ? UI::Color::DangerV4()
            : e.severity == 1 ? UI::Color::WarningV4() : UI::Color::TextMutedV4();
        ImGui::TextColored(col, "%s  %s", AgeText(now - e.time).c_str(), e.text.c_str());
    }
    ImGui::EndChild();
}

// 渲染诊断数量与详情列表，无异常时显示绿色正常状态提示
void RuntimePanel::DrawDiagnostics()
{
    char note[48] = {};
    std::snprintf(note, sizeof(note), "%d", (int)m_Diagnostics.size());
    SectionTitle(TR("DIAGNOSTICS"), note);
    if (m_Diagnostics.empty())
    {
        ImGui::TextColored(UI::Color::SuccessV4(), "%s", TR("No issues detected."));
        return;
    }
    ImGui::BeginChild("##diagnostics", ImVec2(0.0f, 108.0f), true);
    for (const auto& d : m_Diagnostics)
        ImGui::TextWrapped("%s", d.c_str());
    ImGui::EndChild();
}

// 渲染协议可写字段及 Host Profile 动作控件，并经 ChannelHub 写入
void RuntimePanel::DrawWritableControls()
{
    const std::string sys = SystemRoot(m_Bundle);
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    const auto values = hub.WritableValues();
    SectionTitle(TR("WRITABLE"));
    // 跨帧缓存本地编辑值，避免 ChannelHub 实时读数覆盖用户输入
    static std::map<std::string, double> s_Edit;
    auto row = [&](const std::string& ns, const proto::Frame& frame, const proto::FieldRow& field)
        {
            const std::string id = sys + "/protocol/" + ns + "/" + frame.name + "/" + field.name;
            const auto it = values.find(id);
            const double cur = it == values.end() ? field.defaultValue : it->second;
            double& w = s_Edit[id];
            ImGui::PushID(id.c_str());
            ImGui::TextDisabled("%s", field.name.c_str());
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 190.0f);
            ImGui::TextColored(UI::Color::InfoV4(), "%s", ValueText(field, cur).c_str());
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 120.0f);
            if (!field.enums.empty())
            {
                std::vector<const char*> names;
                int current = 0;
                for (size_t i = 0; i < field.enums.size(); ++i)
                {
                    names.push_back(field.enums[i].label.c_str());
                    if ((double)field.enums[i].value == w) current = (int)i;
                }
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::Combo("##we", &current, names.data(), (int)names.size()))
                    w = (double)field.enums[(size_t)current].value;
            }
            else if (field.scalar == proto::ScalarType::Bool)
            {
                bool b = w != 0.0;
                if (ImGui::Checkbox("##wb", &b))
                    w = b ? 1.0 : 0.0;
            }
            else
            {
                float v = (float)w;
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::InputFloat("##w", &v, 0.0f, 0.0f, "%.2f"))
                    w = (double)v;
                if (field.hasRange)
                    w = std::max(field.rangeMin, std::min(field.rangeMax, w));
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Write")))
            {
                std::string err;
                // Bool 字段按单字节布尔写入 ChannelHub，其余数值统一转为 F64 下发
                if (field.scalar == proto::ScalarType::Bool)
                {
                    const uint8_t b = w != 0.0 ? 1 : 0;
                    if (!hub.Write(id, channels::Type::Bool, &b, 1, &err))
                        AddEvent(TR("Writable write failed: ") + id, 2);
                }
                else
                {
                    const double dv = w;
                    if (!hub.Write(id, channels::Type::F64, &dv, (uint32_t)sizeof(double), &err))
                        AddEvent(TR("Writable write failed: ") + id, 2);
                }
            }
            ImGui::PopID();
        };
    bool any = false;
    for (const auto& p : m_Pipelines)
    {
        auto drawProto = [&](const std::string& ns, const std::vector<proto::Frame>& frames)
            {
                if (ns.empty()) return;
                ImGui::TextDisabled("%s", ns.c_str());
                for (const auto& frame : frames)
                {
                    bool has = false;
                    for (const auto& f : frame.fields)
                        if (f.source == proto::FieldSource::Writable) { has = true; break; }
                    if (!has) continue;
                    if (ImGui::TreeNodeEx((ns + "/" + frame.name).c_str(),
                        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                        "%s", frame.name.c_str()))
                    {
                        for (const auto& f : frame.fields)
                            if (f.source == proto::FieldSource::Writable)
                            {
                                any = true;
                                row(ns, frame, f);
                            }
                        ImGui::TreePop();
                    }
                }
            };
        // 优先渲染多协议列表中的可写字段，为空时回退至单协议配置
        if (!p.protocols.empty())
            for (const auto& pb : p.protocols)
                drawProto(!pb.key.empty() ? pb.key : p.protocolKey, pb.frames);
        else
            drawProto(p.protocolKey, p.frames);
        for (const auto& pb : p.protocols)
        {
            // 跳过 raw 原始协议与空路径项，仅提取已绑定的 Host Profile 动作
            if (pb.type.empty() || pb.type == "raw" || pb.sourcePath.empty())
                continue;
            auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
            if (!binding)
                continue;
            const std::string ns = pb.key.empty() ? p.protocolKey : pb.key;
            const auto actions = binding->actions;
            if (actions.empty())
                continue;
            ImGui::TextDisabled(TR("%s  ·  Host Profile"), ns.c_str());
            for (const auto& action : actions)
            {
                const std::string id = sys + "/protocol/" + ns + "/" +
                    ProtocolChannelPath(action.id);
                // Host Profile 动作首次渲染时以 defaultValue 初始化本地编辑缓存
                auto editIt = s_Edit.find(id);
                if (editIt == s_Edit.end())
                    editIt = s_Edit.emplace(id, action.defaultValue).first;
                double& w = editIt->second;
                ImGui::PushID(id.c_str());
                ImGui::TextDisabled("%s", action.name.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", action.description.c_str());
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 190.0f);
                const auto curIt = values.find(id);
                ImGui::TextColored(UI::Color::InfoV4(), "%.3f",
                    curIt == values.end() ? action.defaultValue : curIt->second);
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 120.0f);
                float v = static_cast<float>(w);
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::InputFloat("##typed_w", &v, 0.0f, 0.0f, "%.2f"))
                    w = static_cast<double>(v);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Write")))
                {
                    const double dv = w;
                    std::string err;
                    if (!hub.Write(id, channels::Type::F64, &dv, sizeof(dv), &err))
                        AddEvent(TR("Writable write failed: ") + id, 2);
                }
                ImGui::PopID();
                any = true;
            }
        }
    }
    if (!any)
        ImGui::TextDisabled("%s", TR("(none)"));
}

// ----------------------------------------------------------------------------
// 通信链路与视频流监控
// ----------------------------------------------------------------------------
// 渲染工程通信链路列表、启停控制及选中链路的实时统计与协议端口指标
void RuntimePanel::DrawConnections()
{
    SectionTitle(TR("CONNECTIONS"));
    ImGui::TextDisabled("%s: %s   %s: %s", TR("Workspace"), m_ProjectName.c_str(),
        TR("Graph"), m_GraphName.c_str());
    ImGui::TextDisabled("%s: %s", TR("Project"), m_ProjectPath.c_str());
    {
        const VideoRuntime* vr = VideoRuntime::Active();
        ImGui::TextDisabled("%s: %s", TR("Video running"),
            (vr && vr->IsRunning()) ? TR("Yes") : TR("No"));
    }
    if (m_RobotState)
    {
        ImGui::TextDisabled("%s: %s   %s: %d",
            TR("Linked"), m_RobotState->IsLinked() ? TR("Yes") : TR("No"),
            TR("Connections"), m_RobotState->GetConnectionCount());
    }
    if (m_Pipelines.empty())
    {
        ImGui::TextDisabled("%s", TR("No communication links in this project."));
        return;
    }
    for (const auto& p : m_Pipelines)
    {
        const int state = (int)drive::GetLinkStateNamed(p.name);
        auto it = m_LastLinkStates.find(p.name);
        if (it == m_LastLinkStates.end())
            m_LastLinkStates[p.name] = state;
        else if (it->second != state)
        {
            AddEvent(std::string("link ") + p.name + ": " + LinkStateText((drive::LinkState)state),
                state == (int)drive::LinkState::Failed ? 2 : 0);
            it->second = state;
        }
        const long long errs = drive::GetStatsNamed(p.name).errors;
        auto ei = m_LastLinkErrors.find(p.name);
        if (ei == m_LastLinkErrors.end())
            m_LastLinkErrors[p.name] = errs;
        else if (errs > ei->second)
        {
            AddEvent(std::string("link ") + p.name + ": +" + std::to_string(errs - ei->second) + " errors", 1);
            ei->second = errs;
        }
        // 错误计数小于上次记录时同步回退基准值，避免计数清零后误报增量
        else if (errs < ei->second)
            ei->second = errs;
    }
    if (ImGui::Button(TR("Connect All")))
    {
        RefreshProjectBundles();
        for (auto& p : m_Pipelines)
        {
            if (!HasEndpoint(p) || drive::IsRunningNamed(p.name))
                continue;
            const std::string ep = (p.transport == "serial")
                ? p.comPort : (p.host + ":" + std::to_string(p.remotePort));
            if (drive::StartNamed(p.name, p, ep))
                drive::SetEvalPolicyNamed(p.name, (drive::EvalPolicy)m_PendingEvalPolicy);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(TR("Disconnect All")))
    {
        for (const auto& p : m_Pipelines)
            drive::StopNamed(p.name);
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, UI::Color::DangerV4());
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, UI::Color::DangerV4());
    if (ImGui::Button(TR("Emergency Stop")))
        m_EStopConfirm = true;
    ImGui::PopStyleColor(2);
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##links", 5, flags))
    {
        ImGui::TableSetupColumn(TR("Link"), ImGuiTableColumnFlags_WidthStretch, 1.7f);
        ImGui::TableSetupColumn(TR("Transport"), ImGuiTableColumnFlags_WidthFixed, 58.0f);
        ImGui::TableSetupColumn(TR("State"), ImGuiTableColumnFlags_WidthFixed, 78.0f);
        ImGui::TableSetupColumn(TR("Counters"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 64.0f);
        ImGui::TableHeadersRow();
        const std::string current = CurPipeline();
        for (auto& p : m_Pipelines)
        {
            ImGui::PushID(p.name.c_str());
            const drive::LinkState st = drive::GetLinkStateNamed(p.name);
            const bool preview = drive::IsPreviewNamed(p.name);
            // 将连接中、已连接与关闭中均视为活跃态以显示 Stop 按钮防止重复启动
            const bool active = drive::IsRunningNamed(p.name)
                || st == drive::LinkState::Connecting || st == drive::LinkState::Connected
                || st == drive::LinkState::Closing;
            const std::string ep = (p.transport == "serial")
                ? p.comPort : (p.host + ":" + std::to_string(p.remotePort));
            const drive::Stats stats = drive::GetStatsNamed(p.name);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(p.name.c_str(), p.name == current))
                m_CurrentPipeline = p.name;
            ImGui::TextDisabled("%s", ep.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(TransportLabel(p.transport));
            ImGui::TableSetColumnIndex(2);
            if (preview)
                StatusText("PREVIEW", UI::Color::WarningV4());
            else
                StatusText(LinkStateText(st), LinkStateColor(st));
            ImGui::TableSetColumnIndex(3);
            ImGui::TextDisabled("TX %lld  RX %lld  ERR %lld  %dHz",
                stats.frames, stats.recv, stats.errors, p.sendFreqHz);
            ImGui::TextDisabled("TX/s %.1f  RX/s %.1f  ERR %.2f%%  EVAL/s %.1f  TX %.1fKB/s  RX %.1fKB/s",
                stats.txRate, stats.rxRate, stats.errorRate, stats.evalRate,
                stats.txKbps, stats.rxKbps);
            ImGui::TableSetColumnIndex(4);
            if (active)
            {
                if (ImGui::SmallButton(TR("Stop")))
                    drive::StopNamed(p.name);
            }
            else
            {
                if (ImGui::SmallButton(TR("Start")))
                {
                    if (!HasEndpoint(p))
                        WL_WARN_TAG("RUNTIME", "没有连接目标: {}", p.name);
                    else if (drive::StartNamed(p.name, p, ep))
                        drive::SetEvalPolicyNamed(p.name, (drive::EvalPolicy)m_PendingEvalPolicy);
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    const std::string cur = CurPipeline();
    if (cur.empty())
        return;
    SectionTitle(TR("LINK STATISTICS"));
    const drive::Stats st = drive::GetStatsNamed(cur);
    if (ImGui::BeginTable("##linkStats", 4, flags))
    {
        ImGui::TableSetupColumn(TR("Frames"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Received"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Errors"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Last size"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0); ImGui::Text("%lld", st.frames);
        ImGui::TableSetColumnIndex(1); ImGui::Text("%lld", st.recv);
        ImGui::TableSetColumnIndex(2);
        if (st.errors > 0) ImGui::TextColored(UI::Color::DangerV4(), "%lld", st.errors);
        else ImGui::TextUnformatted("0");
        ImGui::TableSetColumnIndex(3); ImGui::Text("%d B", st.lastSize);
        ImGui::EndTable();
    }
    ImGui::TextDisabled("TX %s  ·  RX %s", ByteText(st.txBytes).c_str(), ByteText(st.rxBytes).c_str());
    ImGui::TextDisabled(TR("Last TX %s  ·  Last RX %s"),
        AgeText(st.lastTxAge).c_str(), AgeText(st.lastRxAge).c_str());
    if (st.responseMs >= 0.0)
        ImGui::TextDisabled(TR("Response (approx) %.1f ms  ·  Jitter %.1f ms"),
            st.responseMs, st.jitterMs >= 0.0 ? st.jitterMs : 0.0);
    else
        ImGui::TextDisabled("%s", TR("Response (approx) --  ·  Jitter --"));
    if (!st.lastError.empty())
        ImGui::TextColored(UI::Color::DangerV4(), "%s", st.lastError.c_str());
    ImGui::TextDisabled(TR("evals %lld  ·  skipped %lld%s"),
        drive::GetEvalCountNamed(cur), drive::GetSkipCountNamed(cur),
        drive::TickRequiredNamed(cur) ? TR("  ·  tick required") : "");
    const bool running = drive::IsRunningNamed(cur);
    // 未运行时暂存待生效的求值策略并于后续链路启动时自动下发
    int pol = running ? (int)drive::GetEvalPolicyNamed(cur) : m_PendingEvalPolicy;
    if (pol < 0 || pol > 2) pol = 0;
    const char* policies[] = { TR("On change"), TR("Every frame"), TR("Manual") };
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::Combo("##evalPolicy", &pol, policies, IM_ARRAYSIZE(policies)))
    {
        m_PendingEvalPolicy = pol;
        if (running)
            drive::SetEvalPolicyNamed(cur, (drive::EvalPolicy)pol);
    }
    if (ImGui::SmallButton(TR("Reset metrics")))
    {
        drive::ResetStatsNamed(cur);
    }
    const std::vector<drive::PortStats> ports = drive::GetPortStatsNamed(cur);
    if (!ports.empty())
    {
        SectionTitle(TR("PROTOCOL PORTS"));
        if (ImGui::BeginTable("##portStats", 4, flags))
        {
            ImGui::TableSetupColumn(TR("Protocol"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
            ImGui::TableSetupColumn("TX", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableSetupColumn("RX", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableSetupColumn("ERR", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableHeadersRow();
            for (const auto& ps : ports)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(ps.name.c_str());
                ImGui::TableSetColumnIndex(1); ImGui::Text("%lld", ps.frames);
                ImGui::TableSetColumnIndex(2); ImGui::Text("%lld", ps.recv);
                ImGui::TableSetColumnIndex(3);
                if (ps.errors > 0) ImGui::TextColored(UI::Color::DangerV4(), "%lld", ps.errors);
                else ImGui::TextUnformatted("0");
            }
            ImGui::EndTable();
        }
    }
}
// 绘制项目配置的实时视频流列表及各路流的传输协议、连接状态、分辨率与启停控制
void RuntimePanel::DrawStreams()
{
    const int streamCount = m_LiveStreamMgr ? m_LiveStreamMgr->GetItemCount() : 0;
    SectionTitle(TR("STREAM CONNECTIONS"), std::to_string(streamCount).c_str());
    if (!m_LiveStreamMgr || m_LiveStreamMgr->GetItemCount() <= 0)
    {
        ImGui::TextDisabled("%s", TR("No streams configured in this project."));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("##streams", 5, flags))
        return;
    ImGui::TableSetupColumn(TR("Stream"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
    ImGui::TableSetupColumn(TR("Transport"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
    ImGui::TableSetupColumn(TR("State"), ImGuiTableColumnFlags_WidthFixed, 78.0f);
    ImGui::TableSetupColumn(TR("Video"), ImGuiTableColumnFlags_WidthFixed, 94.0f);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 58.0f);
    ImGui::TableHeadersRow();
    for (int i = 0; i < m_LiveStreamMgr->GetItemCount(); ++i)
    {
        LiveStream* s = m_LiveStreamMgr->GetDeviceByIndex(i);
        if (!s)
            continue;
        ImGui::PushID(i);
        const StreamState st = s->State();
        // 结合连接状态与 isStreaming 原子加载判定活跃态以切换启停按钮
        const bool active = st == StreamState::Connecting || st == StreamState::Connected
            || st == StreamState::Closing || s->isStreaming.load();
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(s->name);
        ImGui::TextDisabled("%s", s->GetUrl().c_str());
        if (st == StreamState::Failed)
        {
            const std::string err = s->GetLastErrorMsg();
            if (!err.empty())
                ImGui::TextColored(UI::Color::DangerV4(), "%s", err.c_str());
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(s->GetTransportName().c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextColored(StreamStateColor(st), "%s", StreamStateText(st));
        if (st == StreamState::Connecting && s->GetConnectTotal() > 0)
            ImGui::TextDisabled("%d/%d", s->GetConnectAttempt(), s->GetConnectTotal());
        ImGui::TableSetColumnIndex(3);
        if (s->IsReady())
            ImGui::Text("%dx%d @ %d", s->GetWidth(), s->GetHeight(), s->GetFPS());
        else
            ImGui::TextDisabled("--");
        ImGui::TableSetColumnIndex(4);
        if (active)
        {
            if (ImGui::SmallButton(TR("Stop")))
                s->StopAutoReconnect();
        }
        else
        {
            if (ImGui::SmallButton(TR("Start")))
                // 流未显式配置重试次数时默认回退为 2 次重试且间隔 800ms
                s->TryOpen(s->retry > 0 ? s->retry : 2, 800);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// ----------------------------------------------------------------------------
// 收发帧与遥测监控
// ----------------------------------------------------------------------------
// 汇总各协议发送帧与动作通道最新值，支持帧级启用开关切换及字段十六进制预览
void RuntimePanel::DrawSendControl()
{
    size_t sendCount = 0;
    for (const auto& p : m_Pipelines)
    {
        if (!p.protocols.empty())
            for (const auto& pb : p.protocols)
            {
                sendCount += pb.frames.size();
                if (pb.type != "raw" && !pb.sourcePath.empty())
                {
                    auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
                    if (binding)
                        sendCount += binding->actions.size();
                }
            }
        else sendCount += p.frames.size();
    }
    if (sendCount == 0) sendCount = m_Bundle.frames.size();
    SectionTitle(TR("SEND FRAMES"), std::to_string(sendCount).c_str());
    if (m_Bundle.protocols.empty() && m_Bundle.frames.empty())
    {
        ImGui::TextDisabled("%s", TR("No send frames configured."));
        return;
    }
    std::map<std::string, double> outs;
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        // 从 ChannelHub 快照按 F64、I64 或字节布尔顺序解码为双精度浮点展示
        auto readLatest = [&](const std::string& id, double& v) {
            channels::Snapshot s;
            if (!hub.Latest(id, s)) return false;
            if (s.type == channels::Type::F64 && s.data.size() >= sizeof(double))
                std::memcpy(&v, s.data.data(), sizeof(double));
            else if (s.type == channels::Type::I64 && s.data.size() >= sizeof(int64_t))
            {
                int64_t i = 0; std::memcpy(&i, s.data.data(), sizeof(int64_t)); v = (double)i;
            }
            else if (!s.data.empty()) v = s.data[0] ? 1.0 : 0.0;
            else return false;
            return true;
        };
        for (const auto& p : m_Pipelines)
        {
            if (!p.protocols.empty())
            {
                for (const auto& pb : p.protocols)
                {
                    const std::string ns = pb.key.empty() ? p.protocolKey : pb.key;
                    for (const auto& frame : pb.frames)
                        for (const auto& field : frame.fields)
                        {
                            double v = 0.0;
                            if (readLatest(SystemRoot(m_Bundle) + "/protocol/" + ns + "/" + frame.name + "/" + field.name, v))
                                outs[ns + "." + frame.name + "." + field.name] = v;
                        }
                }
            }
            else
            {
                for (const auto& frame : p.frames)
                    for (const auto& field : frame.fields)
                    {
                        double v = 0.0;
                        if (readLatest(SystemRoot(m_Bundle) + "/protocol/" + p.protocolKey + "/" + frame.name + "/" + field.name, v))
                            outs[p.protocolKey + "." + frame.name + "." + field.name] = v;
                    }
            }
        }
    }
    auto drawFrame = [&](const std::string& ns, proto::Frame& f, int& enFlag)
        {
            ImGui::PushID((ns + "/" + f.name).c_str());
            bool en = enFlag != 0;
            // 修改帧启用状态后触发 RestartIfRunning 使发送调度配置即时生效
            if (ImGui::Checkbox("##en", &en))
            {
                enFlag = en ? 1 : 0;
                f.enabled = en;
                RestartIfRunning();
            }
            ImGui::SameLine();
            const std::string openKey = ns + "/" + f.name;
            const auto oit = m_FrameOpen.find(openKey);
            // 每帧以 ImGuiCond_Always 同步 m_FrameOpen 状态维持树节点展开记忆
            ImGui::SetNextItemOpen(oit != m_FrameOpen.end() && oit->second, ImGuiCond_Always);
            const bool open = ImGui::TreeNodeEx(f.name.c_str(),
                ImGuiTreeNodeFlags_SpanAvailWidth,
                "%s", f.name.c_str());
            m_FrameOpen[openKey] = open;
            ImGui::SameLine();
            ImGui::TextDisabled(TR("%dB  %dHz  %d fields"),
                proto::Model::FrameSize(f), SendFreqHz(), (int)f.fields.size());
            if (open)
            {
                const std::string frameId = SystemRoot(m_Bundle) + "/link/" +
                    (ns.empty() ? LinkKey(m_Bundle) : ns) + "/" + f.name + "/frame";
                channels::Snapshot fs;
                if (channels::ChannelHub::Get().Latest(frameId, fs) && !fs.data.empty())
                {
                    ImGui::TextDisabled("%s", TR("FULL FRAME"));
                    std::string hex;
                    hex.reserve(fs.data.size() * 3);
                    char b[4] = {};
                    for (uint8_t v : fs.data)
                    {
                        std::snprintf(b, sizeof(b), "%02X ", v);
                        hex += b;
                    }
                    ImGui::TextWrapped("%s", hex.c_str());
                }
                for (const auto& fld : f.fields)
                {
                    if (fld.source != proto::FieldSource::Writable)
                        continue;
                    const std::string key = (ns.empty() ? std::string() : ns + ".") + f.name + "." + fld.name;
                    ImGui::TextDisabled("%s", fld.name.c_str());
                    ImGui::SameLine(ImGui::GetContentRegionMax().x - 80.0f);
                    const auto it = outs.find(key);
                    if (it == outs.end())
                        ImGui::TextDisabled("--");
                    else
                        ImGui::TextUnformatted(ValueText(fld, it->second).c_str());
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        };
    if (!m_Bundle.protocols.empty())
    {
        if (m_FrameEnabledByProto.size() != m_Bundle.protocols.size())
            m_FrameEnabledByProto.resize(m_Bundle.protocols.size());
        for (size_t pi = 0; pi < m_Bundle.protocols.size(); ++pi)
        {
            project::ProtocolBound& pb = m_Bundle.protocols[pi];
            ImGui::PushID((int)pi);
            ImGui::TextDisabled("%s  ·  %s", pb.key.c_str(), TransportLabel(pb.transport));
            if (pb.type != "raw" && !pb.sourcePath.empty())
            {
                auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
                if (binding)
                {
                    const std::string base = SystemRoot(m_Bundle) + "/protocol/" +
                        pb.key + "/";
                    for (const auto& action : binding->actions)
                    {
                        const std::string channelId = base + ProtocolChannelPath(action.id);
                        channels::Snapshot snapshot;
                        const bool hasValue = channels::ChannelHub::Get().Latest(channelId, snapshot);
                        ImGui::PushID(action.id.c_str());
                        ImGui::TreeNodeEx(action.name.c_str(),
                            ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                            ImGuiTreeNodeFlags_SpanAvailWidth);
                        ImGui::SameLine();
                        ImGui::TextDisabled("%s  %s", action.description.c_str(),
                            hasValue ? TR("configured") : TR("waiting"));
                        ImGui::PopID();
                    }
                }
            }
            std::vector<int>& enabled = m_FrameEnabledByProto[pi];
            if (enabled.size() != pb.frames.size())
                enabled.assign(pb.frames.size(), 1);
            for (size_t i = 0; i < pb.frames.size(); ++i)
                drawFrame(pb.key, pb.frames[i], enabled[i]);
            ImGui::PopID();
        }
        return;
    }
    // 兼容单协议旧工程结构，按顶层 frames 列表独立维护帧启用状态
    if (m_FrameEnabled.size() != m_Bundle.frames.size())
        m_FrameEnabled.assign(m_Bundle.frames.size(), 1);
    for (size_t i = 0; i < m_Bundle.frames.size(); ++i)
    {
        int en = m_FrameEnabled[i];
        drawFrame(m_Bundle.protocolKey, m_Bundle.frames[i], en);
        m_FrameEnabled[i] = en;
    }
}
// 读取遥测通道与协议运行时绑定字段，按消息分组或回退信号表展示最新接收值与超时状态
void RuntimePanel::DrawSensor()
{
    const std::string cur = CurPipeline();
    const drive::Stats st = drive::GetStatsNamed(cur);
    char note[64] = {};
    std::snprintf(note, sizeof(note), "RX %lld", st.recv);
    SectionTitle(TR("TELEMETRY"), note);
    ImGui::TextDisabled("%s", TR("Age > 1.0 s is stale."));
    std::map<std::string, double> rx;
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        const std::string sys = SystemRoot(m_Bundle);
        for (const auto& pb : m_Bundle.protocols)
        {
            const std::string ns = pb.key.empty() ? m_Bundle.protocolKey : pb.key;
            for (const auto& frame : pb.rxFrames)
                for (const auto& field : frame.fields)
                {
                    channels::Snapshot s;
                    if (!hub.Latest(sys + "/protocol/" + ns + "/" + frame.name + "/" + field.name, s))
                        continue;
                    double v = 0.0;
                    if (s.type == channels::Type::F64 && s.data.size() >= sizeof(double))
                        std::memcpy(&v, s.data.data(), sizeof(double));
                    else if (s.type == channels::Type::I64 && s.data.size() >= sizeof(int64_t))
                    {
                        int64_t i = 0; std::memcpy(&i, s.data.data(), sizeof(int64_t)); v = (double)i;
                    }
                    else if (!s.data.empty()) v = s.data[0] ? 1.0 : 0.0;
                    rx[ns + "." + frame.name + "." + field.name] = v;
                }
        }
    }
    const std::map<std::string, double> ages = drive::GetReceivedAgesNamed(cur);
    bool any = false;
    if (!m_Bundle.protocols.empty())
    {
        for (const auto& pb : m_Bundle.protocols)
        {
            ImGui::TextDisabled("%s", pb.key.c_str());
            // 非 raw 协议且存在 sourcePath 时优先按消息分组渲染强类型字段
            if (pb.type != "raw" && !pb.sourcePath.empty())
            {
                auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
                if (!binding)
                    continue;
                const auto vals = protocol_runtime::Manager::Get().Values(pb.sourcePath);
                const auto texts = protocol_runtime::Manager::Get().TextValues(pb.sourcePath);
                std::map<std::string, std::vector<const protocol_runtime::Field*>> groups;
                for (const auto& field : binding->fields)
                {
                    const size_t dot = field.id.find('.');
                    const std::string group = dot == std::string::npos
                        ? field.message : field.id.substr(0, dot);
                    groups[group].push_back(&field);
                }
                for (const auto& group : groups)
                {
                    ImGui::PushID(group.first.c_str());
                    if (ImGui::TreeNodeEx(group.first.c_str(),
                        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
                    {
                        for (const protocol_runtime::Field* field : group.second)
                        {
                            ImGui::TextDisabled("%s", field->name.c_str());
                            ImGui::SameLine(ImGui::GetContentRegionMax().x - 110.0f);
                            if (field->valueType == RUI_VALUE_STRING)
                            {
                                const auto it = texts.find(field->id);
                                ImGui::TextUnformatted(it == texts.end() ? "--" : it->second.c_str());
                            }
                            else
                            {
                                const auto it = vals.find(field->id);
                                if (it == vals.end())
                                    ImGui::TextDisabled("--");
                                else if (field->valueType == RUI_VALUE_BOOL)
                                    ImGui::TextUnformatted(it->second != 0.0 ? TR("True") : TR("False"));
                                else
                                    ImGui::Text("%.3f", it->second);
                                if (it != vals.end() && !field->unit.empty())
                                {
                                    ImGui::SameLine();
                                    ImGui::TextDisabled("%s", field->unit.c_str());
                                }
                            }
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                any = true;
                continue;
            }
            // raw 协议或无源码绑定路径时回退至通用信号表并传入接收年龄映射
            DrawSignalTable(pb.rxFrames, rx, pb.key, &ages);
            any = true;
        }
    }
    else
    {
        DrawSignalTable(m_Bundle.rxFrames, rx, std::string(), &ages);
        any = true;
    }
    if (!any)
        ImGui::TextDisabled("%s", TR("No receive fields configured."));
}

// ----------------------------------------------------------------------------
// 图变量、输入与工程资源面板
// ----------------------------------------------------------------------------
// 拉取 ChannelHub 中可见逻辑图全局变量的最新快照并按布尔、枚举、整型或浮点格式化展示
void RuntimePanel::DrawGraphVariables()
{
    std::vector<drive::GlobalSnapshot> vars;
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        const std::string sys = SystemRoot(m_Bundle);
        for (const auto& gv : m_Bundle.globals)
        {
            if (!gv.visible)
                continue;
            drive::GlobalSnapshot s;
            s.name = gv.name;
            s.type = gv.type;
            s.value = gv.value;
            s.labels = gv.enumLabels;
            channels::Snapshot snap;
            // 优先用运行时通道最新快照覆盖工程初始默认值以反映实时图状态
            if (hub.Latest(sys + "/graph/" + gv.name, snap) && !snap.data.empty())
            {
                if (snap.type == channels::Type::F64 && snap.data.size() >= sizeof(double))
                    std::memcpy(&s.value, snap.data.data(), sizeof(double));
                else if (snap.type == channels::Type::I64 && snap.data.size() >= sizeof(int64_t))
                {
                    int64_t i = 0; std::memcpy(&i, snap.data.data(), sizeof(int64_t)); s.value = (double)i;
                }
                else
                    s.value = snap.data[0] ? 1.0 : 0.0;
            }
            vars.push_back(std::move(s));
        }
    }
    SectionTitle(TR("GRAPH VARIABLES"));
    if (vars.empty())
    {
        ImGui::TextDisabled("%s", TR("No visible graph variables."));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##globals", 3, flags))
    {
        ImGui::TableSetupColumn(TR("Variable"), ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupColumn(TR("Value"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableHeadersRow();
        for (const auto& gv : vars)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(gv.name.c_str());
            ImGui::TableSetColumnIndex(1);
            // 类型枚举 2 为布尔、3 为枚举索引越界回退数值、1 为整型、其余按浮点渲染
            if (gv.type == 2)
                ImGui::TextColored(gv.value >= 0.5f ? UI::Color::SuccessV4() : UI::Color::DangerV4(),
                    "%s", gv.value >= 0.5f ? "True" : "False");
            else if (gv.type == 3)
            {
                const int iv = (int)gv.value;
                if (iv >= 0 && (size_t)iv < gv.labels.size())
                    ImGui::TextUnformatted(gv.labels[(size_t)iv].c_str());
                else
                    ImGui::Text("%d", iv);
            }
            else if (gv.type == 1)
                ImGui::Text("%d", (int)gv.value);
            else
                ImGui::Text("%.3f", gv.value);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", GlobalTypeName(gv.type));
        }
        ImGui::EndTable();
    }
}
// 以只读表格展示工程配置的输入设备名称、来源索引、设备类型以及轴与按键数量
void RuntimePanel::DrawInputs()
{
    SectionTitle(TR("INPUT DEVICES"), std::to_string(m_Bundle.inputs.size()).c_str());
    if (m_Bundle.inputs.empty())
    {
        ImGui::TextDisabled("%s", TR("No input devices in this project."));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##inputs", 5, flags))
    {
        ImGui::TableSetupColumn(TR("Input"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 62.0f);
        ImGui::TableSetupColumn(TR("Device"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
        ImGui::TableSetupColumn(TR("Axes"), ImGuiTableColumnFlags_WidthFixed, 44.0f);
        ImGui::TableSetupColumn(TR("Buttons"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableHeadersRow();
        for (const auto& ib : m_Bundle.inputs)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(ib.name.c_str());
            if (!ib.source.kind.empty())
                ImGui::TextDisabled("%s #%d", ib.source.kind.c_str(), ib.source.index);
            ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("%s", ib.inputType.c_str());
            ImGui::TableSetColumnIndex(2); ImGui::TextDisabled("%s", ib.device.c_str());
            ImGui::TableSetColumnIndex(3); ImGui::Text("%d", (int)ib.axes.size());
            ImGui::TableSetColumnIndex(4); ImGui::Text("%d", (int)ib.buttons.size());
        }
        ImGui::EndTable();
    }
}
// 校验工程同级目录下逻辑图、视频、协议及流配置等关联文件的存在状态并渲染资源清单
void RuntimePanel::DrawResources()
{
    SectionTitle(TR("WORKSPACE RESOURCES"));
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##resources", 3, flags))
    {
        ImGui::TableSetupColumn(TR("Kind"), ImGuiTableColumnFlags_WidthFixed, 72.0f);
        ImGui::TableSetupColumn(TR("File"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Status"), ImGuiTableColumnFlags_WidthFixed, 62.0f);
        // 通过 u8path 解析 UTF-8 工程路径并在其父目录下检查相对资源文件是否存在
        const std::filesystem::path dir = std::filesystem::u8path(m_ProjectPath).parent_path();
        auto row = [&](const char* kind, const std::string& file) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextDisabled("%s", kind);
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(file.empty() ? "-" : file.c_str());
            ImGui::TableSetColumnIndex(2);
            // 使用带 error_code 重载的 exists 避免无效路径或权限异常中断 UI 渲染
            std::error_code ec;
            const bool ok = !file.empty() && std::filesystem::exists(dir / std::filesystem::u8path(file), ec);
            ImGui::TextColored(ok ? UI::Color::SuccessV4() : UI::Color::DangerV4(),
                "%s", ok ? TR("OK") : TR("Missing"));
            };
        row(TR("Logic"), m_Bundle.graphFile);
        row(TR("Video"), m_VideoFile);
        for (const auto& pb : m_Bundle.protocols)
        {
            row(TR("Protocol"), pb.file);
        }
        for (const auto& s : m_Streams)
            row(TR("Stream"), s.streamFile);
        ImGui::EndTable();
    }
}
