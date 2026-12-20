// ============================================================================
// File   : plugins/hello_native/hello_native.cpp
// Module : Plugin / Demo
// Brief  : 演示原生插件开发最小示例，注册 ImGui 窗口并展示宿主版本与状态快照
// Details:
//   - 定义 DrawHelloWindow，读取 RuiHostApi 版本号并调用 rui::Snapshot 显示链路状态及前 12 项数值
//   - 在 RUI_PLUGIN_SETUP 中通过 window_add 注册 Hello Native 窗口，声明 ImGui 支持与安全卸载标志
// ============================================================================
#include <imgui.h>

#include "rui_plugin.h"

// ----------------------------------------------------------------------------
// 示例窗口渲染
// ----------------------------------------------------------------------------
// 绘制原生示例窗口，展示宿主版本、连接状态及前 12 条快照值
static void DrawHelloWindow(void*  , int*  )
{
    const RuiHostApi* api = rui::Host();
    if (!api)
        return;

    ImGui::Text("Host %s · ABI v%u", api->host_version, api->abi_version);
    ImGui::Separator();

    static RuiStateSnapshot snapshot{};
    // 获取快照前必须设置 struct_size 以便宿主校验 ABI 结构体大小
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

// ----------------------------------------------------------------------------
// 插件生命周期与符号导出
// ----------------------------------------------------------------------------
// 插件初始化入口，校验宿主 API 后注册示例窗口并输出日志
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

RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
