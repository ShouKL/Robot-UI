// ABI 冒烟测试宿主：直接使用宿主工程里的 Plugin 类，不复制加载逻辑
#include "Plugin.h"
#include "../../Robot-UI/src/core/Version.h"

#include <cstdio>

static void HostLog(int level, const char* message)
{
    std::printf("  [log:%d] %s\n", level, message ? message : "");
}

// 只填日志与数据目录，其余能力本测试不需要
static RuiHostApi MakeHostApi()
{
    RuiHostApi api{};
    api.abi_version  = RUI_PLUGIN_API_VERSION;
    api.struct_size  = (uint32_t)sizeof(RuiHostApi);
    api.host_version = ROBOTUI_VERSION;
    api.log          = &HostLog;
    api.data_dir     = []() -> const char* { return "plugins/tests/bin"; };
    return api;
}

static void RunCase(const char* title, const char* hostVersion)
{
    std::printf("== %s ==\n", title);

    RuiHostApi api = MakeHostApi();

    Plugin plugin("plugins/tests/bin/smoke_plugin.ruiplug");
    if (!plugin.Load())
    {
        std::printf("  Load failed: %s\n", plugin.LastError().c_str());
        return;
    }

    const bool ok = plugin.Initialize(hostVersion, &api, nullptr);
    std::printf("  name=%s author=%s ver=%s init=%d err=%s\n",
                plugin.Name().c_str(), plugin.Author().c_str(),
                plugin.CompatibleVersion().c_str(), (int)ok,
                plugin.LastError().c_str());

    plugin.Shutdown();
    std::printf("  shutdown done\n");
}

int main()
{
    RunCase("normal load (host " ROBOTUI_VERSION ")", ROBOTUI_VERSION);
    RunCase("version mismatch (host 4.0.0, expect refusal)", "4.0.0");
    std::printf("== done ==\n");
    return 0;
}
