// ============================================================================
// File   : plugins/sdk/rui_util.h
// Module : Plugin / SDK
// Brief  : 提供跨平台字符串、环境变量与 Windows UTF-8 路径文件工具
// Details:
//   - 提供 ToLower、Trim 字符串处理及跨平台环境变量读取 GetEnv/HasEnv
//   - Windows 下封装 Utf8ToWide、WideToUtf8 及 OpenUtf8File 宽字符文件打开
//   - 提供 Utf8Path、PathToUtf8 及基于地址定位目录的 ModuleDir/PluginRoot
// ============================================================================
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// RUI 插件公共工具命名空间，提供字符串、环境变量及跨平台路径辅助
namespace rui
{

// ----------------------------------------------------------------------------
// 字符串与环境变量工具
// ----------------------------------------------------------------------------
// 按无符号字节将字符串转为小写，用于不区分大小写匹配
inline std::string ToLower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// 裁剪字符串首尾空格、制表符及回车换行字符
inline std::string Trim(const std::string& s)
{
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos)
        return {};
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// 跨平台读取环境变量值，变量不存在或为空时返回空串
inline std::string GetEnv(const char* name)
{
    if (!name || !*name)
        return {};
#ifdef _WIN32
    char* buf = nullptr;
    size_t len = 0;
    // Windows 下 _dupenv_s 分配的内存需后续显式调用 free 释放
    if (_dupenv_s(&buf, &len, name) != 0 || !buf)
        return {};
    std::string out(buf);
    std::free(buf);
    return out;
#else
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
#endif
}

inline bool HasEnv(const char* name)
{
    return !GetEnv(name).empty();
}

#ifdef _WIN32

// ----------------------------------------------------------------------------
// Windows UTF-8 编码与文件工具
// ----------------------------------------------------------------------------
// 调用 MultiByteToWideChar 将 UTF-8 字符串转为宽字符串
inline std::wstring Utf8ToWide(const std::string& utf8)
{
    if (utf8.empty())
        return {};
    // 先传空目标缓冲探测所需宽字符长度，再分配内存并执行转换
    const int need = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                         static_cast<int>(utf8.size()), nullptr, 0);
    if (need <= 0)
        return {};
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                        static_cast<int>(utf8.size()), out.data(), need);
    return out;
}

// 调用 WideCharToMultiByte 将 UTF-16 宽字符串转为 UTF-8
inline std::string WideToUtf8(const std::wstring& ws)
{
    if (ws.empty())
        return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(),
                                         static_cast<int>(ws.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(),
                        static_cast<int>(ws.size()),
                        out.data(), need, nullptr, nullptr);
    return out;
}

// 将 UTF-8 字符串转为文件系统路径，避免 Windows 窄字符编码乱码
inline std::filesystem::path Utf8Path(const std::string& utf8)
{
    return std::filesystem::path(Utf8ToWide(utf8));
}

inline std::string PathToUtf8(const std::filesystem::path& p)
{
    return WideToUtf8(p.wstring());
}

// 按 UTF-8 路径和宽字符模式打开 C 文件流，失败返回空指针
inline std::FILE* OpenUtf8File(const std::string& utf8Path, const wchar_t* mode)
{
    if (utf8Path.empty() || !mode)
        return nullptr;
    std::FILE* f = nullptr;
    const std::wstring wp = Utf8ToWide(utf8Path);
    if (wp.empty() || _wfopen_s(&f, wp.c_str(), mode) != 0)
        return nullptr;
    return f;
}

// ----------------------------------------------------------------------------
// 模块与插件目录定位
// ----------------------------------------------------------------------------
// 根据代码地址反查所属模块所在目录并返回 UTF-8 路径
inline std::string ModuleDir(const void* anchorAddress)
{
    HMODULE mod = nullptr;
    // 使用 UNCHANGED_REFCOUNT 标志查询句柄，避免增加模块引用计数
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(anchorAddress), &mod) || !mod)
        return {};

    wchar_t buf[4096] = {};
    const DWORD n = GetModuleFileNameW(mod, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])))
        return {};

    std::wstring ws(buf, n);
    const size_t slash = ws.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    ws.resize(slash);
    return WideToUtf8(ws);
}

// 定位插件根目录，若模块位于 Debug、Release 或 Dist 目录则上退一级
inline std::string PluginRoot(const void* anchorAddress)
{
    std::string self = ModuleDir(anchorAddress);
    if (self.empty())
        return {};

    const size_t slash = self.find_last_of("\\/");
    if (slash != std::string::npos)
    {
        const std::string leaf = self.substr(slash + 1);
        if (leaf == "Debug" || leaf == "Release" || leaf == "Dist")
            self.resize(slash);
    }
    return self;
}
#else
inline std::filesystem::path Utf8Path(const std::string& utf8)
{
    return std::filesystem::path(utf8);
}

inline std::string PathToUtf8(const std::filesystem::path& p)
{
    return p.string();
}
#endif

}
