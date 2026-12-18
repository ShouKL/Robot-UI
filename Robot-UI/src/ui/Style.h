#pragma once
// ==========================================================================
// Style.h — 宿主侧界面风格 + 文案翻译
// --------------------------------------------------------------------------
// 语义色 / 度量统一由 plugins/sdk/rui_ui.h 提供（插件也用同一份），
// 这里只补充宿主独有的「默认风格」。
// UI::Color::*           ← 转发到 rui::ui::Color（跟随 ImGuiStyle）
// UI::Metrics::*         ← 转发到 rui::ui::Metrics（跟随字号）
// UI::ApplyDefaultStyle  ← 主程序唯一的默认风格（插件停用时回退）
// ==========================================================================
#include "..\..\..\plugins\sdk\rui_ui.h"
namespace UI
{
	using namespace rui::ui;
    // 主程序唯一的默认风格（Walnut Hazel + 启动几何参数）
	void ApplyDefaultStyle();
} // namespace UI
// 文案翻译（实现已下沉到 core/I18n.h，这里保持包含以便旧代码无感）
#include "..\core\I18n.h"
