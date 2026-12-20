// ============================================================================
// File   : Robot-UI/src/core/ServiceLocator.h
// Module : Core / Service
// Brief  : 轻量级服务关闭回调管理器，集中注册并在退出时统一清理
// Details:
//   - 定义 ServiceManager 类，以 m_Services 向量有序保存服务名称与关闭回调
//   - Add 追加注册服务，Shutdown 依次执行有效回调并清空列表
// ============================================================================
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

// 轻量级服务生命周期管理器，统一登记并触发模块退出清理回调
class ServiceManager
{
public:

    // ----------------------------------------------------------------------------
    // 服务注册与生命周期管理
    // ----------------------------------------------------------------------------
    // 按调用顺序登记具名服务及其退出清理回调函数
    void Add(std::string name, std::function<void()> shutdown)
    {
        m_Services.emplace_back(std::move(name), std::move(shutdown));
    }

    // 按注册正序依次执行各服务非空关闭回调并清空服务列表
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
