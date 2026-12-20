// ============================================================================
// File   : Robot-UI/src/ui/panels/MonitorWallPanel.cpp
// Module : UI / Panels
// Brief  : 实现多路视频监控墙面板的网格布局、预览渲染与全屏切换逻辑
// Details:
//   - 实现 UpdateStream 与 Draw，联动 VideoRuntime 渲染预览并上报面板区域
//   - 筛选 preview 角色的 VideoSinkInfo 并按 slot 排序，支持自适应或 1~4 列网格布局
//   - 支持双击画面切换 m_FullscreenSink 单路全屏，并展示无信号占位与 LastError()
// ============================================================================
#include "ui/panels/MonitorWallPanel.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include "runtime/video/VideoRuntime.h"
#include "runtime/bus/RuntimeMode.h"
#include <algorithm>
#include <vector>

// ----------------------------------------------------------------------------
// 构造与流状态更新
// ----------------------------------------------------------------------------
MonitorWallPanel::MonitorWallPanel()
{
    WL_INFO_TAG("MONITOR_WALL", "MonitorWallPanel created");
}
MonitorWallPanel::~MonitorWallPanel() = default;
// 在预览模式或推流开启时刷新当前选中的视频流状态
void MonitorWallPanel::UpdateStream()
{
    if (!m_LiveStreamMgr) return;
    if (m_ActiveStreamIdx < 0 || m_ActiveStreamIdx >= m_LiveStreamMgr->GetItemCount()) return;
    auto* stream = m_LiveStreamMgr->GetDeviceByIndex(m_ActiveStreamIdx);
    if (!stream) return;
    // 预览模式下无需推流标志即可持续更新本地流状态
    if (RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview)
    {
        stream->Update();
        return;
    }
    if (!stream->isStreaming) return;
    stream->Update();
}

// ----------------------------------------------------------------------------
// 面板绘制与视频网格渲染
// ----------------------------------------------------------------------------
// 绘制监视墙面板并根据 VideoRuntime 状态布局预览网格
void MonitorWallPanel::Draw(bool* p_open)
{
    // 支持通过环境变量 ROBOTUI_SHOW_MONITOR 强制聚焦该窗口
    if (std::getenv("ROBOTUI_SHOW_MONITOR"))
        ImGui::SetNextWindowFocus();
    VideoRuntime* rt = VideoRuntime::Active();
    const bool videoMode = rt && rt->IsRunning();
    // 视频运行模式下禁用外层滚动以防止与网格布局冲突
    if (!ImGui::Begin(TR("Monitor Wall"), p_open,
        videoMode ? (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) : 0))
    {
        ImGui::End();
        return;
    }
    {
        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        // 向 UiTargets 上报窗口矩形以便新手引导高亮定位
        uitargets::Set("panel.monitor_wall", wp, ImVec2(wp.x + ws.x, wp.y + ws.y));
    }
    UpdateStream();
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
        // 全屏目标失效时清空记录并恢复显示全部预览通道
        if (!m_FullscreenSink.empty())
        {
            const auto it = std::find_if(previews.begin(), previews.end(),
                [&](const VideoSinkInfo* s) { return s->name == m_FullscreenSink; });
            if (it == previews.end())
                m_FullscreenSink.clear();
            else
                previews = { *it };
        }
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
        // 优先按 slot 编号升序排列，同槽位再按名称排序
        std::sort(previews.begin(), previews.end(), [](const VideoSinkInfo* a, const VideoSinkInfo* b) {
            if (a->slot != b->slot) return a->slot < b->slot;
            return a->name < b->name;
            });
        const int count = (int)previews.size();
        // 自动列数取通道数平方根向上取整以平衡行列比例
        const int cols = m_GridCols > 0 ? m_GridCols
            : std::max(1, (int)std::ceil(std::sqrt((double)count)));
        const int rows = std::max(1, (count + cols - 1) / cols);
        const std::string err = rt->LastError();
        const float errH = err.empty() ? 0.0f : ImGui::GetTextLineHeight() + 4.0f;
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
                // 无效分辨率按 16:9 兜底并按容器尺寸等比缩放居中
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
                    // 双击有效预览纹理可切换单路全屏或退出全屏
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        m_FullscreenSink = (m_FullscreenSink == s->name) ? std::string() : s->name;
                }
                else
                {
                    const char* txt = TR("No signal");
                    const ImVec2 ts = ImGui::CalcTextSize(txt);
                    dl->AddText(ImVec2(cell.x + (cellW - ts.x) * 0.5f,
                        cell.y + (cellH - ts.y) * 0.5f), UI::Color::TextMuted(), txt);
                }
                ImGui::SetCursorScreenPos(ImVec2(cell.x, cell.y + cellH + 2.0f));
                ImGui::TextDisabled(TR("%s  (slot %d)"), s->name.c_str(), s->slot);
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
