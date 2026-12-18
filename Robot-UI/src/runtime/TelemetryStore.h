#pragma once
// ==========================================================================
// TelemetryStore.h — 遥测值表（线程安全）
// --------------------------------------------------------------------------
// 接收线程：把解出来的字段值写进来
// UI / 插件：按名字读，不关心字节偏移
// ==========================================================================
#include <chrono>
#include <map>
#include <mutex>
#include <string>
namespace telemetry
{
    class Store
    {
    public:
        using Clock = std::chrono::steady_clock;
        // 接收线程：整表更新（保留未出现的字段，避免瞬间清零）
        void Update(const std::map<std::string, double>& values)
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            for (const auto& kv : values)
                m_Values[kv.first] = kv.second;
            m_LastUpdate = Clock::now();
            ++m_FrameCount;
        }
        // UI：按名字取值
        bool Get(const std::string& name, double& out) const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            auto it = m_Values.find(name);
            if (it == m_Values.end())
                return false;
            out = it->second;
            return true;
        }
        // UI：取一份快照（避免持锁遍历）
        std::map<std::string, double> Snapshot() const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            return m_Values;
        }
        // 是否收到过数据 / 距上次更新多久
        bool  HasData() const
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            return m_FrameCount > 0;
        }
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
    // 全局单例
    inline Store& Shared()
    {
        static Store store;
        return store;
    }
} // namespace telemetry