-- ============================================================================
-- slam_ins/Plugin.lua — SLAM 惯导可视化（字段映射）
-- ============================================================================

project "slam_ins"
   location "."
   kind "SharedLib"
   language "C++"
   cppdialect "C++20"

   files { "slam_ins.cpp", "../sdk/rui_plugin.h" }

   includedirs
   {
      "../sdk",
      "../../Robot-UI/src/plugin",
      "../../Walnut/vendor/imgui",
      "../../vendor/implot",
      "../../vendor/implot3d",
      "../../vendor/ImGuizmo/src",
      "../../vendor/im3d",
   }

   defines
   {
      "IMGUI_DEFINE_MATH_OPERATORS",
      "ROBOTUI_PLUGIN_HOST_VERSION=\"" .. pluginHostVersion .. "\"",
   }

   links { "rui-imgui-plugin", "rui-implot-plugin", "rui-implot3d-plugin", "rui-imguizmo-plugin", "rui-im3d-plugin" }

   targetdir ("../../plugins/slam_ins/%{cfg.buildcfg}")
   targetname ("slam_ins")
   targetextension ".ruiplug"
   implibdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir ("../../bin-int/" .. outputdir .. "/slam_ins")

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
