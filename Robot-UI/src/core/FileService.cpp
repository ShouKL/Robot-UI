// ==========================================================================
// FileService.cpp — 工作区文件操作实现（原子写 / 改名 / 删除 / 回收站）
// ==========================================================================
#include "FileService.h"
#include "..\io\AtomicFile.h"

#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

bool FileService::CreateText(const std::filesystem::path& path, const std::string& text)
{
    return atomicfile::WriteText(path, text);
}

bool FileService::WriteText(const std::filesystem::path& path, const std::string& text)
{
    return atomicfile::WriteText(path, text);
}

bool FileService::Rename(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
}

bool FileService::Delete(const std::filesystem::path& path)
{
    std::error_code ec;
    return std::filesystem::remove(path, ec);
}

bool FileService::Recycle(const std::filesystem::path& path)
{
#ifdef _WIN32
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
