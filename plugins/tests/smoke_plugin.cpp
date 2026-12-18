// 冒烟测试用插件：不依赖 ImGui，只验证 ABI 契约
#include "rui_plugin.h"

RUI_PLUGIN_SETUP("Smoke Test", "ci", "ABI check only", "1.0.0")
{
    const RuiHostApi* api = rui::Host();
    if (api && api->log)
        api->log(RUI_LOG_INFO, "smoke: initializePlugin received HostApi");
}

RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    const RuiHostApi* api = rui::Host();
    if (api && api->log)
        api->log(RUI_LOG_INFO, "smoke: shutdownPlugin called");
}
