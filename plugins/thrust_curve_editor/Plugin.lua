-- ============================================================================
-- thrust_curve_editor/Plugin.lua — 推力曲线编辑器插件工程
-- ----------------------------------------------------------------------------
-- 产物直接落在仓库的 plugins/thrust_curve_editor/<cfg>/ 下：
--   plugins/thrust_curve_editor/Debug/thrust_curve_editor.ruiplug
--   plugins/thrust_curve_editor/Release/thrust_curve_editor.ruiplug
-- 与 README、data/ 组成一个自包含的插件文件夹；宿主按自身配置挑对应子目录。
-- ============================================================================

local pluginDir = "../../plugins/thrust_curve_editor"

project "thrust_curve_editor"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "thrust_curve_editor.cpp",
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
   targetname ("thrust_curve_editor")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/thrust_curve_editor")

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
