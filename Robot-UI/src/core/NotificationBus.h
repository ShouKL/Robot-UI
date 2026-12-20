// ============================================================================
// File   : Robot-UI/src/core/NotificationBus.h
// Module : Core / Notification
// Brief  : 线程安全的全局通知消息总线，支持消息投递与批量排空
// Details:
//   - 定义 NotificationBus 单例，内含 Level 枚举与 Message 结构体
//   - Post 与 Drain 通过 m_Mutex 加锁保护内部队列 m_Queue 的写入与转移
// ============================================================================
#pragma once

#include <mutex>
#include <string>
#include <vector>

// 线程安全的全局通知消息总线，支持跨模块投递与批量拉取消息
class NotificationBus
{
public:

    // ----------------------------------------------------------------------------
    // 消息类型定义
    // ----------------------------------------------------------------------------
    // 定义通知消息的严重程度级别枚举
    enum class Level { Info, Warning, Error };

    // 封装单条通知的级别与正文内容的结构体
    struct Message
    {
        Level level = Level::Info;
        std::string text;
    };

    // ----------------------------------------------------------------------------
    // 消息投递与拉取接口
    // ----------------------------------------------------------------------------
    // 获取 NotificationBus 全局唯一单例引用
    static NotificationBus& Get()
    {
        static NotificationBus bus;
        return bus;
    }

    // 加锁向内部消息队列尾部投递一条新通知
    void Post(Level level, std::string text)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Queue.push_back({ level, std::move(text) });
    }

    // 加锁将待处理消息追加至 out 并清空队列，队列为空时返回 false
    bool Drain(std::vector<Message>& out)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Queue.empty())
            return false;
        out.insert(out.end(), m_Queue.begin(), m_Queue.end());
        m_Queue.clear();
        return true;
    }

private:

    // ----------------------------------------------------------------------------
    // 线程同步与队列成员
    // ----------------------------------------------------------------------------
    std::mutex m_Mutex;
    std::vector<Message> m_Queue;
};
