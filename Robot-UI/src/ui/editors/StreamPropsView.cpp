// ============================================================================
// File   : Robot-UI/src/ui/editors/StreamPropsView.cpp
// Module : UI / Editors
// Brief  : 实现实时视频流编辑器的预览头卡、连接配置及元素属性面板渲染
// Details:
//   - 实现 LiveStreamManager 视图绘制与 ConnectAll/DisconnectAll 批量控制
//   - 在 Live 模式下联动 VideoRuntime 渲染图预览纹理并上报 uitargets 区域
//   - 绘制源设置与元素属性表，在推流、连接或图占用时自动锁定只读状态
// ============================================================================
#include "model/StreamModel.h"
#include "runtime/bus/RuntimeMode.h"
#include "runtime/video/VideoRuntime.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"

#include <set>
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// 内部辅助函数
// ----------------------------------------------------------------------------
namespace
{
    // 按最大宽度截断文本并追加省略号以适配 UI 控件显示
    std::string ClipLabel(const std::string& text, float maxWidth)
    {
        if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth)
            return text;
        const std::string dots = "...";
        std::string out = text;
        while (!out.empty() && ImGui::CalcTextSize((out + dots).c_str()).x > maxWidth)
            out.pop_back();
        return out + dots;
    }
    // 检查指定视频流是否正被当前运行中的 VideoRuntime 图占用
    bool StreamUsedByRunningGraph(const LiveStream& stream)
    {
        VideoRuntime* rt = VideoRuntime::Active();
        if (!rt || !rt->IsRunning())
            return false;
        for (const auto& name : rt->StreamNames())
            if (name == stream.name)
                return true;
        return false;
    }
}

