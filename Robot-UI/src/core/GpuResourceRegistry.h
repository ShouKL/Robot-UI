// ============================================================================
// File   : Robot-UI/src/core/GpuResourceRegistry.h
// Module : Core / Resource
// Brief  : 线程安全的 GPU 资源释放回调注册表，按注册逆序统一释放资源
// Details:
//   - 定义 GpuResourceRegistry 单例与内部 Entry 结构，维护键名及释放回调
//   - Register 与 Unregister 借助 m_Mutex 互斥锁增删或覆盖条目
//   - ReleaseAll 交换快照后脱离锁，按逆序安全执行各回调以释放资源
// ============================================================================
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <vector>

// 线程安全的 GPU 资源注册表，负责按注册逆序统一销毁资源
class GpuResourceRegistry
{
public:

    // ----------------------------------------------------------------------------
    // 公共注册与销毁接口
    // ----------------------------------------------------------------------------
    // 按唯一 key 注册 GPU 释放回调，重复 key 将覆盖原回调
    static void Register(const std::string& key, std::function<void()> releaseFn)
    {
        if (!releaseFn)
            return;
        auto& self = Instance();
        // 持锁更新已有 key 时保持原位置，避免破坏既定释放顺序
        std::lock_guard<std::mutex> lk(self.m_Mutex);
        for (auto& e : self.m_Entries)
        {
            if (e.key == key)
            {
                e.release = std::move(releaseFn);
                return;
            }
        }
        self.m_Entries.push_back({ key, std::move(releaseFn) });
    }

    // 移除指定 key 的注册项，用于资源已提前手动释放的场景
    static void Unregister(const std::string& key)
    {
        auto& self = Instance();
        std::lock_guard<std::mutex> lk(self.m_Mutex);
        for (auto it = self.m_Entries.begin(); it != self.m_Entries.end(); ++it)
        {
            if (it->key == key)
            {
                self.m_Entries.erase(it);
                return;
            }
        }
    }

    // 在渲染上下文销毁前释放全部已注册 GPU 资源
    static void ReleaseAll()
    {
        std::vector<Entry> snapshot;
        {
            auto& self = Instance();
            std::lock_guard<std::mutex> lk(self.m_Mutex);
            // 锁内交换快照后在锁外执行回调，防止释放函数重入引起死锁
            snapshot.swap(self.m_Entries);
        }
        // 采用 LIFO 逆序调用释放回调，保证依赖对象先于底层上下文销毁
        for (auto it = snapshot.rbegin(); it != snapshot.rend(); ++it)
            if (it->release)
                it->release();
    }

private:

    // ----------------------------------------------------------------------------
    // 内部条目与单例存储
    // ----------------------------------------------------------------------------
    // 保存资源标识 key 与对应 GPU 销毁回调的注册条目
    struct Entry
    {
        std::string key;
        std::function<void()> release;
    };

    // 获取全局唯一注册表实例，依托静态局部变量保证线程安全初始化
    static GpuResourceRegistry& Instance()
    {
        static GpuResourceRegistry inst;
        return inst;
    }

    std::mutex         m_Mutex;
    std::vector<Entry> m_Entries;
};
