// ============================================================================
// File   : Robot-UI/src/ui/panels/SidebarPanel.cpp
// Module : UI / Panels
// Brief  : 实现 Sidebar 主框架绘制、导航栏切换、图标资源管理与托管窗口列表视图
// Details:
//   - 构造与析构向 GpuResourceRegistry 注册回调，LoadIcons 加载并创建图标
//   - DrawRail 与 DrawIcon 绘制四栏导航，Draw 按 m_View 分发子视图绘制
//   - DrawWindowsPage 与 AddManagedWindow 统一管理面板及插件窗口显隐
// ============================================================================
#include "ui/panels/SidebarInternal.h"
#include "core/StringUtil.h"
#include "core/GpuResourceRegistry.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include "platform/RecentFileService.h"
#include "plugin/PluginManager.h"
#include "ui/common/Icons.h"
#include "Walnut/Image.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>

// ----------------------------------------------------------------------------
// 生命周期与图标资源管理
// ----------------------------------------------------------------------------
// 初始化侧边栏图标并向 GpuResourceRegistry 注册释放回调
Sidebar::Sidebar()
{
    LoadIcons();
    GpuResourceRegistry::Register("sidebar.icons", [this]() { ReleaseIcons(); });
}

// 从 GpuResourceRegistry 注销图标释放回调防止悬空调用
Sidebar::~Sidebar()
{
    GpuResourceRegistry::Unregister("sidebar.icons");
}

// 重置并释放侧边栏持有的所有图标纹理对象
void Sidebar::ReleaseIcons()
{
    m_IconExplorer.reset();
    m_IconExtensions.reset();
    m_IconRobot.reset();
    m_IconRefresh.reset();
    m_IconGear.reset();
}

// 从资源目录加载侧边栏图标，文件缺失时回退至内置矢量图标
void Sidebar::LoadIcons()
{
    const std::string dir = FileManager::GetExeDir() + "..\\..\\..\\asset\\picture\\icons\\";
    std::error_code ec;
    const std::string explorer = dir + "explorer.png";
    // 使用带 error_code 的文件系统检查，避免文件缺失或权限问题抛出异常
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
    m_IconRefresh = Icons::CreateRefresh(16);
    m_IconGear = Icons::CreateGear(16);
}

// ----------------------------------------------------------------------------
// 工作区配置与图标按钮绘制
// ----------------------------------------------------------------------------
// 更新工作区根路径并触发项目结构重新加载
void Sidebar::SetWorkspaceRoot(const std::string& entryPath)
{
    m_Root = entryPath;
    ReloadProject();
}

void Sidebar::RefreshProjectModel()
{
    ReloadProject();
}

// 按视图类别和激活状态绘制左侧活动栏图标
void Sidebar::DrawIcon(int kind, bool active, float size)
{
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const ImU32 tint = active ? UI::Color::Text() : UI::Color::TextMuted();
    // Windows 视图图标未采用位图资源，改为矢量绘制双层叠加矩形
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

// 绘制带悬停高亮与本地化提示框的无边框图标按钮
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
        draw->AddRectFilled(min, max, UI::Color::Overlay(0.14f), 3.0f);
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

// ----------------------------------------------------------------------------
// 活动栏与窗口管理页渲染
// ----------------------------------------------------------------------------
// 绘制最左侧导航活动栏，处理视图切换、折叠状态与延迟悬停提示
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
        {
            // 以静态变量跟踪当前悬停项与时长，停留超过 0.4 秒后才显示提示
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
                m_Collapsed = !m_Collapsed;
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

// 根据标题扩展名判断是否为图片或视频类文档预览窗口
static bool IsDocumentWindowTitle(const std::string& title)
{
    std::string t = title;
    // 先截断 ImGui 隐藏标识符 ### 后缀，确保扩展名匹配准确
    const size_t hash = t.find("###");
    if (hash != std::string::npos) t.resize(hash);
    const size_t dot = t.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = rui::ToLower(t.substr(dot));
    static const char* kDocs[] = {
        ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp",
        ".mp4", ".mov", ".mkv", ".avi", ".webm"
    };
    for (const char* e : kDocs)
        if (ext == e) return true;
    return false;
}

// 读取并清除待打开文件状态，用于单次消费文件打开请求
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

// 绘制受管内置面板与非文档类插件窗口的显隐切换列表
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
            // 跳过媒体文档预览窗口，仅在列表中展示工具类插件窗口
            if (IsDocumentWindowTitle(title))
                continue;
            const bool open = m_PluginMgr->IsWindowOpen(title.c_str());
            if (row(title.c_str(), open, true, title.c_str()))
                m_PluginMgr->SetWindowOpen(title.c_str(), !open);
        }
    }
}

// ----------------------------------------------------------------------------
// 主窗口绘制与停靠布局同步
// ----------------------------------------------------------------------------
// 绘制侧边栏主窗口，同步折叠宽度到 DockNode 并分发当前子视图
void Sidebar::Draw(bool* pOpen)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Sidebar", pOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse);
    // 直接同步 DockNode 的 Size 与 SizeRef，使折叠和展开立即驱动停靠宽度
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
        // 预留 8 像素阈值避免折叠过渡期误采样，并将拖拽宽度限制在合法区间
        else if (node->Size.x > RailWidth + 8.0f)
        {
            m_Width = std::clamp(node->Size.x - RailWidth, MinContentWidth, MaxContentWidth);
        }
        m_WasCollapsed = m_Collapsed;
    }
    ImGui::PopStyleVar();
    ImGui::BeginChild("##rail", ImVec2(kRailWidth, 0), false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawRail(kRailWidth);
    ImGui::EndChild();
    uitargets::SetLastItem("sidebar.rail");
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
        uitargets::SetLastItem("sidebar.content");
    }
    ImGui::End();
}
