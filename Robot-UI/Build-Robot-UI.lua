project "Robot-UI"
   kind "ConsoleApp"
   language "C++"
   cppdialect "C++20"
   targetdir "bin/%{cfg.buildcfg}"
   staticruntime "off"

   files { "src/**.h", "src/**.cpp",
           "../vendor/imgui-node-editor/crude_json.cpp",
           "../vendor/imgui-node-editor/imgui_canvas.cpp",
           "../vendor/imgui-node-editor/imgui_node_editor.cpp",
           "../vendor/imgui-node-editor/imgui_node_editor_api.cpp",
           "../vendor/implot/implot.cpp",
           "../vendor/implot/implot_items.cpp",
           "../vendor/im3d/im3d.cpp",
           "../vendor/implot3d/implot3d.cpp",
           "../vendor/implot3d/implot3d_items.cpp",
           "../vendor/implot3d/implot3d_meshes.cpp",
           "../vendor/ImGuizmo/src/ImGuizmo.cpp",
           "../asset/file/icon.rc" }


   OPENCV = os.getenv("OPENCV")
   GSTREAMER = os.getenv("GSTREAMER")

   IncludeDir = IncludeDir or {}
   IncludeDir["OpenCV"] = "%{OPENCV}/include"
   IncludeDir["GStreamer"] = "%{GSTREAMER}/include"
   IncludeDir["NodeEditor"] = "../vendor/imgui-node-editor"
   IncludeDir["ImPlot"] = "../vendor/implot"
   
   LibraryDir = LibraryDir or {}
   LibraryDir["OpenCV"] = "%{OPENCV}/x64/vc16/lib"
   LibraryDir["GStreamer"] = "%{GSTREAMER}/lib"

   -- 第三方头一律走 external include（/external:I + /external:W0）：
   -- OpenCV / GStreamer / Vulkan / Walnut 自身的告警不再算到本项目头上，
   -- 否则 Code Analysis 会刷出成百条 cv::AutoBuffer、cvflann 之类的提示。
   includedirs
   {
      "src",
   }

   externalincludedirs
   {
      "../Walnut/vendor/imgui",
      "../Walnut/vendor/glfw/include",
      "../Walnut/vendor/glm",
      "../Walnut/vendor/yaml-cpp/include",
      "../Walnut/vendor/spdlog/include",

      "../Walnut/Walnut/Platform/GUI",
      "../Walnut/Walnut/Source",

      "../vendor/ImTerm/include",

      "%{IncludeDir.VulkanSDK}",
      "%{IncludeDir.OpenCV}",
      "%{IncludeDir.GStreamer}/gstreamer-1.0",
      "%{IncludeDir.GStreamer}/glib-2.0",
      "%{LibraryDir.GStreamer}/glib-2.0/include",

      "%{IncludeDir.NodeEditor}",
      "%{IncludeDir.ImPlot}",
      "../vendor/im3d",
      "../vendor/implot3d",
      "../vendor/ImGuizmo/src",
   }

   links
   {
      "Walnut"
   }

   links
   {
      "../Walnut/vendor/yaml-cpp/bin/" .. outputdir .. "/yaml-cpp/yaml-cpp.lib",
      "%{LibraryDir.GStreamer}/gstreamer-1.0.lib",
      "%{LibraryDir.GStreamer}/glib-2.0.lib",
      "%{LibraryDir.GStreamer}/gobject-2.0.lib",
      "%{LibraryDir.GStreamer}/gstapp-1.0.lib",
      "ntdll.lib",
      "bcrypt.lib",
      "userenv.lib"
   }

   targetdir ("../bin/" .. outputdir .. "/%{prj.name}")
   objdir ("../bin-int/" .. outputdir .. "/%{prj.name}")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8", "/analyze:external-" }
   -- vendor（spdlog/fmt）的 CppCoreCheck 提示不计入本项目
   disablewarnings { "26495", "26498", "26800" }
      linkoptions { "/STACK:8388608" }
      defines { "WL_PLATFORM_WINDOWS", "YAML_CPP_STATIC_DEFINE", "_CRT_SECURE_NO_WARNINGS", "_SILENCE_CXX20_U8PATH_DEPRECATION_WARNING" }
      -- 第三方头不产生告警，也不参与 Code Analysis
      externalwarnings "Off"

   filter "configurations:Debug"
      defines { "WL_DEBUG" }
      runtime "Debug"
      symbols "On"
      links
      {
         "%{LibraryDir.OpenCV}/opencv_world4120d.lib",
      }

   filter "configurations:Release"
      defines { "WL_RELEASE" }
      runtime "Release"
      optimize "On"
      symbols "On"
      links
      {
         "%{LibraryDir.OpenCV}/opencv_world4120.lib",
      }

   filter "configurations:Dist"
      kind "WindowedApp"
      defines { "WL_DIST" }
      runtime "Release"
      optimize "On"
      symbols "Off"
      links
      {
         "%{LibraryDir.OpenCV}/opencv_world4120.lib",
      }
