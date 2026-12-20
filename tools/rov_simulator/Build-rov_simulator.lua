-- ============================================================================
-- rov_simulator/Build-rov_simulator.lua — 独立 ROV MuJoCo 仿真器
-- ============================================================================

local THIRD_PARTY = path.getabsolute("vendor/mujoco-4.1.0-windows-x86_64")
if not os.isdir(THIRD_PARTY) then
   THIRD_PARTY = os.getenv("MUJOCO")
end

project "rov_simulator"
   kind "WindowedApp"
   language "C++"
   cppdialect "C++20"

   files
   {
      "main.cpp",
      "rov_simulator.rc",
      "../../Robot-UI/src/model/ProtocolModel.cpp",
      "../../Robot-UI/src/model/ProtocolStream.cpp",
      "../../Walnut/vendor/imgui/backends/imgui_impl_glfw.cpp",
      "../../Walnut/vendor/imgui/backends/imgui_impl_opengl3.cpp",
   }

   includedirs
   {
      "../../Robot-UI/src",
      "../../Robot-UI/src/model",
      "../../Walnut/vendor/glfw/include",
      "../../Walnut/vendor/yaml-cpp/include",
      "../../Walnut/vendor/imgui",
      "../../Walnut/vendor/imgui/backends",
      "../../Walnut/vendor/stb_image",
      "../../vendor/ImTerm/example/external/SFML/extlibs/headers/stb_image",
      THIRD_PARTY .. "/include",
   }

   local gst = os.getenv("GSTREAMER")
   if gst then
      includedirs
      {
         gst .. "/include/gstreamer-1.0",
         gst .. "/include/glib-2.0",
         gst .. "/lib/glib-2.0/include",
      }
   end

   externalincludedirs
   {
      "../../Walnut/vendor/glfw/include",
      "../../Walnut/vendor/yaml-cpp/include",
      "../../Walnut/vendor/imgui",
      "../../Walnut/vendor/imgui/backends",
      "../../Walnut/vendor/stb_image",
      "../../vendor/ImTerm/example/external/SFML/extlibs/headers/stb_image",
      THIRD_PARTY .. "/include",
   }

   links
   {
      "ImGui",
      "GLFW",
      "yaml-cpp",
      THIRD_PARTY .. "/lib/mujoco.lib",
      "opengl32.lib",
      "ws2_32.lib",
   }

   if gst then
      links
      {
         gst .. "/lib/gstreamer-1.0.lib",
         gst .. "/lib/gstapp-1.0.lib",
         gst .. "/lib/gstrtspserver-1.0.lib",
         gst .. "/lib/gstrtsp-1.0.lib",
         gst .. "/lib/glib-2.0.lib",
         gst .. "/lib/gobject-2.0.lib",
      }
   end

   -- 与主程序隔离：产物留在仿真器自己的目录，不放进主程序 bin/
   targetdir ("bin/" .. outputdir)
   objdir ("obj/" .. outputdir)

   postbuildcommands
   {
      'copy /Y "' .. THIRD_PARTY .. '\\bin\\mujoco.dll" "%{cfg.targetdir}"',
   }

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }
      defines { "_CRT_SECURE_NO_WARNINGS", "YAML_CPP_STATIC_DEFINE" }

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