// ----------------------------------------------------------------------------
// 流管理主视图与连接卡片
// ----------------------------------------------------------------------------
// 绘制流管理器的左右分栏编辑视图并更新界面引导定位矩形
void LiveStreamManager::DrawContent() {
    auto* sel = GetSelectedDevice();
    if (!sel) { ImGui::TextDisabled(TR("No item selected.")); return; }
    sel->Update();

    const float availW = ImGui::GetContentRegionAvail().x;
    const float leftW = std::clamp(availW * 0.55f, 380.0f, 900.0f);
    ImGui::BeginChild("##streamleft", ImVec2(leftW, 0), false);
    DrawStreamHeaderCard(*sel);
    ImGui::Dummy(ImVec2(0, 6));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    const ImVec2 cfgMin = ImGui::GetCursorScreenPos();
    DrawStreamConfigPanel(*sel);
    uitargets::Set("stream.conn", cfgMin,
        ImVec2(cfgMin.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    ImGui::PopStyleVar();
    ImGui::EndChild();

    ImGui::SameLine(0, 16);
    ImGui::BeginChild("##streamright", ImVec2(0, 0), false);
    {
        const ImVec2 rp = ImGui::GetWindowPos();
        const ImVec2 rs = ImGui::GetWindowSize();
        uitargets::Set("stream.props", rp, ImVec2(rp.x + rs.x, rp.y + rs.y));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    DrawAllProperties(*sel);
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
// 绘制顶部视频流预览卡片及实时运行状态指示栏
void LiveStreamManager::DrawStreamHeaderCard(LiveStream& stream)
{
    const ImVec4 winBg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const ImVec4 menuBg = ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg);
    const ImVec4 cardBg(
        winBg.x * 0.55f + menuBg.x * 0.45f,
        winBg.y * 0.55f + menuBg.y * 0.45f,
        winBg.z * 0.55f + menuBg.z * 0.45f,
        1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));

    const float cardW = ImGui::GetContentRegionAvail().x;
    const float maxPreviewW = std::max(120.0f, cardW - 24.0f);
    float previewH = std::clamp(maxPreviewW * 9.0f / 16.0f, 110.0f, 360.0f);
    const float maxByHeight = std::max(110.0f, ImGui::GetContentRegionAvail().y - 270.0f);
    previewH = std::min(previewH, maxByHeight);
    float previewW = previewH * 16.0f / 9.0f;
    if (previewW > maxPreviewW)
    {
        previewW = maxPreviewW;
        previewH = previewW * 9.0f / 16.0f;
    }
    const float cardH = previewH + 48.0f;
    ImGui::BeginChild("##streamhdr", ImVec2(0, cardH), true, ImGuiWindowFlags_NoScrollbar);

    // Live 模式下优先从运行中的 VideoRuntime 获取处理后预览纹理
    const bool liveMode = RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Live;
    const bool usedByGraph = liveMode && StreamUsedByRunningGraph(stream);

    const float previewOffsetX = (ImGui::GetContentRegionAvail().x - previewW) * 0.5f;
    if (previewOffsetX > 0.0f)
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + previewOffsetX);

    void* graphTex = nullptr;
    int graphW = 0, graphH = 0;
    if (usedByGraph)
    {
        if (VideoRuntime* rt = VideoRuntime::Active())
        {
            rt->Update();
            graphTex = rt->PreviewTextureForStream(stream.name, &graphW, &graphH);
        }
    }

    const ImVec2 previewStart = ImGui::GetCursorPos();
    if (graphTex)
    {
        const float ar = (graphW > 0 && graphH > 0) ? (float)graphW / (float)graphH : 16.0f / 9.0f;
        float w = previewW, h = w / ar;
        if (h > previewH)
        {
            h = previewH;
            w = h * ar;
        }
        // 按纹理原始宽高比居中缩放并重置光标到底部避免后续文本错位
        ImGui::SetCursorPos(ImVec2(previewStart.x + (previewW - w) * 0.5f,
            previewStart.y + (previewH - h) * 0.5f));
        ImGui::Image((ImTextureID)graphTex, ImVec2(w, h));
        ImGui::SetCursorPos(ImVec2(previewStart.x, previewStart.y + previewH));
    }
    // 未接入运行图时回退渲染 LiveStream 自身的 Vulkan 描述符纹理
    else if (stream.IsReady() && stream.GetDescriptorSet())
    {
        ImGui::Image((ImTextureID)stream.GetDescriptorSet(), ImVec2(previewW, previewH));
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.09f, 0.10f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_Border));
        ImGui::BeginChild("##nopreview", ImVec2(previewW, previewH), true,
            ImGuiWindowFlags_NoScrollbar);
        const StreamState st = stream.State();
        const char* hint = usedByGraph ? TR("Waiting for video graph frame...")
            : st == StreamState::Connecting ? TR("Connecting...")
            : st == StreamState::Failed ? TR("Connection failed")
            : TR("No signal");
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        ImGui::SetCursorPos(ImVec2((previewW - ts.x) * 0.5f, (previewH - ts.y) * 0.5f));
        ImGui::TextColored(ImVec4(0.68f, 0.71f, 0.76f, 1.0f), "%s", hint);
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
    }

    ImGui::Dummy(ImVec2(0, 4));
    ImGui::TextUnformatted(stream.name);
    ImGui::SameLine(0, 12);

    const bool live = stream.isStreaming.load();
    const bool conn = stream.IsConnecting();
    const bool failed = (stream.State() == StreamState::Failed);
    const ImVec4 dot = (live || usedByGraph) ? ImVec4(0.35f, 0.90f, 0.45f, 1.0f)
        : conn ? ImVec4(1.00f, 0.72f, 0.25f, 1.0f)
        : failed ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f)
        : ImVec4(0.55f, 0.57f, 0.62f, 1.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddCircleFilled(ImVec2(p.x + 5, p.y + 8), 4.5f, ImGui::ColorConvertFloat4ToU32(dot));
    ImGui::Dummy(ImVec2(14, 0));
    ImGui::SameLine(0, 4);
    if (live)
        ImGui::TextColored(dot, "%s  %dx%d  %.1f fps", TR("Streaming"),
            stream.GetWidth(), stream.GetHeight(), (float)stream.GetFPS());
    else if (usedByGraph)
    {
        if (graphW > 0 && graphH > 0)
            ImGui::TextColored(dot, "%s  %dx%d", TR("Running (used by video graph)"), graphW, graphH);
        else
            ImGui::TextColored(dot, "%s", TR("Running (used by video graph)"));
    }
    else if (conn)
        ImGui::TextColored(dot, "%s  %d/%d", TR("Connecting"),
            stream.GetConnectAttempt(), stream.GetConnectTotal());
    else if (failed)
        ImGui::TextColored(dot, "%s", TR("Failed"));
    else
        ImGui::TextColored(dot, "%s", TR("Idle"));

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

// ----------------------------------------------------------------------------
// 批量连接控制
// ----------------------------------------------------------------------------
// 遍历所有已配置 URL 的流设备停止自动重连并重新发起连接
void LiveStreamManager::ConnectAll()
{
    for (auto& d : m_devices)
    {
        if (!d) continue;
        if (d->url[0] == 0) continue;
        d->StopAutoReconnect();
        d->TryOpen(d->retry);
    }
}
// 停止所有视频流设备的自动重连任务
void LiveStreamManager::DisconnectAll()
{
    for (auto& d : m_devices)
        if (d) d->StopAutoReconnect();
}

// ----------------------------------------------------------------------------
// 连接配置与 GStreamer 属性编辑
// ----------------------------------------------------------------------------
// 绘制流地址、传输协议、编码格式与解码器等连接参数表单
void LiveStreamManager::DrawSourceSettings(LiveStream& stream)
{
    const char* codecs[] = { "H264", "H265" };
    const char* transports[] = { "TCP", "UDP" };
    const char* decoders[] = { TR("Auto"), TR("Software"), "NVIDIA (NVDEC)", "Direct3D 11 (DXVA)", "Intel QSV" };
    const DecoderType decoderTypes[] = {
        DecoderType::AUTO_DECODER, DecoderType::SOFTWARE,
        DecoderType::NVIDIA_HW, DecoderType::D3D11_VA, DecoderType::INTEL_QSV };

    const bool usedByGraph = RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Live &&
        StreamUsedByRunningGraph(stream);
    // 流推流、连接中或被运行图占用时锁定参数编辑防止状态冲突
    const bool locked = stream.isStreaming.load() || stream.IsConnecting() || usedByGraph;
    if (usedByGraph)
        ImGui::TextDisabled("%s", TR("Read-only while running. Stop to edit."));
    else if (locked)
        ImGui::TextDisabled("%s", TR("Stop the stream to edit the source."));
    ImGui::BeginDisabled(locked);
    if (!ImGui::BeginTable("SourceForm", 2, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::EndDisabled();
        return;
    }
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, 92.0f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);

    auto row = [&](const char* label) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::TableNextColumn();
        };

    row(TR("URL"));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##url", stream.url, IM_ARRAYSIZE(stream.url));
    // 仅在输入框失焦确认后写入 URL 避免键入过程中触发变更
    if (ImGui::IsItemDeactivatedAfterEdit())
        stream.SetUrl(stream.url);

    row(TR("Transport"));
    int transport = (int)stream.protocol;
    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::Combo("##transport", &transport, transports, IM_ARRAYSIZE(transports)))
        stream.protocol = (TransportProto)transport;
    ImGui::SameLine(0, 14);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Codec"));
    ImGui::SameLine();
    // 下拉框展示时将 H265_PLUS 归并映射为 H265 选项
    int codec = stream.codec == CodecType::H265_PLUS ? (int)CodecType::H265 : (int)stream.codec;
    ImGui::SetNextItemWidth(80.0f);
    if (ImGui::Combo("##codec", &codec, codecs, IM_ARRAYSIZE(codecs)))
        stream.codec = (CodecType)codec;

    ImGui::SameLine(0, 14);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Decoder"));
    ImGui::SameLine();
    int decoder = 0;
    for (int i = 0; i < 5; ++i)
        if (decoderTypes[i] == stream.decoder) { decoder = i; break; }
    ImGui::SetNextItemWidth(130.0f);
    if (ImGui::BeginCombo("##decoder", decoders[decoder]))
    {
        for (int i = 0; i < 5; ++i)
        {
            // 检测硬件解码后端可用性并对不支持当前编码的选项置灰禁用
            const bool available = decoderTypes[i] == DecoderType::AUTO_DECODER ||
                IsDecoderAvailable(decoderTypes[i], stream.codec);
            if (ImGui::Selectable(decoders[i], decoder == i,
                available ? 0 : ImGuiSelectableFlags_Disabled))
                stream.decoder = decoderTypes[i];
        }
        ImGui::EndCombo();
    }

    row(TR("Latency"));
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputInt("##latency", &stream.latency, 0, 0);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("ms");
    ImGui::SameLine(0, 18);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Retry"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(50.0f);
    if (ImGui::InputInt("##retry", &stream.retry, 0, 0))
        stream.retry = std::clamp(stream.retry, 0, 20);

    ImGui::EndTable();

    ImGui::EndDisabled();
}

