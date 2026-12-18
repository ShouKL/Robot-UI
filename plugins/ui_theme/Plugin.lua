-- ============================================================================
-- ui_theme/Plugin.lua — 界面风格插件工程
-- ----------------------------------------------------------------------------
-- 产物：plugins/ui_theme/<cfg>/ui_theme.ruiplug
-- 选择结果：plugins/ui_theme/data/theme.yaml
-- ============================================================================

local pluginDir = "../../plugins/ui_theme"

project "ui_theme"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "ui_theme.cpp",
      "../sdk/rui_plugin.h",
   }

   includedirs
   {
      "../sdk",
      "../../Robot-UI/src/plugin",
      "../../Walnut/vendor/imgui",
      "../../vendor/implot",
   }

   defines
   {
      "IMGUI_DEFINE_MATH_OPERATORS",
      "ROBOTUI_PLUGIN_HOST_VERSION=\"" .. pluginHostVersion .. "\"",
   }

   links { "rui-imgui-plugin", "rui-implot-plugin" }

   targetdir (pluginDir .. "/%{cfg.buildcfg}")
   targetname ("ui_theme")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/ui_theme")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }

   filter "configurations:Debug"
      defines { "WL_DEBUG" }
      runtime "Debug"
      symbols "On"

   filter "configurations:Release"
      defines { "WL_RELEASE" }
      runtime "Release"
      optimize "On"
      symbols "On"

   filter "configurations:Dist"
      defines { "WL_DIST" }
      runtime "Release"
      optimize "On"
      symbols "Off"
