-- ===========================================================================
-- mavlink/Plugin.lua — MAVLink v2 GCS/telemetry plugin
-- ===========================================================================

project "mavlink"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "mavlink.cpp",
      "generated/mavlink_dictionary.inc",
      "../sdk/rui_plugin.h",
   }

   includedirs
   {
      "../sdk",
      "../../Robot-UI/src/plugin",
      "../../Walnut/vendor/imgui",
      "deps/mavlink_c",
   }

   defines
   {
      "IMGUI_DEFINE_MATH_OPERATORS",
      "ROBOTUI_PLUGIN_HOST_VERSION=\"" .. pluginHostVersion .. "\"",
   }

   links { "rui-imgui-plugin", "rui-implot-plugin", "ws2_32", "comdlg32" }

   targetdir ("../../plugins/mavlink/%{cfg.buildcfg}")
   targetname ("mavlink")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/mavlink")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8", "/bigobj" }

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
