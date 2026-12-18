// ==========================================================================
// StreamPanel.cpp — 图传属性面板（LiveStreamManager 的 Draw* 实现）
// --------------------------------------------------------------------------
// 从 model/Stream.cpp 迁出：这里只做 ImGui 绘制，不碰 GStreamer 与序列化。
// ==========================================================================
#include "..\..\model\Stream.h"
#include "..\..\core\RuntimeManager.h"
#include "..\..\runtime\VideoRuntime.h"
#include "..\Style.h"

#include <set>
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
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
    // 联机运行时，视频图用的是它自己那份 LiveStream 副本；这里按名字判断
    // “当前正在跑的视频图是否引用了这条流”，编辑器据此显示运行状态/决定只读。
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
void LiveStreamManager::DrawContent() {
    auto* sel = GetSelectedDevice();
    if (!sel) { ImGui::TextDisabled(TR("No item selected.")); return; }
    // 预览面板必须自己驱动帧上传/FPS；MonitorWall 的 Update 不会覆盖这里。
    sel->Update();

    // 左右分栏：左侧预览 + 连接配置固定，右侧属性独立滚动
    const float availW = ImGui::GetContentRegionAvail().x;
    const float leftW = std::clamp(availW * 0.55f, 380.0f, 900.0f);
    ImGui::BeginChild("##streamleft", ImVec2(leftW, 0), false);
    DrawStreamHeaderCard(*sel);
    ImGui::Dummy(ImVec2(0, 6));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    DrawStreamConfigPanel(*sel);
    ImGui::PopStyleVar();
    ImGui::EndChild();

    ImGui::SameLine(0, 16);
    ImGui::BeginChild("##streamright", ImVec2(0, 0), false);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    DrawAllProperties(*sel);
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
void LiveStreamManager::DrawStreamHeaderCard(LiveStream& stream)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.145f, 0.165f, 0.205f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));

    const float cardW = ImGui::GetContentRegionAvail().x;
    const float maxPreviewW = std::max(120.0f, cardW - 24.0f);
    float previewH = std::clamp(maxPreviewW * 9.0f / 16.0f, 110.0f, 360.0f);
    // 左侧高度不够时优先保证 Connection 区域，不被预览挤掉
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

    // 联机运行时视频图正在用这条流（编辑器自己不连流，所以本地状态仍是 Idle）
    const bool liveMode = RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Live;
    const bool usedByGraph = liveMode && StreamUsedByRunningGraph(stream);

    const float previewOffsetX = (ImGui::GetContentRegionAvail().x - previewW) * 0.5f;
    if (previewOffsetX > 0.0f)
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + previewOffsetX);

    // 联机时直接复用视频图里这一路的 preview 纹理（同一份数据，不额外开 RTSP 连接）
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

    // ---- 预览：保持原比例，必要时居中 ----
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
        ImGui::SetCursorPos(ImVec2(previewStart.x + (previewW - w) * 0.5f,
            previewStart.y + (previewH - h) * 0.5f));
        ImGui::Image((ImTextureID)graphTex, ImVec2(w, h));
        ImGui::SetCursorPos(ImVec2(previewStart.x, previewStart.y + previewH));
    }
    else if (stream.IsReady() && stream.GetDescriptorSet())
    {
        ImGui::Image((ImTextureID)stream.GetDescriptorSet(), ImVec2(previewW, previewH));
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.09f, 0.10f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.25f, 0.27f, 0.31f, 1.0f));
        ImGui::BeginChild("##nopreview", ImVec2(previewW, previewH), true,
            ImGuiWindowFlags_NoScrollbar);
        const StreamState st = stream.State();
        const char* hint = usedByGraph ? TR("Waiting for video graph frame...")
            : st == StreamState::Connecting ? TR("Connecting...")
            : st == StreamState::Failed ? TR("Connection failed")
            : TR("No signal");
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        ImGui::SetCursorPos(ImVec2((previewW - ts.x) * 0.5f, (previewH - ts.y) * 0.5f));
        ImGui::TextDisabled("%s", hint);
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
    }

    // ---- 名称与状态放在预览下方 ----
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
void LiveStreamManager::DisconnectAll()
{
    for (auto& d : m_devices)
        if (d) d->StopAutoReconnect();
}
void LiveStreamManager::DrawPropertyLabel(const char* label) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
}
void LiveStreamManager::DrawSourceSettings(LiveStream& stream)
{
    const char* codecs[] = { "H264", "H265" };
    const char* transports[] = { "TCP", "UDP" };
    const char* decoders[] = { "Auto", "Software", "NVIDIA (NVDEC)", "Direct3D 11 (DXVA)", "Intel QSV" };
    const DecoderType decoderTypes[] = {
        DecoderType::AUTO_DECODER, DecoderType::SOFTWARE,
        DecoderType::NVIDIA_HW, DecoderType::D3D11_VA, DecoderType::INTEL_QSV };

    // 参数只在建管线时用：这条流真在跑/在连，或联机运行时正被视频图引用 → 只读。
    // 编辑器有自己的 LiveStreamManager 副本，不会因为联机变成“推流中”，
    // 所以“是否被视频图使用”要按名字问正在跑的 VideoRuntime。
    const bool usedByGraph = RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Live &&
        StreamUsedByRunningGraph(stream);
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

    row("URL");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##url", stream.url, IM_ARRAYSIZE(stream.url));
    // 失焦后再解析，避免输入过程中把 ip/user 清成半截
    if (ImGui::IsItemDeactivatedAfterEdit())
        stream.SetUrl(stream.url);

    row("Transport");
    int transport = (int)stream.protocol;
    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::Combo("##transport", &transport, transports, IM_ARRAYSIZE(transports)))
        stream.protocol = (TransportProto)transport;
    ImGui::SameLine(0, 14);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Codec");
    ImGui::SameLine();
    int codec = stream.codec == CodecType::H265_PLUS ? (int)CodecType::H265 : (int)stream.codec;
    ImGui::SetNextItemWidth(80.0f);
    if (ImGui::Combo("##codec", &codec, codecs, IM_ARRAYSIZE(codecs)))
        stream.codec = (CodecType)codec;

    ImGui::SameLine(0, 14);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Decoder");
    ImGui::SameLine();
    int decoder = 0;
    for (int i = 0; i < 5; ++i)
        if (decoderTypes[i] == stream.decoder) { decoder = i; break; }
    ImGui::SetNextItemWidth(130.0f);
    if (ImGui::BeginCombo("##decoder", decoders[decoder]))
    {
        for (int i = 0; i < 5; ++i)
        {
            const bool available = decoderTypes[i] == DecoderType::AUTO_DECODER ||
                IsDecoderAvailable(decoderTypes[i], stream.codec);
            if (ImGui::Selectable(decoders[i], decoder == i,
                available ? 0 : ImGuiSelectableFlags_Disabled))
                stream.decoder = decoderTypes[i];
        }
        ImGui::EndCombo();
    }

    row("Latency");
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputInt("##latency", &stream.latency, 0, 0);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("ms");
    ImGui::SameLine(0, 18);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Retry");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(50.0f);
    if (ImGui::InputInt("##retry", &stream.retry, 0, 0))
        stream.retry = std::clamp(stream.retry, 0, 20);

    ImGui::EndTable();

    ImGui::EndDisabled();
}

