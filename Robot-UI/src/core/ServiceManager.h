#pragma once
// ==========================================================================
// ServiceManager.h — 后台服务的统一生命周期
// ==========================================================================
#include <functional>
#include <string>
#include <utility>
#include <vector>

class ServiceManager
{
public:
    void Add(std::string name, std::function<void()> shutdown)
    {
        m_Services.emplace_back(std::move(name), std::move(shutdown));
    }

    void Shutdown()
    {
        for (auto& s : m_Services)
            if (s.second)
                s.second();
        m_Services.clear();
    }

private:
    std::vector<std::pair<std::string, std::function<void()>>> m_Services;
};
