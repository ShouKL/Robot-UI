// 冒烟测试用插件：不依赖 ImGui，只验证 ABI 契约
#include "rui_plugin.h"
#include "../../Robot-UI/src/core/Version.h"

RUI_PLUGIN_SETUP("Smoke Test", "ci", "ABI check only", ROBOTUI_VERSION)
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
