// ==========================================================================
#include "SidebarInternal.h"
#include "..\core\ManagerBase.h"
#include "..\runtime\Driver.h"
// Sidebar.cpp — 左侧固定栏本体：活动栏、图标、窗口页与总入口
// ==========================================================================
#include "Sidebar.h"
#include "Style.h"
#include "..\core\FileService.h"
#include "..\io\AtomicFile.h"
#include "..\io\FileManager.h"
#include "..\io\SaveService.h"
#include "..\plugin\PluginManager.h"
#include "Icons.h"
#include "..\model\WorkspaceModel.h"
#include "Walnut/Application.h"
#include "Walnut/Image.h"
#include <imgui_internal.h>
#include <cstdio>

Sidebar::Sidebar()
{
    LoadIcons();
}

Sidebar::~Sidebar() = default;

void Sidebar::ReleaseIcons()
{
    m_IconExplorer.reset();
    m_IconExtensions.reset();
    m_IconRobot.reset();
    m_IconRefresh.reset();
    m_IconGear.reset();
}

void Sidebar::LoadIcons()
{
    const std::string dir = FileManager::GetExeDir() + "..\\..\\..\\asset\\picture\\icons\\";
    std::error_code ec;
    // 优先用 PNG；没有就现场把 Codicon 路径光栅化成同样尺寸的纹理
    const std::string explorer = dir + "explorer.png";
    m_IconExplorer = fs::is_regular_file(explorer, ec)
        ? std::make_unique<Walnut::Image>(explorer)
        : Icons::CreateFiles(kIconPx);
    const std::string extensions = dir + "extensions.png";
    m_IconExtensions = fs::is_regular_file(extensions, ec)
        ? std::make_unique<Walnut::Image>(extensions)
        : Icons::CreateExtensions(kIconPx);
    const std::string robot = dir + "robot_status.png";
    m_IconRobot = fs::is_regular_file(robot, ec)
        ? std::make_unique<Walnut::Image>(robot)
        : Icons::CreateRobot(kIconPx);
    // 面板内的小图标（刷新 / 齿轮）
    m_IconRefresh = Icons::CreateRefresh(16);
    m_IconGear = Icons::CreateGear(16);
}

void Sidebar::SetWorkspaceRoot(const std::string& entryPath)
{
    // 不再自动切视图：打开/重载工作区都保持用户当前所在的页签。
    m_Root = entryPath;
    ReloadProject();
}

void Sidebar::RefreshProjectModel()
{
    ReloadProject();
}

// ==========================================================================
// 图标：优先 PNG，缺失时矢量绘制
// ==========================================================================
void Sidebar::DrawIcon(int kind, bool active, float size)
{
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const ImU32 tint = active ? UI::Color::Text() : UI::Color::TextMuted();
    // 窗口页用程序绘制的图标：两个叠放的小窗
    if (kind == 3)
    {
        const float s = size * 0.34f;
        const ImVec2 a(center.x - s, center.y - s);
        const ImVec2 b(center.x + s, center.y + s);
        draw->AddRect(ImVec2(a.x - 2.0f, a.y - 2.0f), ImVec2(b.x - 2.0f, b.y - 2.0f),
            tint, 2.0f, 0, 1.4f);
        const ImVec2 c0(a.x + 2.5f, a.y + 2.5f);
        const ImVec2 c1(b.x + 2.5f, b.y + 2.5f);
        draw->AddRectFilled(c0, c1, active ? UI::Color::Accent() : UI::Color::Overlay(0.20f), 2.0f);
        draw->AddRect(c0, c1, tint, 2.0f, 0, 1.4f);
        return;
    }
    Walnut::Image* image = nullptr;
    switch (kind)
    {
    case 0:  image = m_IconExplorer.get();   break;
    case 1:  image = m_IconExtensions.get(); break;
    default: image = m_IconRobot.get();      break;
    }
    Icons::Draw(draw, image, center, size, tint);
}

