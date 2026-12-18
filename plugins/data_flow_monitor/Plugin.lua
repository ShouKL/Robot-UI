-- ============================================================================
-- data_flow_monitor/Plugin.lua — 数据流监视（通用 ChannelHub 可视化）
-- ============================================================================

project "data_flow_monitor"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files { "data_flow_monitor.cpp", "../sdk/rui_plugin.h" }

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

   targetdir ("../../plugins/data_flow_monitor/%{cfg.buildcfg}")
   targetname ("data_flow_monitor")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/data_flow_monitor")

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
