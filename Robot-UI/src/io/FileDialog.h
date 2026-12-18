#pragma once
// ==========================================================================
// FileDialog.h — 系统文件/文件夹对话框
// --------------------------------------------------------------------------
// 从 FileManager 里拆出来：FileManager 只管路径模型与最近文件，
// Win32 对话框（commdlg/shlobj）只在这里出现。
// 返回值均为 UTF-8 路径；用户取消返回空串。
// ==========================================================================
#include <string>

namespace filedialog
{
    // 打开文件；filter 形如 "Projects (*.rbt)\0*.rbt\0All (*.*)\0*.*\0"
    std::string Open(const char* filter = nullptr);
    // 另存为；defaultExt 不带点（如 "rbt"）
    std::string Save(const char* filter = nullptr, const char* defaultExt = "rbt");
    // 选择文件夹；initialDir 为 UTF-8，空则用默认位置
    std::string PickFolder(const char* title, const std::string& initialDir = {});
} // namespace filedialog
