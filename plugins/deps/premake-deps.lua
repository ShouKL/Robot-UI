-- ============================================================================
-- plugins/deps/premake-deps.lua — 插件专用静态库
-- ----------------------------------------------------------------------------
-- 插件与宿主共享同一个 ImGuiContext，因此必须用同一份 ImGui / ImPlot 源码编译。
-- Windows 上 DLL 无法从 EXE 隐式导入符号，所以这里为插件单独建静态库，
-- 由插件工程以 ProjectReference 方式链接。
-- ============================================================================

project "rui-imgui-plugin"
   location "."
   kind "StaticLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "../../Walnut/vendor/imgui/imgui.cpp",
      "../../Walnut/vendor/imgui/imgui_draw.cpp",
      "../../Walnut/vendor/imgui/imgui_tables.cpp",
      "../../Walnut/vendor/imgui/imgui_widgets.cpp",
      "../../Walnut/vendor/imgui/imstb_rectpack.h",
      "../../Walnut/vendor/imgui/imstb_textedit.h",
      "../../Walnut/vendor/imgui/imstb_truetype.h",
   }

   includedirs { "../../Walnut/vendor/imgui" }
   defines { "IMGUI_DEFINE_MATH_OPERATORS" }

   targetdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir    ("../../bin-int/" .. outputdir .. "/rui-imgui-plugin")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }

   -- 与插件工程保持同一 CRT，否则跨模块分配/释放会踩堆（LNK4098）
   filter "configurations:Debug"
      runtime "Debug"
      symbols "On"

   filter "configurations:Release"
      runtime "Release"
      optimize "On"
      symbols "On"

   filter "configurations:Dist"
      runtime "Release"
      optimize "On"
      symbols "Off"

-- ---------------------------------------------------------------------------
-- 供插件链接的 ImPlot3D / ImGuizmo / im3d 静态库（与宿主编译选项一致）
-- 注意：DLL 无法从 EXE 隐式导入符号，所以插件要能用到这些库，必须像
-- ImGui / ImPlot 一样单独编译进插件侧。
-- ---------------------------------------------------------------------------
project "rui-implot3d-plugin"
   location "."
   kind "StaticLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "../../vendor/implot3d/implot3d.cpp",
      "../../vendor/implot3d/implot3d_items.cpp",
      "../../vendor/implot3d/implot3d_meshes.cpp",
   }

   includedirs { "../../Walnut/vendor/imgui", "../../vendor/implot3d" }
   defines { "IMGUI_DEFINE_MATH_OPERATORS" }

   targetdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir    ("../../bin-int/" .. outputdir .. "/rui-implot3d-plugin")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }

   filter "configurations:Debug"
      runtime "Debug"
      symbols "On"

   filter "configurations:Release"
      runtime "Release"
      optimize "On"
      symbols "On"

   filter "configurations:Dist"
      runtime "Release"
      optimize "On"
      symbols "Off"

project "rui-imguizmo-plugin"
   location "."
   kind "StaticLib"
   language "C++"
   cppdialect "C++20"

   files { "../../vendor/ImGuizmo/src/ImGuizmo.cpp" }

   includedirs { "../../Walnut/vendor/imgui", "../../vendor/ImGuizmo/src" }
   defines { "IMGUI_DEFINE_MATH_OPERATORS" }

   targetdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir    ("../../bin-int/" .. outputdir .. "/rui-imguizmo-plugin")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }

   filter "configurations:Debug"
      runtime "Debug"
      symbols "On"

   filter "configurations:Release"
      runtime "Release"
      optimize "On"
      symbols "On"

   filter "configurations:Dist"
      runtime "Release"
      optimize "On"
      symbols "Off"

project "rui-im3d-plugin"
   location "."
   kind "StaticLib"
   language "C++"
   cppdialect "C++20"

   files { "../../vendor/im3d/im3d.cpp" }

   includedirs { "../../Walnut/vendor/imgui", "../../vendor/im3d" }
   defines { "IMGUI_DEFINE_MATH_OPERATORS" }

   targetdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir    ("../../bin-int/" .. outputdir .. "/rui-im3d-plugin")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }

   filter "configurations:Debug"
      runtime "Debug"
      symbols "On"

   filter "configurations:Release"
      runtime "Release"
      optimize "On"
      symbols "On"

   filter "configurations:Dist"
      runtime "Release"
      optimize "On"
      symbols "Off"

-- ---------------------------------------------------------------------------
-- 供插件链接的 ImPlot 静态库（必须与宿主编译 implot.cpp 的选项一致）
-- ---------------------------------------------------------------------------
project "rui-implot-plugin"
   location "."
   kind "StaticLib"
   language "C++"
   cppdialect "C++20"

   files
   {
      "../../vendor/implot/implot.cpp",
      "../../vendor/implot/implot_items.cpp",
   }

   includedirs { "../../Walnut/vendor/imgui", "../../vendor/implot" }
   defines { "IMGUI_DEFINE_MATH_OPERATORS" }

   targetdir ("../../bin-int/" .. outputdir .. "/lib")
   objdir    ("../../bin-int/" .. outputdir .. "/rui-implot-plugin")

   filter "system:windows"
      systemversion "latest"
      buildoptions { "/utf-8" }

   filter "configurations:Debug"
      runtime "Debug"
      symbols "On"

   filter "configurations:Release"
      runtime "Release"
      optimize "On"
      symbols "On"

   filter "configurations:Dist"
      runtime "Release"
      optimize "On"
      symbols "Off"
