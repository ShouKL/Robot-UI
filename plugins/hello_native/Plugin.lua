-- ============================================================================
-- hello_native/Plugin.lua — 最小示例插件工程
-- ============================================================================

project "hello_native"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files { "hello_native.cpp", "../sdk/rui_plugin.h" }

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

   targetdir ("../../plugins/hello_native/%{cfg.buildcfg}")
   targetname ("hello_native")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/hello_native")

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
