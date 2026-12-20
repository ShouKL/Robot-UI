-- ============================================================================
-- plugins/premake5.lua — 插件独立工作区
-- ----------------------------------------------------------------------------
-- 插件与主程序分开构建：
--   vendor\bin\premake\premake5.exe --file=plugins\premake5.lua vs2026
--   msbuild plugins\RobotUI-Plugins.slnx /p:Configuration=Debug /p:Platform=x64
--
-- 主程序的 premake5.lua 不再包含本文件，构建 Robot-UI 时不会编译插件。
--
-- 每个插件自包含在一个文件夹里：
--   plugins/<name>/Plugin.lua    该插件的工程定义（生成 <name>.vcxproj 到同目录）
--   plugins/<name>/<name>.cpp    源码
--   plugins/<name>/README.md     说明
--
-- 共享依赖（imgui / implot 静态库）放在 plugins/deps，仅供插件链接。
-- ============================================================================

workspace "RobotUI-Plugins"
   architecture "x64"
   configurations { "Debug", "Release", "Dist" }
   startproject "thrust_curve_editor"

   filter "system:windows"
      buildoptions { "/EHsc", "/Zc:preprocessor", "/Zc:__cplusplus" }

   -- bin/<cfg>-<system>-<arch>/plugins     插件产物（宿主从这里加载）
   -- bin-int/<cfg>-<system>-<arch>/<name>  中间文件
   outputdir = "%{cfg.buildcfg}-%{cfg.system}-%{cfg.architecture}"

   -- 插件编译时写入的宿主版本：直接从 Robot-UI/src/core/Version.h 解析，避免两处不同步
   local function readHostVersion()
      local f = io.open(path.getabsolute("../Robot-UI/src/core/Version.h"), "r")
      if not f then return "3.0.1" end
      local content = f:read("*a")
      f:close()
      return content:match('#define%s+ROBOTUI_VERSION%s+"([^"]+)"') or "3.0.1"
   end
   pluginHostVersion = readHostVersion()

   include "deps/premake-deps.lua"

   include "hello_native/Plugin.lua"
   include "chinese_language_pack/Plugin.lua"
   include "ui_theme/Plugin.lua"
   include "thrust_curve_editor/Plugin.lua"
   include "capture/Plugin.lua"
   include "perf_monitor/Plugin.lua"
   include "data_flow_monitor/Plugin.lua"
   include "slam_ins/Plugin.lua"
   include "snippet_library/Plugin.lua"
   include "mavlink/Plugin.lua"
