// ============================================================================
// File   : Robot-UI/src/document/EditorRegistry.cpp
// Module : Document / Registry
// Brief  : 实现 filepanel 命名空间的文档窗口停靠、焦点与保存弹窗辅助
// Details:
//   - PickSavePath 调用 filedialog::Save 弹出系统保存对话框
//   - 管理默认停靠 ID g_DefaultDocDockId 与 MyDockspace 回退
//   - BeginDocumentWindow 处理窗口停靠、首帧居中与 MarkFocused
// ============================================================================
#include "document/EditorRegistry.h"

#include "platform/FileDialog.h"
#include <imgui_internal.h>

// ----------------------------------------------------------------------------
// 文档窗口停靠与创建辅助实现
// ----------------------------------------------------------------------------
namespace filepanel
{
    namespace
    {
        ImGuiID g_DefaultDocDockId = 0;
    }

    // 调用平台文件对话框获取用户选择的保存文件路径
    std::string PickSavePath(const char* filter, const char* defaultExt)
    {
        return filedialog::Save(filter, defaultExt);
    }

    // 设置文档窗口默认停靠的目标 ImGui DockSpace ID
    void SetDefaultDocumentDockId(ImGuiID dockId)
    {
        g_DefaultDocDockId = dockId;
    }

    // 获取有效默认停靠 ID，未显式指定时回退到 MyDockspace
    ImGuiID DefaultDocumentDockId()
    {
        if (g_DefaultDocDockId != 0)
            return g_DefaultDocDockId;
        // 仅在 ImGui 上下文与当前窗口均有效时查询默认 Dockspace ID
        if (ImGuiContext* ctx = ImGui::GetCurrentContext())
            if (ctx->CurrentWindow)
                return ImGui::GetID("MyDockspace");
        return 0;
    }

    // 应用停靠或首用居中尺寸后开启文档窗口并同步焦点归属
    bool BeginDocumentWindow(IFilePanel* owner, const char* title, bool* pOpen,
        WindowChrome& chrome, ImVec2 defaultSize, ImGuiWindowFlags flags,
        bool centerOnFirstUse)
    {
        // 通过多帧递减计数施加 ImGuiCond_Always 确保停靠生效
        if (chrome.dockFrames > 0)
        {
            --chrome.dockFrames;
            if (const ImGuiID dockId = DefaultDocumentDockId(); dockId != 0)
                ImGui::SetNextWindowDockID(dockId, ImGuiCond_Always);
        }
        else
        {
            if (centerOnFirstUse)
            {
                const ImGuiViewport* vp = ImGui::GetMainViewport();
                ImGui::SetNextWindowPos(
                    ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f),
                    ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
            }
            if (defaultSize.x > 0.0f && defaultSize.y > 0.0f)
                ImGui::SetNextWindowSize(defaultSize, ImGuiCond_FirstUseEver);
        }
        chrome.focus.Apply();
        const bool visible = ImGui::Begin(title, pOpen, flags);
        // 检测根窗口或子窗口焦点并在本帧将 owner 标记为焦点面板
        if (visible && owner && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            MarkFocused(owner);
        return visible;
    }
}
