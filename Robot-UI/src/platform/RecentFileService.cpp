// ============================================================================
// File   : Robot-UI/src/platform/RecentFileService.cpp
// Module : Platform / IO
// Brief  : 实现 FileManager 最近文件队列管理、路径换算与脏状态确认
// Details:
//   - 实现 NormalizeRecentPath、AddRecentFile 等，基于 _stricmp 去重并限制上限
//   - 实现 GetExeDir、ToRelativePath 与 ToAbsolutePath，借助 FileService 转换路径
//   - 通过 DeriveKernelPath 推导内核路径，ConfirmDiscardChanges 弹出 Win32 确认框
// ============================================================================
#include "platform/RecentFileService.h"
#include "platform/FileService.h"
#include "core/StringUtil.h"
#include <cctype>
FileManager::FileManager()
{
}

// ----------------------------------------------------------------------------
// 路径规范化与比较
// ----------------------------------------------------------------------------
// 基于可执行文件目录向上三级推导默认 kernel 文件路径
std::string FileManager::DeriveKernelPath() const
{
    return GetExeDir() + "..\\..\\..\\asset\\file\\default.kernel";
}
// 将 UTF-8 路径转换为绝对并词法规范化的统一路径格式
std::string FileManager::NormalizeRecentPath(const std::string& path)
{
    if (path.empty()) return path;
    namespace fs = std::filesystem;
    std::error_code ec;
    // 若绝对路径解析失败则回退到原始 u8path，保证非法或离线路径不崩溃
    fs::path p = fs::absolute(fs::u8path(path), ec);
    if (ec) p = fs::u8path(path);
    return FileService::PathToUtf8(p.lexically_normal());
}
namespace {
    // 按 Windows 大小写不敏感规则比较两个路径是否相同
    bool SameRecentPath(const std::string& a, const std::string& b)
    {
        return _stricmp(a.c_str(), b.c_str()) == 0;
    }
}

// ----------------------------------------------------------------------------
// 最近文件列表维护
// ----------------------------------------------------------------------------
// 将路径去重后置顶插入最近文件列表并截断至 MaxRecentFiles 上限
void FileManager::AddRecentFile(const std::string& path)
{
    if (path.empty()) return;
    const std::string normalized = NormalizeRecentPath(path);
    m_RecentFiles.erase(
        std::remove_if(m_RecentFiles.begin(), m_RecentFiles.end(),
            [&normalized](const std::string& existing) {
                return SameRecentPath(FileManager::NormalizeRecentPath(existing), normalized);
            }),
        m_RecentFiles.end());
    m_RecentFiles.insert(m_RecentFiles.begin(), normalized);
    if ((int)m_RecentFiles.size() > MaxRecentFiles)
        m_RecentFiles.resize(MaxRecentFiles);
}
// 按逆序逐条插入以恢复外部传入的最近文件顺序并完成去重截断
void FileManager::SetRecentFiles(const std::vector<std::string>& files)
{
    m_RecentFiles.clear();
    // 逆序调用 AddRecentFile 可在置顶插入后保持原列表首项仍在最前
    for (auto it = files.rbegin(); it != files.rend(); ++it)
        AddRecentFile(*it);
}
// 从最近文件列表中移除与目标路径等效的所有条目
void FileManager::RemoveRecentFile(const std::string& path)
{
    const std::string normalized = NormalizeRecentPath(path);
    m_RecentFiles.erase(
        std::remove_if(m_RecentFiles.begin(), m_RecentFiles.end(),
            [&normalized](const std::string& existing) {
                return SameRecentPath(FileManager::NormalizeRecentPath(existing), normalized);
            }),
        m_RecentFiles.end());
}

// ----------------------------------------------------------------------------
// 用户确认与路径转换
// ----------------------------------------------------------------------------
// 存在未保存修改时弹出确认框询问用户是否放弃更改
bool FileManager::ConfirmDiscardChanges(const char* title) const
{
    if (!IsAnyDirty())
        return true;
    int result = MessageBoxW(
        GetActiveWindow(),
        L"You have unsaved changes. Do you want to discard them?",
        rui::Utf8ToWide(title ? title : "").c_str(),
        MB_YESNO | MB_ICONWARNING);
    return (result == IDYES);
}
// 获取带末尾反斜杠的可执行文件所在目录 UTF-8 路径
std::string FileManager::GetExeDir()
{
    const std::string dir = FileService::ExeDir();
    return dir.empty() ? std::string() : (dir + "\\");
}
// 将绝对路径转换为相对于可执行文件目录的相对路径，失败时返回原路径
std::string FileManager::ToRelativePath(const std::string& absolutePath)
{
    if (absolutePath.empty()) return absolutePath;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path absPath = fs::absolute(fs::u8path(absolutePath), ec);
    if (ec) return absolutePath;
    fs::path exeDir = fs::absolute(fs::u8path(GetExeDir()), ec);
    if (ec) return absolutePath;
    fs::path relPath = fs::relative(absPath, exeDir, ec);
    if (ec) return absolutePath;
    return FileService::PathToUtf8(relPath);
}
// 将相对路径基于可执行文件目录解析为绝对路径，已是绝对路径则原样返回
std::string FileManager::ToAbsolutePath(const std::string& path)
{
    if (path.empty()) return path;
    namespace fs = std::filesystem;
    fs::path p = fs::u8path(path);
    if (p.is_absolute())
        return path;
    std::error_code ec;
    fs::path exeDir = fs::absolute(fs::u8path(GetExeDir()), ec);
    if (ec) return path;
    fs::path absPath = fs::absolute(exeDir / p, ec);
    if (ec) return path;
    return FileService::PathToUtf8(absPath);
}
