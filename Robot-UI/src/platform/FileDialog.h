// ============================================================================
// File   : Robot-UI/src/platform/FileDialog.h
// Module : Platform / Dialog
// Brief  : 声明 filedialog 命名空间下的文件与文件夹选择接口
// Details:
//   - 声明 Open 与 Save 接口，支持过滤器及默认扩展名 rbt
//   - 声明 PickFolder 接口，按标题与可选初始目录返回路径
// ============================================================================
#pragma once

#include <string>

// 封装跨平台文件打开、保存与目录选择的阻塞式系统对话框接口
namespace filedialog
{
    // 弹出打开文件对话框，取消时返回空字符串，filter 需以双空字符结尾
    std::string Open(const char* filter = nullptr);
    // 弹出保存文件对话框，支持指定默认扩展名，取消时返回空字符串
    std::string Save(const char* filter = nullptr, const char* defaultExt = "rbt");
    // 弹出目录选择对话框并可指定初始定位目录，取消时返回空字符串
    std::string PickFolder(const char* title, const std::string& initialDir = {});
}
