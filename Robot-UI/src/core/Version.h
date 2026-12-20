// ============================================================================
// File   : Robot-UI/src/core/Version.h
// Module : Core / Version
// Brief  : 集中定义应用元信息、开源仓库链接及语义化版本号编译期宏常量
// Details:
//   - 定义 ROBOTUI_APP_NAME、描述、版权、MIT 许可及 GitHub 仓库与 Wiki 宏
//   - 提供主/次/修订/构建号及 v3.0.1 版本字符串宏常量
// ============================================================================
#ifndef ROBOTUI_CORE_VERSION_H
#define ROBOTUI_CORE_VERSION_H

// ----------------------------------------------------------------------------
// 应用信息与外部链接常量
// ----------------------------------------------------------------------------
#define ROBOTUI_APP_NAME          "Robot UI"
#define ROBOTUI_APP_SLUG          "Robot-UI"
#define ROBOTUI_APP_PUBLISHER     "Robot-UI"
#define ROBOTUI_APP_DESCRIPTION   "Robot configuration, control, simulation, and telemetry platform"
#define ROBOTUI_APP_COPYRIGHT     "(c) 2025-2026 Robot UI Team"
#define ROBOTUI_APP_LICENSE       "MIT License"
#define ROBOTUI_APP_REPO_DISPLAY  "github.com/ShouKL/Robot-UI"
#define ROBOTUI_APP_REPO_URL      "https://github.com/ShouKL/Robot-UI"
#define ROBOTUI_APP_WIKI_DISPLAY  "github.com/ShouKL/Robot-UI/wiki"
#define ROBOTUI_APP_WIKI_URL      "https://github.com/ShouKL/Robot-UI/wiki"

// ----------------------------------------------------------------------------
// 版本号定义
// ----------------------------------------------------------------------------
#define ROBOTUI_VERSION_MAJOR 3
#define ROBOTUI_VERSION_MINOR 0
#define ROBOTUI_VERSION_PATCH 1
#define ROBOTUI_VERSION_BUILD 0

#define ROBOTUI_VERSION         "3.0.1"
#define ROBOTUI_VERSION_DISPLAY "v3.0.1"

#endif
