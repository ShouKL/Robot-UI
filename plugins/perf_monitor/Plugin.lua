local pluginDir = "../../plugins/perf_monitor"

project "perf_monitor"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files { "perf_monitor.cpp", "../sdk/rui_plugin.h", "../sdk/rui_ui.h" }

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

   links { "rui-imgui-plugin" }

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }
      links { "user32", "psapi" }

   targetdir (pluginDir .. "/%{cfg.buildcfg}")
   targetname ("perf_monitor")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/perf_monitor")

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
