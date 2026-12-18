#pragma once
// ==========================================================================
// WorkspaceModel.h — 当前工作区的唯一已解析模型
// --------------------------------------------------------------------------
// App 打开工作区时只在这里 Load 一次；其他服务/面板按需读取，
// 不再各自 project::Model::Load(path)。
// ==========================================================================
#include "..\model\Project.h"
#include <string>

class WorkspaceModel
{
public:
    bool Load(const std::string& path)
    {
        project::Model next;
        if (!next.Load(path))
            return false;
        m_Project = std::move(next);
        m_Path = path;
        return true;
    }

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