// 小图标按钮：悬停高亮 + 提示
bool Sidebar::IconButton(const char* id, Walnut::Image* icon, float size,
    const char* tooltip, ImU32 tint)
{
    ImGui::PushID(id);
    const float  box = size + 8.0f;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const bool   clicked = ImGui::InvisibleButton("##icon_btn", ImVec2(box, box));
    const bool   hovered = ImGui::IsItemHovered();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered)
        draw->AddRectFilled(min, max, UI::Color::Overlay(hovered ? 0.14f : 0.08f), 3.0f);
    const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    Icons::Draw(draw, icon, center, size,
        hovered ? UI::Color::Text() : tint);
    if (hovered && tooltip)
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(TR(tooltip));
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    return clicked;
}

// ==========================================================================
// 活动栏
// ==========================================================================
void Sidebar::DrawRail(float railWidth)
{
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    for (int i = 0; i < 4; ++i)
    {
        const View view = (i == 0) ? View::Explorer
            : (i == 1) ? View::Extensions
            : (i == 2) ? View::RobotStatus
            : View::Windows;
        const bool active = (m_View == view);
        ImGui::PushID(i);
        ImGui::InvisibleButton("##rail_item", ImVec2(railWidth, kButtonSize));
        const bool hovered = ImGui::IsItemHovered();
        // 悬停 0.4 秒后显示名称（ImGui 1.87 没有 DelayShort，手动计时）
        {
            static const char* kNames[4] = { "Explorer", "Extensions", "Robot Status", "Windows" };
            static int   sHoverIndex = -1;
            static float sHoverTime = 0.0f;
            if (hovered)
            {
                if (sHoverIndex != i)
                {
                    sHoverIndex = i;
                    sHoverTime = (float)ImGui::GetTime();
                }
                else if ((float)ImGui::GetTime() - sHoverTime > 0.4f)
                {
                    ImGui::BeginTooltip();
                    ImGui::TextUnformatted(TR(kNames[i]));
                    ImGui::EndTooltip();
                }
            }
            else if (sHoverIndex == i)
            {
                sHoverIndex = -1;
            }
        }
        if (ImGui::IsItemClicked())
        {
            if (view == m_View)
                m_Collapsed = !m_Collapsed;   // 再点一次收起/展开
            else
            {
                m_View = view;
                m_Collapsed = false;
            }
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        if (active || hovered)
            draw->AddRectFilled(min, max, UI::Color::Overlay(active ? 0.12f : 0.06f));
        if (active)
            draw->AddRectFilled(ImVec2(min.x + 1.0f, min.y + 6.0f),
                ImVec2(min.x + 3.0f, max.y - 6.0f),
                UI::Color::Accent());
        DrawIcon(i, active, kIconDrawPx);
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
}

// 图片/视频预览是“文档窗口”，不应混进 Window 菜单的插件工具列表
static bool IsDocumentWindowTitle(const std::string& title)
{
    std::string t = title;
    const size_t hash = t.find("###");
    if (hash != std::string::npos) t.resize(hash);
    const size_t dot = t.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = t.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
        [](unsigned char c) { return (char)std::tolower(c); });
    static const char* kDocs[] = {
        ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp",
        ".mp4", ".mov", ".mkv", ".avi", ".webm"
    };
    for (const char* e : kDocs)
        if (ext == e) return true;
    return false;
}

// ==========================================================================
// 窗口页：一个容器 dock 区，可以把插件/宿主窗口放进来
// ==========================================================================
bool Sidebar::ConsumeFileOpen()
{
    const bool pending = m_FileOpenPending;
    m_FileOpenPending = false;
    return pending;
}

void Sidebar::AddManagedWindow(const std::string& label, bool* open)
{
    if (open) m_Managed.push_back({ label, open });
}

void Sidebar::DrawWindowsPage()
{
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::TextDisabled("%s", TR("Windows"));
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::Separator();

    auto row = [](const char* label, bool open, bool enabled, const char* id) {
        ImGui::PushID(id);
        const float rowH = ImGui::GetFrameHeight() + 6.0f;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        const bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, rowH));
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (hovered)
            dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + rowH),
                UI::Color::Overlay(0.08f), 3.0f);
        const ImVec2 box(pos.x + 9.0f, pos.y + (rowH - 15.0f) * 0.5f);
        dl->AddRect(box, ImVec2(box.x + 15.0f, box.y + 15.0f),
            ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
        if (open)
        {
            dl->AddRectFilled(box, ImVec2(box.x + 15.0f, box.y + 15.0f),
                UI::Color::Accent(), 3.0f);
            dl->AddLine(ImVec2(box.x + 4.0f, box.y + 7.5f),
                ImVec2(box.x + 6.5f, box.y + 10.0f), IM_COL32_WHITE, 1.6f);
            dl->AddLine(ImVec2(box.x + 6.5f, box.y + 10.0f),
                ImVec2(box.x + 11.0f, box.y + 4.5f), IM_COL32_WHITE, 1.6f);
        }
        dl->AddText(ImVec2(pos.x + 34.0f, pos.y + (rowH - ImGui::GetFontSize()) * 0.5f),
            enabled ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(ImGuiCol_TextDisabled),
            Ellipsize(label, w - 42.0f).c_str());
        ImGui::PopID();
        return clicked;
    };

    if (!m_Managed.empty())
    {
        ImGui::TextDisabled("%s", TR("Panels"));
        for (auto& w : m_Managed)
        {
            const bool open = w.open && *w.open;
            if (row(w.label.c_str(), open, true, w.label.c_str()) && w.open)
                *w.open = !*w.open;
        }
        ImGui::Spacing();
    }
    if (m_PluginMgr)
    {
        ImGui::TextDisabled("%s", TR("Plugin Windows"));
        for (const auto& title : m_PluginMgr->GetWindowTitles())
        {
            if (IsDocumentWindowTitle(title))
                continue;   // 图片/视频预览不放进插件工具窗口菜单
            const bool open = m_PluginMgr->IsWindowOpen(title.c_str());
            if (row(title.c_str(), open, true, title.c_str()))
                m_PluginMgr->SetWindowOpen(title.c_str(), !open);
        }
    }
}

