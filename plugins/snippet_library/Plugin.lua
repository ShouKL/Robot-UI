-- ============================================================================
-- snippet_library/Plugin.lua — 片段库插件
-- ----------------------------------------------------------------------------
-- 产物：plugins/snippet_library/<cfg>/snippet_library.ruiplug
-- 数据：plugins/snippet_library/data/snippets/*.yaml
-- ============================================================================

local pluginDir = "../../plugins/snippet_library"

project "snippet_library"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "snippet_library.cpp",
      "../sdk/rui_plugin.h",
      "../sdk/rui_ui.h",
   }

   includedirs
   {
      "../sdk",
      "../../Robot-UI/src/plugin",
      "../../Walnut/vendor/imgui",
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
      links { "user32", "shell32" }

   targetdir (pluginDir .. "/%{cfg.buildcfg}")
   targetname ("snippet_library")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/snippet_library")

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
