// ============================================================================
// File   : Robot-UI/src/runtime/bus/TelemetryStore.h
// Module : Runtime / Bus
// Brief  : 定义线程安全的遥测标量键值存储及全局共享实例入口
// Details:
//   - 声明 telemetry::Store 类，使用 std::mutex 保护遥测键值表、时间戳与帧计数
//   - 提供 Update()、Get()、Snapshot()、HasData()、AgeSeconds() 及 Clear() 方法
//   - 提供内联函数 telemetry::Shared() 返回全局共享的 Store 单例引用
// ============================================================================
#pragma once

#include <chrono>
#include <map>
#include <mutex>
#include <string>
// 提供线程安全的遥测键值缓存与帧更新时效查询
namespace telemetry
{
    // 互斥锁保护的遥测数据存储，维护最新键值映射、时间戳与帧计数
    class Store
    {
    public:
        using Clock = std::chrono::steady_clock;

        // ----------------------------------------------------------------------------
        // 线程安全读写与统计接口
        // ----------------------------------------------------------------------------
        // 合并写入本帧遥测键值对并更新时间戳与总帧数
        void Update(const std::map<std::string, double>& values)
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            for (const auto& kv : values)
                m_Values[kv.first] = kv.second;
            m_LastUpdate = Clock::now();
            ++m_FrameCount;
        }
        // 按名称读取最新遥测数值，未命中时返回 false
        bool Get(const std::string& name, double& out) const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            auto it = m_Values.find(name);
            if (it == m_Values.end())
                return false;
            out = it->second;
            return true;
        }
        // 返回当前全部遥测键值对的线程安全拷贝快照
        std::map<std::string, double> Snapshot() const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            return m_Values;
        }
        bool  HasData() const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            return m_FrameCount > 0;
        }
        // 计算距上次遥测更新经过的秒数，尚未收到数据时返回 -1
        double AgeSeconds() const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (m_FrameCount == 0)
                return -1.0;
            return std::chrono::duration<double>(Clock::now() - m_LastUpdate).count();
        }
        long long FrameCount() const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            return m_FrameCount;
        }
        // 清空全部已缓存的遥测键值对并归零帧计数
        void Clear()
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Values.clear();
            m_FrameCount = 0;
        }
    private:
        mutable std::mutex            m_Mutex;
        std::map<std::string, double> m_Values;
        Clock::time_point             m_LastUpdate{};
        long long                     m_FrameCount = 0;
    };

    // ----------------------------------------------------------------------------
    // 全局共享实例
    // ----------------------------------------------------------------------------
    // 获取进程内全局共享的遥测数据存储单例
    inline Store& Shared()
    {
        static Store store;
        return store;
    }
}
