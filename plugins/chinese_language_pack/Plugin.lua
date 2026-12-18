-- ============================================================================
-- chinese_language_pack/Plugin.lua — 简体中文语言包工程
-- ============================================================================

project "chinese_language_pack"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files { "chinese_language_pack.cpp", "../sdk/rui_plugin.h" }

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

   targetdir ("../../plugins/chinese_language_pack/%{cfg.buildcfg}")
   targetname ("chinese_language_pack")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/chinese_language_pack")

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
