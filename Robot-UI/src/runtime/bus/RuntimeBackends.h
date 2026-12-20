// ============================================================================
// File   : Robot-UI/src/runtime/bus/RuntimeBackends.h
// Module : Runtime / Bus
// Brief  : 定义运行时模式、传输与视频源接口及回环和静态图默认后端
// Details:
//   - 定义 Mode 枚举、ITransport 传输抽象接口与 IVideoSource 视频源抽象接口
//   - 实现线程安全的 LoopbackTransport，以 std::mutex 与 std::deque 缓冲收发帧
//   - 声明 ImageVideoSource 类，提供 1280x720 固定尺寸与 Walnut::Image 延迟加载接口
// ============================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Walnut/Image.h"

// 定义运行时模式及抽象传输通道与视频输入源后端接口
namespace runtime
{
    // 区分仿真模拟与实机在线两种运行时后端模式
    enum class Mode { Simulate, Live };

    // ----------------------------------------------------------------------------
    // 传输接口与回环实现
    // ----------------------------------------------------------------------------
    // 字节流传输后端抽象接口，定义启停、发送与非阻塞轮询契约
    class ITransport
    {
    public:
        virtual ~ITransport() = default;
        virtual bool Start(std::string& err) = 0;
        virtual void Stop() = 0;
        virtual bool Send(const std::vector<uint8_t>& tx) = 0;
        virtual bool Poll(std::vector<uint8_t>& rx) = 0;
    };

    // 线程安全的内存回环传输实现，将发送数据直接回灌到接收队列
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

    // ----------------------------------------------------------------------------
    // 视频源接口与静态图像实现
    // ----------------------------------------------------------------------------
    // 视频输入源抽象接口，负责采集启停与提供 Walnut::Image 帧
    class IVideoSource
    {
    public:
        virtual ~IVideoSource() = default;
        virtual bool Start(std::string& err) = 0;
        virtual void Stop() = 0;
        virtual std::shared_ptr<Walnut::Image> Image() = 0;
    };

    // 基于本地图标合成 1280x720 静态占位画面的视频源实现
    class ImageVideoSource final : public IVideoSource
    {
    public:
        explicit ImageVideoSource(std::string iconPath) : m_iconPath(std::move(iconPath)) {}
        bool Start(std::string&) override { m_running = true; return true; }
        void Stop() override { m_running = false; }
        // 按需生成并缓存居中图标画布纹理，图标均不可用时返回空指针
        std::shared_ptr<Walnut::Image> Image() override;
        int Width() const { return 1280; }
        int Height() const { return 720; }
    private:
        std::string m_iconPath;
        std::atomic<bool> m_running{ false };
        std::shared_ptr<Walnut::Image> m_image;
    };
}
