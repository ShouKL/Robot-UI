// ============================================================================
// File   : Robot-UI/src/model/WorkspaceModel.h
// Module : Model / Workspace
// Brief  : 定义 WorkspaceModel 工作区模型，管理当前工程状态
// Details:
//   - 内部持有 project::Model 实例与工程文件路径 m_Path
//   - 提供 Load、Clear、IsOpen 及工程只读/可变访问与替换接口
// ============================================================================
#pragma once

#include "model/ProjectModel.h"
#include <string>

// ----------------------------------------------------------------------------
// 工作区模型
// ----------------------------------------------------------------------------
// 管理当前打开的项目模型及对应工程文件路径
class WorkspaceModel
{
public:
    // 从磁盘加载项目，仅在解析成功后更新当前工作区
    bool Load(const std::string& path)
    {
        // 先加载至临时对象再移动赋值，确保加载失败时状态不变
        project::Model next;
        if (!next.Load(path))
            return false;
        m_Project = std::move(next);
        m_Path = path;
        return true;
    }

    // 清空当前项目模型并复位路径状态
    void Clear()
    {
        m_Project = project::Model{};
        m_Path.clear();
    }

    bool IsOpen() const { return !m_Path.empty(); }
    const std::string& Path() const { return m_Path; }
    const project::Model& Project() const { return m_Project; }
    project::Model& MutableProject() { return m_Project; }
    void SetProject(project::Model p, const std::string& path = {}) { m_Project = std::move(p); if (!path.empty()) m_Path = path; }

private:
    project::Model m_Project;
    std::string m_Path;
};
