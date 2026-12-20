// ============================================================================
// File   : Robot-UI/src/ui/common/WindowManager.cpp
// Module : UI / Common
// Brief  : 实现托管窗口的注册、开关聚焦控制、停靠布局重置与绘制分发
// Details:
//   - 提供 Register、Open/Close/Toggle/Focus 及 SyncToSidebar 管理入口
//   - ProcessLayoutReset 通过 DockBuilder 重建中心与底部停靠树并通知文档重置
//   - DrawAll 绑定停靠槽与聚焦状态后执行绘制回调，并检查窗口栈平衡
// ============================================================================
#include "ui/common/WindowManager.h"

#include "core/Core.h"
#include "document/DocumentService.h"
#include "document/EditorSupport.h"
#include "plugin/PluginManager.h"
#include "ui/panels/SidebarPanel.h"
#include <imgui_internal.h>

// ----------------------------------------------------------------------------
// 窗口注册与状态查询
// ----------------------------------------------------------------------------
// 注册新窗口规格并在同 id 条目已存在时覆盖其配置
void WindowManager::Register(Spec spec)
{
    if (Entry* existing = Find(spec.id))
    {
        existing->spec = std::move(spec);
        return;
    }
    Entry e;
    e.open = spec.initialOpen;
    e.spec = std::move(spec);
    m_Entries.push_back(std::move(e));
}

WindowManager::Entry* WindowManager::Find(const std::string& id)
{
    for (auto& e : m_Entries)
        if (e.spec.id == id)
            return &e;
    return nullptr;
}

const WindowManager::Entry* WindowManager::Find(const std::string& id) const
{
    for (const auto& e : m_Entries)
        if (e.spec.id == id)
            return &e;
    return nullptr;
}

bool WindowManager::IsOpen(const std::string& id) const
{
    const Entry* e = Find(id);
    return e ? e->open : false;
}

bool& WindowManager::OpenRef(const std::string& id)
{
    if (Entry* e = Find(id))
        return e->open;
    // 未找到目标窗口时返回静态兜底引用以避免调用方空引用
    static bool s_Dummy = false;
    return s_Dummy;
}

void WindowManager::Open(const std::string& id, bool focus)
{
    if (Entry* e = Find(id))
    {
        e->open = true;
        if (focus)
            // 延迟两帧请求聚焦以等待新开启窗口完成首帧布局构建
            e->focusFrames = 2;
    }
}

void WindowManager::Close(const std::string& id)
{
    if (Entry* e = Find(id))
        e->open = false;
}

void WindowManager::Toggle(const std::string& id)
{
    if (Entry* e = Find(id))
    {
        e->open = !e->open;
        if (e->open)
            e->focusFrames = 2;
    }
}

void WindowManager::Focus(const std::string& id)
{
    if (Entry* e = Find(id))
        e->focusFrames = 2;
}

int WindowManager::OpenCount() const
{
    int n = 0;
    for (const auto& e : m_Entries)
        if (e.open)
            ++n;
    return n;
}

// ----------------------------------------------------------------------------
// 侧边栏同步与停靠解析
// ----------------------------------------------------------------------------
// 将标记为侧边栏可见的受管窗口开关指针同步注册到侧边栏
void WindowManager::SyncToSidebar(Sidebar& sidebar)
{
    for (auto& e : m_Entries)
        if (e.spec.showInSidebar)
            sidebar.AddManagedWindow(e.spec.title, &e.open);
}

// 根据停靠槽位解析目标 ImGui Dock ID，未缓存时回退至主停靠空间
ImGuiID WindowManager::ResolveDockId(DockSlot slot) const
{
    if (slot == DockSlot::Floating)
        return 0;
    if (slot == DockSlot::Bottom && m_BottomDockId != 0)
        return m_BottomDockId;
    if (slot == DockSlot::Center && m_CenterDockId != 0)
        return m_CenterDockId;

    if (ImGuiContext* ctx = ImGui::GetCurrentContext())
        if (ctx->CurrentWindow)
            return ImGui::GetID("MyDockspace");
    return 0;
}

