// ============================================================================
// hello_native.cpp — Robot-UI 原生插件示例（.ruiplug）
// ----------------------------------------------------------------------------
// 演示三件事：注册菜单、注册 ImGui 窗口、读取宿主状态。
// ============================================================================

#include <imgui.h>

#include "rui_plugin.h"

// ---- 窗口 ----
static void DrawHelloWindow(void* /*user*/, int* /*open*/)
{
    const RuiHostApi* api = rui::Host();
    if (!api)
        return;

    ImGui::Text("Host %s · ABI v%u", api->host_version, api->abi_version);
    ImGui::Separator();

    static RuiStateSnapshot snapshot{};
    snapshot.struct_size = static_cast<uint32_t>(sizeof(RuiStateSnapshot));
    const int count = rui::Snapshot(&snapshot);

    ImGui::Text("Link: %s", snapshot.is_linked ? "connected" : "offline");
    ImGui::Text("Values: %d", count);
    ImGui::Spacing();

    for (int i = 0; i < count && i < 12; ++i)
        ImGui::Text("  %-40s %.3f", snapshot.values[i].path, snapshot.values[i].value);

    ImGui::Spacing();
    if (ImGui::Button("Log snapshot"))
        RUI_LOG_INFO("snapshot entries: %d", count);
}


// ---- 生命周期 ----
RUI_PLUGIN_SETUP("Hello Native",
                 "Robot-UI",
                 "Native plugin demo: menu + window + state readout",
                 ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi* api = rui::Host();
    if (!api)
    {
        RUI_LOG_ERROR("HostApi not provided");
        return;
    }

    api->window_add("Hello Native", &DrawHelloWindow, nullptr);

    RUI_LOG_INFO("hello_native initialized (host %s)", api->host_version);
}

RUI_PLUGIN_IMGUI_SUPPORT()

// 声明可安全卸载：宿主停用时会真正 FreeLibrary 并归还内存
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