// 按 GStreamer 元素分组绘制可覆盖属性并在任意属性变更时返回真
bool DrawLiveStreamProperties(LiveStream& stream)
{
    bool changed = false;
    // 跨帧缓存输入字符串并以流名与属性键拼接作为唯一索引
    static std::map<std::string, std::vector<char>> bufs;
    // 过滤由连接面板或内部管线直接托管的属性防止用户手动覆盖
    static const std::set<std::string> controlled = {
        "rtspsrc.location", "rtspsrc.protocols", "rtspsrc.latency",
        "appsink.sync", "appsink.max-buffers", "appsink.drop" };
    const std::string codec = stream.GetCodecName();
    const std::vector<std::string> factories = {
        "rtspsrc",
        "rtp" + codec + "depay",
        codec + "parse",
        StreamDecoderFactory(stream, codec),
        "videoconvert",
        "appsink" };

    ImGui::TextDisabled("%s", TR("Element properties"));
    const bool usedByGraph = RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Live &&
        StreamUsedByRunningGraph(stream);
    const bool locked = stream.isStreaming.load() || stream.IsConnecting() || usedByGraph;
    if (usedByGraph)
        ImGui::TextDisabled("%s", TR("Read-only while running. Stop to edit."));
    else if (locked)
        ImGui::TextDisabled("%s", TR("Stop the stream to edit element properties."));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(10, 6));
    for (const auto& factory : factories)
    {
        const auto& rows = StreamElementProps(factory);
        if (rows.empty())
            continue;
        int groupOverrides = 0;
        for (const auto& row : rows)
            if (stream.props.count(factory + "." + row.name))
                ++groupOverrides;
        const std::string header = factory + " (" + std::to_string(groupOverrides) + ")";
        const ImGuiTreeNodeFlags flags =
            (groupOverrides > 0) ? ImGuiTreeNodeFlags_DefaultOpen : 0;
        if (!ImGui::CollapsingHeader(header.c_str(), flags))
            continue;

        ImGui::BeginDisabled(locked);
        std::vector<const StreamPropRow*> bools, rest;
        for (const auto& row : rows)
        {
            const std::string key = factory + "." + row.name;
            if (controlled.count(key))
                continue;
            if (row.type == G_TYPE_BOOLEAN)
                bools.push_back(&row);
            else
                rest.push_back(&row);
        }

        if (!bools.empty())
        {
            const std::string boolId = "##bool_" + factory;
            ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::GetStyleColorVec4(ImGuiCol_Text));
            if (ImGui::BeginTable(boolId.c_str(), 2,
                ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame))
            {
                for (size_t i = 0; i < bools.size(); ++i)
                {
                    const StreamPropRow& row = *bools[i];
                    const std::string key = factory + "." + row.name;
                    const auto ov = stream.props.find(key);
                    const std::string val = ov == stream.props.end() ? std::string() : ov->second;
                    const bool overridden = ov != stream.props.end();
                    if (i % 2 == 0)
                        ImGui::TableNextRow(0, 28.0f);
                    ImGui::TableNextColumn();
                    // 以完整属性键隔离 ImGui 控件 ID 避免不同元素同名属性冲突
                    ImGui::PushID(key.c_str());
                    bool cur = overridden ? (val == "true" || val == "1")
                        : (row.def == "true" || row.def == "1");
                    if (ImGui::Checkbox("##v", &cur))
                    {
                        stream.props[key] = cur ? "true" : "false";
                        changed = true;
                    }
                    ImGui::SameLine();
                    const std::string shown = ClipLabel(row.name, ImGui::GetContentRegionAvail().x - 6.0f);
                    ImGui::TextUnformatted(shown.c_str());
                    if (shown != row.name && ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", row.name.c_str());
                    if (overridden)
                    {
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.30f, 1.0f), "*");
                    }
                    if (ImGui::BeginPopupContextItem("##ctx"))
                    {
                        if (ImGui::MenuItem(TR("Reset to default")))
                        {
                            stream.props.erase(key);
                            changed = true;
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::PopStyleColor();
        }

        if (!rest.empty())
        {
            const std::string tableId = "##props_" + factory;
            if (ImGui::BeginTable(tableId.c_str(), 2,
                ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame))
            {
                int slot = 0;
                for (const StreamPropRow* pr : rest)
                {
                    const StreamPropRow& row = *pr;
                    const std::string key = factory + "." + row.name;
                    const auto ov = stream.props.find(key);
                    const std::string val = ov == stream.props.end() ? std::string() : ov->second;
                    const bool overridden = ov != stream.props.end();
                    const std::string bkey = std::string(stream.name) + "|" + key;
                    auto& buf = bufs[bkey];
                    if (buf.empty())
                    {
                        buf.assign(512, 0);
                        std::snprintf(buf.data(), buf.size(), "%s", val.c_str());
                    }

                    if (slot == 0)
                        ImGui::TableNextRow(0, 54.0f);
                    ImGui::TableNextColumn();
                    ImGui::PushID(key.c_str());

                    ImGui::TextDisabled("%s", row.name.c_str());
                    if (overridden)
                    {
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.30f, 1.0f), "*");
                    }
                    if (ImGui::BeginPopupContextItem("##propctx"))
                    {
                        if (ImGui::MenuItem(TR("Reset to default")))
                        {
                            stream.props.erase(key);
                            buf.assign(512, 0);
                            changed = true;
                        }
                        ImGui::EndPopup();
                    }

                    ImGui::SetNextItemWidth(-1.0f);
                    if (G_TYPE_IS_ENUM(row.type))
                    {
                        // 反射获取 GEnumClass 枚举定义并在绘制后立即释放类型引用
                        GEnumClass* ec = G_ENUM_CLASS(g_type_class_ref(row.type));
                        const std::string preview = overridden ? val : ("(" + std::string(TR("default")) + ") " + row.def);
                        if (ImGui::BeginCombo("##v", preview.c_str()))
                        {
                            if (ImGui::Selectable(("(" + std::string(TR("default")) + ")").c_str(), !overridden))
                            {
                                stream.props.erase(key);
                                buf.assign(512, 0);
                                changed = true;
                            }
                            for (int i = 0; i < (int)ec->n_values; ++i)
                            {
                                const GEnumValue& ev = ec->values[i];
                                const bool sel = overridden && val == ev.value_nick;
                                if (ImGui::Selectable(ev.value_nick, sel))
                                {
                                    stream.props[key] = ev.value_nick;
                                    buf.assign(512, 0);
                                    std::snprintf(buf.data(), buf.size(), "%s", ev.value_nick);
                                    changed = true;
                                }
                            }
                            ImGui::EndCombo();
                        }
                        g_type_class_unref(ec);
                    }
                    else
                    {
                        if (ImGui::InputTextWithHint("##v", row.def.empty() ? TR("(empty)") : row.def.c_str(),
                            buf.data(), buf.size()))
                        {
                            if (buf[0])
                                stream.props[key] = buf.data();
                            else
                                stream.props.erase(key);
                            changed = true;
                        }
                    }
                    ImGui::PopID();
                    slot = (slot + 1) % 2;
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndDisabled();
    }
    ImGui::PopStyleVar();
    return changed;
}
void LiveStreamManager::DrawAllProperties(LiveStream& stream)
{
    DrawLiveStreamProperties(stream);
}
// 绘制带固定高度卡片容器与主题混色背景的连接配置面板
void LiveStreamManager::DrawStreamConfigPanel(LiveStream& stream) {
    ImGui::TextDisabled("%s", TR("Connection"));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 6));
    const ImVec4 winBg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const ImVec4 menuBg = ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg);
    const ImVec4 cardBg(
        winBg.x * 0.55f + menuBg.x * 0.45f,
        winBg.y * 0.55f + menuBg.y * 0.45f,
        winBg.z * 0.55f + menuBg.z * 0.45f,
        1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
    if (ImGui::BeginChild("##conncard", ImVec2(0, 220), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        DrawSourceSettings(stream);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