// ==========================================================================
// 固定栏本体
//   Walnut 的 DockSpace 第一次构建时会把名为 "Sidebar" 的窗口停靠到左侧节点
//   （见 ApplicationGUI.cpp 的 DockBuilderSplitNode / DockBuilderDockWindow），
//   所以这里只需要正常 Begin("Sidebar")，位置和尺寸交给 dock 节点。
// ==========================================================================
void Sidebar::Draw(bool* pOpen)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Sidebar", pOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse);
    // 收起时把 dock 节点压到活动栏；展开时尊重用户拖出的宽度
    if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(ImGui::GetWindowDockID()))
    {
        if (m_Collapsed)
        {
            if (node->Size.x != RailWidth || node->SizeRef.x != RailWidth)
            {
                node->Size.x = RailWidth;
                node->SizeRef.x = RailWidth;
            }
        }
        else if (m_WasCollapsed)
        {
            const float want = RailWidth + m_Width;
            node->Size.x = want;
            node->SizeRef.x = want;
        }
        else if (node->Size.x > RailWidth + 8.0f)
        {
            m_Width = std::clamp(node->Size.x - RailWidth, MinContentWidth, MaxContentWidth);
        }
        m_WasCollapsed = m_Collapsed;
    }
    ImGui::PopStyleVar();
    // 活动栏
    ImGui::BeginChild("##rail", ImVec2(kRailWidth, 0), false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawRail(kRailWidth);
    ImGui::EndChild();
    // 内容区（收起时只剩活动栏）
    if (!m_Collapsed)
    {
        ImGui::SameLine(0, 0);
        ImGui::BeginChild("##content", ImVec2(0, 0), false);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28, 10));
        ImGui::BeginChild("##contentPad", ImVec2(0, 0), false,
            ImGuiWindowFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        switch (m_View)
        {
        case View::Explorer:   DrawExplorer();    break;
        case View::Extensions: DrawExtensions();  break;
        case View::Windows:    DrawWindowsPage(); break;
        case View::RobotStatus:
            if (m_RobotStatusDrawer)
                m_RobotStatusDrawer();
            break;
        }
        ImGui::EndChild();
        ImGui::EndChild();
    }
    ImGui::End();
}

