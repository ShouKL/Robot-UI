// ============================================================================
// File   : Robot-UI/src/ui/common/Style.h
// Module : UI / Common
// Brief  : 声明 UI 样式初始化入口 ApplyDefaultStyle 并引入 SDK UI 与国际化头文件
// Details:
//   - 在 UI 命名空间内通过 using namespace rui::ui 导出插件 SDK 界面组件
//   - 声明全局样式应用函数 UI::ApplyDefaultStyle()
//   - 引入 rui_ui.h 与 core/I18nService.h 供上层 UI 模块统一包含
// ============================================================================
#pragma once

#include "..\..\..\..\plugins\sdk\rui_ui.h"

// ----------------------------------------------------------------------------
// UI 公共样式接口
// ----------------------------------------------------------------------------
// 导出插件 SDK 界面类型并声明全局默认样式应用函数
namespace UI
{
	// 将 rui::ui 命名空间符号引入 UI 供上层界面代码统一引用
	using namespace rui::ui;
	// 初始化并应用应用程序默认的 ImGui 主题配色与布局样式
	void ApplyDefaultStyle();
}
#include "core/I18nService.h"
