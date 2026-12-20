// ============================================================================
// File   : Robot-UI/src/platform/FileService.h
// Module : Platform / IO
// Brief  : 声明静态文件读写、路径转换与目录查询工具类
// Details:
//   - 定义 FileService 类，封装文本创建、写入与读取（含抛异常重载）静态接口
//   - 提供文件重命名、删除、移入回收站及获取可执行文件目录 ExeDir 接口
//   - 内联实现 PathToUtf8，将 std::filesystem::path 转为 UTF-8 字符串
// ============================================================================
#pragma once

#include <filesystem>
#include <string>

// 提供静态文件读写、原子写入、回收站删除及可执行目录查询工具
class FileService
{
public:

    // ----------------------------------------------------------------------------
    // 静态文件操作接口
    // ----------------------------------------------------------------------------
    static bool CreateText(const std::filesystem::path& path, const std::string& text);
    static bool WriteText(const std::filesystem::path& path, const std::string& text);
    static bool ReadText(const std::filesystem::path& path, std::string& out);
    static std::string ReadTextOrThrow(const std::string& utf8Path);
    static std::string ReadTextOrThrow(const std::filesystem::path& path);
    static bool Rename(const std::filesystem::path& from, const std::filesystem::path& to);
    static bool Delete(const std::filesystem::path& path);
    static bool Recycle(const std::filesystem::path& path);

    // ----------------------------------------------------------------------------
    // 路径辅助函数
    // ----------------------------------------------------------------------------
    static std::string ExeDir();

    // 将 std::filesystem::path 统一转换为 UTF-8 编码的 std::string
    static inline std::string PathToUtf8(const std::filesystem::path& path)
    {
        const auto u8 = path.u8string();
        return std::string(u8.begin(), u8.end());
    }
};
