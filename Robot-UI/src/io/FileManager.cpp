// ==========================================================================
// FileManager.cpp — 文件路径与最近文件管理
// ==========================================================================
#include "FileManager.h"
#include <cctype>
FileManager::FileManager()
{
}
// ---- .kernel 路径推导 ----
std::string FileManager::DeriveKernelPath() const
{
    return GetExeDir() + "..\\..\\..\\asset\\file\\default.kernel";
}
// ---- 最近文件 ----
// 同一文件可能以 "..\..\x.rbt"、绝对路径、大小写不同的形式出现，
// 统一成「绝对路径 + 去掉 ..」再比较，避免列表里出现重复项。
std::string FileManager::NormalizeRecentPath(const std::string& path)
{
    if (path.empty()) return path;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(path), ec);
    if (ec) p = fs::path(path);
    return p.lexically_normal().string();
}
namespace {
    // Windows 路径大小写不敏感
    bool SameRecentPath(const std::string& a, const std::string& b)
    {
        return _stricmp(a.c_str(), b.c_str()) == 0;
    }
} // namespace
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
    // 存规范化后的路径，顺带让 tooltip 显示干净的绝对路径
    m_RecentFiles.insert(m_RecentFiles.begin(), normalized);
    if ((int)m_RecentFiles.size() > MaxRecentFiles)
        m_RecentFiles.resize(MaxRecentFiles);
}
void FileManager::SetRecentFiles(const std::vector<std::string>& files)
{
    m_RecentFiles.clear();
    // 逆序插入：每个都放到列表头部，最终顺序与入参一致
    for (auto it = files.rbegin(); it != files.rend(); ++it)
        AddRecentFile(*it);
}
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
// ---- 关闭确认 ----
bool FileManager::ConfirmDiscardChanges(const char* title) const
{
    if (!IsAnyDirty())
        return true;
    int result = MessageBoxA(
        GetActiveWindow(),
        "You have unsaved changes. Do you want to discard them?",
        title,
        MB_YESNO | MB_ICONWARNING);
    return (result == IDYES);
}
// ---- 工具 ----
std::string FileManager::GetExeDir()
{
    char exePath[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, exePath, sizeof(exePath));
    size_t pos = std::string(exePath).find_last_of("\\/");
    if (pos != std::string::npos)
        return std::string(exePath).substr(0, pos + 1);
    return "";
}
// ---- 路径便携化 ----
std::string FileManager::ToRelativePath(const std::string& absolutePath)
{
    if (absolutePath.empty()) return absolutePath;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path absPath = fs::absolute(fs::path(absolutePath), ec);
    if (ec) return absolutePath; // 无法解析，保持原样
    fs::path exeDir = fs::absolute(fs::path(GetExeDir()), ec);
    if (ec) return absolutePath;
    // 计算相对路径，如果失败（如不同盘符）则保持原样
    fs::path relPath = fs::relative(absPath, exeDir, ec);
    if (ec) return absolutePath;
    return relPath.string();
}
std::string FileManager::ToAbsolutePath(const std::string& path)
{
    if (path.empty()) return path;
    namespace fs = std::filesystem;
    fs::path p(path);
    // 如果已经是绝对路径，直接返回
    if (p.is_absolute())
        return path;
    // 相对于 exe 目录解析为绝对路径
    std::error_code ec;
    fs::path exeDir = fs::absolute(fs::path(GetExeDir()), ec);
    if (ec) return path;
    fs::path absPath = fs::absolute(exeDir / p, ec);
    if (ec) return path;
    return absPath.string();
}