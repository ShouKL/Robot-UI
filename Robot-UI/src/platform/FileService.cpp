// ============================================================================
// File   : Robot-UI/src/platform/FileService.cpp
// Module : Platform / IO
// Brief  : 实现 FileService 文件读写、删除、回收站与程序目录查询
// Details:
//   - CreateText、WriteText 委托 atomicfile::WriteText 原子写入
//   - ReadText、ReadTextOrThrow 读取文本，后者失败抛 runtime_error
//   - Rename、Delete、Recycle 与 ExeDir 封装路径及 Win32 文件操作
// ============================================================================
#include "platform/FileService.h"
#include "platform/AtomicFile.h"
#include "core/StringUtil.h"

#include <fstream>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

// ----------------------------------------------------------------------------
// 文本读写接口
// ----------------------------------------------------------------------------
// 通过原子写入方式创建或覆盖文本文件
bool FileService::CreateText(const std::filesystem::path& path, const std::string& text)
{
    return atomicfile::WriteText(path, text);
}

// 以原子写替换方式将文本内容持久化到指定路径
bool FileService::WriteText(const std::filesystem::path& path, const std::string& text)
{
    return atomicfile::WriteText(path, text);
}

// 以二进制模式读取文件全部字节到输出字符串
bool FileService::ReadText(const std::filesystem::path& path, std::string& out)
{
    // 使用二进制模式避免平台换行符自动转换破坏原始内容
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
        return false;
    out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return !in.bad();
}

// 读取文件全部内容，若打开或读取失败则抛出 std::runtime_error
std::string FileService::ReadTextOrThrow(const std::filesystem::path& path)
{
    std::string text;
    if (!ReadText(path, text))
        throw std::runtime_error("Cannot open file: " + PathToUtf8(path));
    return text;
}

// 按 UTF-8 路径读取文件全部内容，失败时抛出异常
std::string FileService::ReadTextOrThrow(const std::string& utf8Path)
{
    return ReadTextOrThrow(std::filesystem::u8path(utf8Path));
}

// ----------------------------------------------------------------------------
// 文件系统操作与路径查询
// ----------------------------------------------------------------------------
// 使用无异常接口重命名或移动文件，返回是否成功
bool FileService::Rename(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
}

// 永久删除指定路径文件并吞掉底层文件系统异常
bool FileService::Delete(const std::filesystem::path& path)
{
    std::error_code ec;
    return std::filesystem::remove(path, ec);
}

// 在 Windows 上优先将文件移入回收站，非 Windows 平台退化为直接删除
bool FileService::Recycle(const std::filesystem::path& path)
{
#ifdef _WIN32
    // SHFileOperationW 要求 pFrom 路径列表以双空字符结尾
    std::wstring from = path.wstring();
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    const int rc = SHFileOperationW(&op);
    return rc == 0 && !op.fAnyOperationsAborted;
#else
    return Delete(path);
#endif
}

// 获取当前可执行文件所在目录的 UTF-8 路径，不含末尾分隔符
std::string FileService::ExeDir()
{
#ifdef _WIN32
    wchar_t buf[4096] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0)
        return {};
    std::wstring ws(buf, n);
    const size_t pos = ws.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::string() : rui::WideToUtf8(ws.substr(0, pos));
#else
    return {};
#endif
}