bool DrawLiveStreamProperties(LiveStream& stream)
{
    bool changed = false;
    static std::map<std::string, std::vector<char>> bufs;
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
    // 和左侧 Connection 一致：推流/连接中、或联机运行时正被视频图引用 → 只读。
    // 折叠头保持可点，只锁里面的编辑控件。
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

        // bool 用两列复选框，给长属性名留出空间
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

        // 其余属性：两列等宽，标签在上、控件在下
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
                        if (ImGui::InputTextWithHint("##v", row.def.empty() ? "(empty)" : row.def.c_str(),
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
void LiveStreamManager::DrawNoticePanel(LiveStream& stream) {
    ImGui::PushStyleColor(ImGuiCol_Header, UI::Color::HeaderV4());
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, UI::Color::HeaderV4());
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, UI::Color::ButtonV4());
    if (ImGui::CollapsingHeader(TR("Notice"), ImGuiTreeNodeFlags_Framed)) {
        ImGui::PopStyleColor(3);
        ImGui::TextWrapped(TR("Performance Benchmark:"));
        ImGui::BulletText("CLI (Direct GPU Overlay): ~100ms latency.");
        ImGui::BulletText("Software (AppSink + Texture Upload): ~200ms latency.");
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().WindowPadding.x);
        ImGui::TextDisabled("Note: The 100ms difference is the physical overhead of copying frames "
            "from Video Memory back to System RAM for UI synchronization.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text(TR("Reference CLI Command (Minimum Latency):"));
        std::string cliCmd = stream.BuildCLIReferenceString();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, UI::Color::ChildBgV4());
        ImVec2 textSize = ImGui::CalcTextSize(cliCmd.c_str(), nullptr, false, ImGui::GetContentRegionAvail().x - 20.0f);
        float childHeight = textSize.y + ImGui::GetStyle().FramePadding.y * 4.0f + 15.0f;
        if (ImGui::BeginChild("##CLI_Box", ImVec2(-1.0f, childHeight), true, ImGuiWindowFlags_NoScrollbar)) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(cliCmd.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0))
                ImGui::SetClipboardText(cliCmd.c_str());
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Click to copy text");
    }
    else {
        ImGui::PopStyleColor(3);
    }
}
void LiveStreamManager::DrawStreamConfigPanel(LiveStream& stream) {
    ImGui::TextDisabled("%s", TR("Connection"));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 6));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.115f, 0.125f, 0.145f, 1.0f));
    if (ImGui::BeginChild("##conncard", ImVec2(0, 220), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        DrawSourceSettings(stream);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
