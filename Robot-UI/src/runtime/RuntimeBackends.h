#pragma once
// ==========================================================================
// RuntimeBackends.h — Simulate / Live 的链路抽象
// --------------------------------------------------------------------------
// 模拟和运行共用 ProtocolStream / Graph / 编解码 / Camera 渲染，
// 只替换 ITransport 与 IVideoSource 两个实现。
// ==========================================================================
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Walnut/Image.h"

namespace runtime
{
    enum class Mode { Simulate, Live };

    class ITransport
    {
    public:
        virtual ~ITransport() = default;
        virtual bool Start(std::string& err) = 0;
        virtual void Stop() = 0;
        virtual bool Send(const std::vector<uint8_t>& tx) = 0;
        virtual bool Poll(std::vector<uint8_t>& rx) = 0;
    };

    // 内存回环：不创建任何 socket。TX 原样回读，模拟一个在线设备。
    class LoopbackTransport final : public ITransport
    {
    public:
        bool Start(std::string&) override { m_running = true; return true; }
        void Stop() override { m_running = false; }
        bool Send(const std::vector<uint8_t>& tx) override
        {
            if (!m_running) return false;
            std::lock_guard<std::mutex> lk(m_mx);
            m_rx.push_back(tx);
            return true;
        }
        bool Poll(std::vector<uint8_t>& rx) override
        {
            std::lock_guard<std::mutex> lk(m_mx);
            if (m_rx.empty()) return false;
            rx = std::move(m_rx.front());
            m_rx.pop_front();
            return true;
        }
    private:
        std::atomic<bool> m_running{ false };
        std::mutex m_mx;
        std::deque<std::vector<uint8_t>> m_rx;
    };

    class IVideoSource
    {
    public:
        virtual ~IVideoSource() = default;
        virtual bool Start(std::string& err) = 0;
        virtual void Stop() = 0;
        virtual std::shared_ptr<Walnut::Image> Image() = 0;
    };

    // 模拟相机：软件图标，不打开 RTSP/GStreamer。
    class ImageVideoSource final : public IVideoSource
    {
    public:
        explicit ImageVideoSource(std::string iconPath) : m_iconPath(std::move(iconPath)) {}
        bool Start(std::string&) override { m_running = true; return true; }
        void Stop() override { m_running = false; }
        std::shared_ptr<Walnut::Image> Image() override;
        int Width() const { return 1280; }
        int Height() const { return 720; }
    private:
        std::string m_iconPath;
        std::atomic<bool> m_running{ false };
        std::shared_ptr<Walnut::Image> m_image;
    };
}
