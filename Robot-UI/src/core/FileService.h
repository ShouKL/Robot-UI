#pragma once
// ==========================================================================
// FileService.h — 工作区文件操作唯一入口
// --------------------------------------------------------------------------
// UI 不再直接 ofstream / atomicfile / fs::rename。
// 写入走原子提交；删除进回收站（Windows）；平台细节全部在 .cpp 里。
// ==========================================================================
#include <filesystem>
#include <string>

class FileService
{
public:
    static bool CreateText(const std::filesystem::path& path, const std::string& text);
    static bool WriteText(const std::filesystem::path& path, const std::string& text);
    static bool Rename(const std::filesystem::path& from, const std::filesystem::path& to);
    static bool Delete(const std::filesystem::path& path);
    // 删除到回收站（Windows SHFileOperation）；非 Windows 退化为直接删除
    static bool Recycle(const std::filesystem::path& path);
};
