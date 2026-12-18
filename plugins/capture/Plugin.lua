-- ============================================================================
-- capture/Plugin.lua — 截图插件工程
-- ----------------------------------------------------------------------------
-- 产物：plugins/capture/<cfg>/capture.ruiplug
-- 设置：plugins/capture/data/capture.yaml
--
-- 只依赖系统库（User32 / GDI32 / WIC），不含第三方依赖。
-- 抓帧由插件自己做，宿主只提供窗口句柄与面板矩形（ABI v5）。
-- ============================================================================

local pluginDir = "../../plugins/capture"

project "capture"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "capture.cpp",
      "preview.cpp",
      "preview.h",
      "record.cpp",
      "record.h",
      "../sdk/rui_plugin.h",
      "../sdk/rui_ui.h",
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

   links { "rui-imgui-plugin" }

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }
      links { "windowscodecs", "ole32", "user32", "gdi32", "shell32", "d3d11", "dxgi", "mf", "mfplat", "mfreadwrite", "mfuuid" }

   targetdir (pluginDir .. "/%{cfg.buildcfg}")
   targetname ("capture")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/capture")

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

