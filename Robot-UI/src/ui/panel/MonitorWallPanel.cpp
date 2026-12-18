// ==========================================================================
// MonitorWallPanel.cpp — 监视墙
// ==========================================================================
#include "MonitorWallPanel.h"
#include "..\Style.h"
#include "..\..\runtime\VideoRuntime.h"
#include "..\..\core\RuntimeManager.h"
#include <algorithm>
#include <vector>
MonitorWallPanel::MonitorWallPanel()
{
    WL_INFO_TAG("MONITOR_WALL", "MonitorWallPanel created");
}
MonitorWallPanel::~MonitorWallPanel()
{
    StopStream();
}
void MonitorWallPanel::StartStream()
{
    if (!m_LiveStreamMgr) return;
    if (m_StreamRunning) return;
    if (m_ActiveStreamIdx < 0 || m_ActiveStreamIdx >= m_LiveStreamMgr->GetItemCount()) return;
    auto* stream = m_LiveStreamMgr->GetDeviceByIndex(m_ActiveStreamIdx);
    if (!stream) return;
    const std::string url = stream->GetUrl();
    if (url.empty() || url.find("0.0.0.0") != std::string::npos)
    {
        return;
    }
    if (!stream->isStreaming)
    {
        WL_INFO_TAG("MONITOR_WALL", "Opening stream: {}", stream->name);
        stream->TryOpen();  // 后台线程，不阻塞 UI
    }
    m_StreamRunning = true;
}
void MonitorWallPanel::StopStream()
{
    if (!m_LiveStreamMgr) return;
    if (m_ActiveStreamIdx < 0 || m_ActiveStreamIdx >= m_LiveStreamMgr->GetItemCount()) return;
    auto* stream = m_LiveStreamMgr->GetDeviceByIndex(m_ActiveStreamIdx);
    if (!stream) return;
    if (stream->isStreaming)
    {
        WL_INFO_TAG("MONITOR_WALL", "Closing stream: {}", stream->name);
        stream->Close(true);
        stream->isStreaming = false;
    }
    m_StreamRunning = false;
}
void MonitorWallPanel::ConnectStream()
{
    StartStream();
}
void MonitorWallPanel::DisconnectStream()
{
    StopStream();
}
void MonitorWallPanel::UpdateStream()
{
    if (!m_LiveStreamMgr) return;
    if (m_ActiveStreamIdx < 0 || m_ActiveStreamIdx >= m_LiveStreamMgr->GetItemCount()) return;
    auto* stream = m_LiveStreamMgr->GetDeviceByIndex(m_ActiveStreamIdx);
    if (!stream) return;
    if (RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview)
    {
        stream->Update();
        return;
    }
    if (!stream->isStreaming) return;
    stream->Update();
}
void MonitorWallPanel::Draw(bool* p_open)
{
    if (std::getenv("ROBOTUI_SHOW_MONITOR"))
        ImGui::SetNextWindowFocus();
    VideoRuntime* rt = VideoRuntime::Active();
    // 视频图无论本地模拟还是联机运行，preview 都走同一套纹理，监视墙都应该显示。
    const bool videoMode = rt && rt->IsRunning();
    if (!ImGui::Begin(TR("Monitor Wall"), p_open,
        videoMode ? (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) : 0))
    {
        ImGui::End();
        return;
    }
    // 仅每帧拉取新帧，不自动启动流
    UpdateStream();
    // 视频图在跑：按 preview sink 铺格子（slot 排序）
    if (videoMode)
    {
        rt->Update();
        const auto sinks = rt->Sinks();
        std::vector<const VideoSinkInfo*> previews;
        for (const auto& s : sinks)
            if (s.role == "preview")
                previews.push_back(&s);
        if (previews.empty())
        {
            ImGui::TextDisabled("%s", TR("Video graph has no preview output."));
            ImGui::End();
            return;
        }
        // 全屏单格
        if (!m_FullscreenSink.empty())
        {
            const auto it = std::find_if(previews.begin(), previews.end(),
                [&](const VideoSinkInfo* s) { return s->name == m_FullscreenSink; });
            if (it == previews.end())
                m_FullscreenSink.clear();
            else
                previews = { *it };
        }
        // 工具栏：列数 / 全屏
        const char* colOpts[] = { "自动", "1 列", "2 列", "3 列", "4 列" };
        ImGui::SetNextItemWidth(90.0f);
        if (ImGui::Combo("##gridcols", &m_GridCols, colOpts, IM_ARRAYSIZE(colOpts)))
        {
        }
        ImGui::SameLine();
        ImGui::TextDisabled(TR("%d channels"), (int)previews.size());
        if (!m_FullscreenSink.empty())
        {
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Exit Fullscreen")))
                m_FullscreenSink.clear();
        }
        std::sort(previews.begin(), previews.end(), [](const VideoSinkInfo* a, const VideoSinkInfo* b) {
            if (a->slot != b->slot) return a->slot < b->slot;
            return a->name < b->name;
            });
        const int count = (int)previews.size();
        const int cols = m_GridCols > 0 ? m_GridCols
            : std::max(1, (int)std::ceil(std::sqrt((double)count)));
        const int rows = std::max(1, (count + cols - 1) / cols);
        const std::string err = rt->LastError();
        const float errH = err.empty() ? 0.0f : ImGui::GetTextLineHeight() + 4.0f;
        // 一次铺满可视区域：格子跟着窗口缩放，不出现滚动条/滚轮滚动
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float gap = 8.0f;
        const float labelH = ImGui::GetTextLineHeight() + 2.0f;
        const float gridH = std::max(0.0f, avail.y - errH);
        const float cellW = std::max(32.0f, (avail.x - (cols - 1) * gap) / cols);
        const float cellH = std::max(24.0f,
            (gridH - (rows - 1) * gap - rows * labelH) / rows);
        ImGui::BeginChild("##videogrid", ImVec2(avail.x, gridH), false,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int i = 0; i < count; ++i)
            {
                const VideoSinkInfo* s = previews[i];
                const int col = i % cols, row = i / cols;
                const ImVec2 cell(origin.x + col * (cellW + gap),
                    origin.y + row * (cellH + labelH + gap));
                ImGui::PushID(s->name.c_str());
                dl->AddRectFilled(cell, ImVec2(cell.x + cellW, cell.y + cellH),
                    UI::Color::PanelBg());
                void* tex = rt->PreviewTexture(s->name);
                // 原比例呈现：按收到帧的宽高比缩放进格子，多出来的空间留底色（不拉伸）
                const float iw = (float)(s->width > 0 ? s->width : 16);
                const float ih = (float)(s->height > 0 ? s->height : 9);
                float drawW = cellW;
                float drawH = drawW * ih / iw;
                if (drawH > cellH)
                {
                    drawH = cellH;
                    drawW = drawH * iw / ih;
                }
                if (tex)
                {
                    ImGui::SetCursorScreenPos(ImVec2(cell.x + (cellW - drawW) * 0.5f,
                        cell.y + (cellH - drawH) * 0.5f));
                    ImGui::Image((ImTextureID)tex, ImVec2(drawW, drawH));
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        m_FullscreenSink = (m_FullscreenSink == s->name) ? std::string() : s->name;
                }
                else
                {
                    const char* txt = "No signal";
                    const ImVec2 ts = ImGui::CalcTextSize(txt);
                    dl->AddText(ImVec2(cell.x + (cellW - ts.x) * 0.5f,
                        cell.y + (cellH - ts.y) * 0.5f), UI::Color::TextMuted(), txt);
                }
                ImGui::SetCursorScreenPos(ImVec2(cell.x, cell.y + cellH + 2.0f));
                ImGui::TextDisabled("%s  (slot %d)", s->name.c_str(), s->slot);
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        if (!err.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", err.c_str());
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%s", TR("Video graph is not running."));
    ImGui::End();
}