// ----------------------------------------------------------------------------
// 停靠布局重建与帧绘制
// ----------------------------------------------------------------------------
// 响应布局重置请求，重建主从 Dock 树并恢复各窗口默认开关状态
void WindowManager::ProcessLayoutReset(DocumentManager& docs, PluginManager* plugins)
{
    if (!m_ResetRequested)
        return;
    m_ResetRequested = false;

    for (auto& e : m_Entries)
    {
        e.open = e.spec.keepOnReset;
        if (e.spec.slot != DockSlot::Floating)
            // 重置后连续三帧强制重绑停靠节点以覆盖旧 ImGui 布局缓存
            e.dockFrames = 3;
    }

    if (plugins)
    {
        for (const auto& w : plugins->GetWindowTitles())
            plugins->SetWindowOpen(w.c_str(), false);
    }

    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (ctx && ctx->CurrentWindow)
    {
        const ImGuiID root = ImGui::GetID("MyDockspace");
        if (root != 0)
        {
            ImVec2 avail = ImGui::GetContentRegionAvail();
            // 宿主窗口可用区域过小时退回主视口尺寸以防 Dock 树坍缩
            if (avail.x < 200.0f || avail.y < 200.0f)
                avail = ImGui::GetMainViewport()->Size;

            ImGui::DockBuilderRemoveNode(root);
            ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(root, avail);

            ImGuiID bottom = 0;
            ImGuiID center = root;
            // 从主停靠空间底部切分 26% 高度用于停靠终端等底栏面板
            ImGui::DockBuilderSplitNode(root, ImGuiDir_Down, 0.26f, &bottom, &center);

            for (const auto& e : m_Entries)
            {
                if (e.spec.imguiName.empty() || e.spec.slot == DockSlot::Floating)
                    continue;
                const ImGuiID dst = (e.spec.slot == DockSlot::Bottom && bottom != 0) ? bottom : center;
                if (dst != 0)
                    ImGui::DockBuilderDockWindow(e.spec.imguiName.c_str(), dst);
            }

            ImGui::DockBuilderFinish(root);
            m_CenterDockId = center;
            m_BottomDockId = bottom;
            filepanel::SetDefaultDocumentDockId(center);
            // 同步更新文档默认停靠节点并重新停靠所有已打开文档面板
            docs.RedockAll();
        }
    }

    WL_INFO_TAG("WINDOW", "layout reset complete: rebuilt default dock tree (center + bottom terminal)");
}

// 遍历已开启窗口，应用待生效的停靠与聚焦请求并校验 ImGui 窗口栈平衡
void WindowManager::DrawAll()
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    for (auto& e : m_Entries)
    {
        if (!e.open || !e.spec.draw)
            continue;

        if (e.spec.slot != DockSlot::Floating)
        {
            const ImGuiID dockId = ResolveDockId(e.spec.slot);
            if (dockId != 0)
            {
                // 重置期使用 ImGuiCond_Always 强制归位，常规期仅首次使用生效
                const ImGuiCond cond = (e.dockFrames > 0) ? ImGuiCond_Always : ImGuiCond_FirstUseEver;
                if (e.dockFrames > 0)
                    --e.dockFrames;
                ImGui::SetNextWindowDockID(dockId, cond);
            }
        }

        if (e.focusFrames > 0)
        {
            ImGui::SetNextWindowFocus();
            --e.focusFrames;
        }

        // 记录回调前后 CurrentWindowStack 深度以捕获 Begin/End 配对失衡
        const int stackBefore = ctx ? ctx->CurrentWindowStack.Size : -1;
        e.spec.draw(&e.open);
        if (ctx && stackBefore >= 0 && ctx->CurrentWindowStack.Size != stackBefore)
        {
            WL_ERROR_TAG("WINDOW", "WindowStackBalance host: '{}' {} -> {}",
                e.spec.id, stackBefore, ctx->CurrentWindowStack.Size);
        }
    }
}
