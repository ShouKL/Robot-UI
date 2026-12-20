// ============================================================================
// File   : Robot-UI/src/platform/RecentFileService.h
// Module : Platform / IO
// Brief  : 声明管理工程路径、脏标记及最近打开文件列表的 FileManager 类
// Details:
//   - 声明 FileManager 类，维护 m_RobotPath 与机器人/内核脏状态标记读写接口
//   - 提供 AddRecentFile、RemoveRecentFile 等接口管理最多 10 条最近文件记录
//   - 声明 ConfirmDiscardChanges 及 GetExeDir、相对/绝对路径静态转换方法
// ============================================================================
#pragma once

#include "core/Core.h"
#include <filesystem>
// 管理当前工程路径、脏状态标记及最近打开文件历史记录
class FileManager
{
public:
    FileManager();
    ~FileManager() = default;

    // ----------------------------------------------------------------------------
    // 工程路径与脏状态管理
    // ----------------------------------------------------------------------------
    const std::string& GetRobotPath()  const { return m_RobotPath; }
    void  SetRobotPath(const std::string& path) { m_RobotPath = path; }
    bool  HasRobotPath() const { return !m_RobotPath.empty(); }
    std::string DeriveKernelPath() const;
    bool IsRobotDirty()  const { return m_RobotDirty; }
    bool IsKernelDirty() const { return m_KernelDirty; }
    bool IsAnyDirty()    const { return m_RobotDirty || m_KernelDirty; }
    void MarkRobotDirty() { m_RobotDirty = true; }
    void MarkKernelDirty() { m_KernelDirty = true; }
    void MarkRobotClean() { m_RobotDirty = false; }
    void MarkKernelClean() { m_KernelDirty = false; }

    // ----------------------------------------------------------------------------
    // 最近文件历史管理
    // ----------------------------------------------------------------------------
    static constexpr int MaxRecentFiles = 10;
    const std::vector<std::string>& GetRecentFiles() const { return m_RecentFiles; }
    void AddRecentFile(const std::string& path);
    void ClearRecentFiles() { m_RecentFiles.clear(); }
    void RemoveRecentFile(const std::string& path);
    void SetRecentFiles(const std::vector<std::string>& files);
    static std::string NormalizeRecentPath(const std::string& path);
    void SetRobotDirty(bool v) { m_RobotDirty = v; }
    void SetKernelDirty(bool v) { m_KernelDirty = v; }

    // ----------------------------------------------------------------------------
    // 交互确认与路径转换
    // ----------------------------------------------------------------------------
    bool ConfirmDiscardChanges(const char* title = "Unsaved Changes") const;
    static std::string GetExeDir();
    static std::string ToRelativePath(const std::string& absolutePath);
    static std::string ToAbsolutePath(const std::string& path);
private:

    // ----------------------------------------------------------------------------
    // 内部状态成员
    // ----------------------------------------------------------------------------
    std::string m_RobotPath;
    bool m_RobotDirty = false;
    bool m_KernelDirty = false;
    std::vector<std::string> m_RecentFiles;
};
