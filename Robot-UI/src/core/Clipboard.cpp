#include "Clipboard.h"
#include "imgui.h"
#include <yaml-cpp/yaml.h>

namespace clipboard
{
    void Set(const std::string& text)
    {
        if (!text.empty())
            ImGui::SetClipboardText(text.c_str());
    }

    std::string Get()
    {
        const char* text = ImGui::GetClipboardText();
        return (text && *text) ? std::string(text) : std::string();
    }

    std::string TypeOf(const std::string& yaml)
    {
        if (yaml.empty())
            return {};
        try
        {
            const YAML::Node root = YAML::Load(yaml);
            return root.IsMap() && root["type"] ? root["type"].as<std::string>() : std::string();
        }
        catch (...) { return {}; }
    }

    bool IsType(const std::string& yaml, const char* type)
    {
        return type && *type && TypeOf(yaml) == type;
    }

    std::string GetTyped(const char* type)
    {
        const std::string text = Get();
        if (text.empty() || !type || !*type)
            return {};
        return TypeOf(text) == type ? text : std::string();
    }
}
