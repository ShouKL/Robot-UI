#pragma once
// ==========================================================================
// NotificationBus.h — 统一状态/错误通知
// --------------------------------------------------------------------------
// 后台线程只 Post；UI 线程每帧 Drain，避免各处直接弹窗/写 Terminal。
// ==========================================================================
#include <mutex>
#include <string>
#include <vector>

class NotificationBus
{
public:
    enum class Level { Info, Warning, Error };

    struct Message
    {
        Level level = Level::Info;
        std::string text;
    };

    static NotificationBus& Get()
    {
        static NotificationBus bus;
        return bus;
    }

    void Post(Level level, std::string text)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Queue.push_back({ level, std::move(text) });
    }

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
    std::mutex m_Mutex;
    std::vector<Message> m_Queue;
};
