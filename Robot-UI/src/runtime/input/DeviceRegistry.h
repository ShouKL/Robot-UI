// ============================================================================
// File   : Robot-UI/src/runtime/input/DeviceRegistry.h
// Module : Runtime / Input
// Brief  : 声明物理输入源标识、统一输入快照结构及设备注册中心 DeviceRegistry
// Details:
//   - 定义 PadSource 标识输入源，定义 PadSnapshot 承载摇杆轴、扳机、按键及键盘位图
//   - 声明 DeviceRegistry 单例，提供设备注册、主线程泵送、最新快照读取及 StopAll 控制
//   - 内部 Device 结构体维护消费者集合 consumers、轮询线程 worker 与原子停止标记
// ============================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// 输入设备注册、采样与统一快照管理命名空间
namespace input
{
    // ----------------------------------------------------------------------------
    // 输入源与快照数据结构
    // ----------------------------------------------------------------------------
    // 描述输入设备来源类型与槽位索引的轻量配置
    struct PadSource
    {
        std::string kind = "auto";
        int         index = 0;
        std::string Key() const { return kind + ":" + std::to_string(index); }
    };

    // 统一封装手柄摇杆、扳机、按键及键盘位图的不可变采样快照
    struct PadSnapshot
    {
        uint64_t    generation = 0;
        bool        connected  = false;
        std::string backend;
        float       lx = 0.0f, ly = 0.0f;
        float       rx = 0.0f, ry = 0.0f;
        float       lt = 0.0f, rt = 0.0f;
uint32_t    buttons = 0;
        uint64_t    keys[8] = {};
        // 查询指定 GLFW 键码在 512 位键盘位图中是否处于按下状态
        bool KeyDown(int glfwKey) const
        {
            if (glfwKey < 0 || glfwKey >= 512)
                return false;
            return (keys[glfwKey / 64] >> (glfwKey % 64)) & 1ull;
        }
    };

    // ----------------------------------------------------------------------------
    // 设备注册表类声明
    // ----------------------------------------------------------------------------
    // 线程安全的输入设备单例注册表，统一管理 XInput 后台线程与 GLFW 主线程采样
    class DeviceRegistry
    {
    public:

        // ----------------------------------------------------------------------------
        // 公开注册与采样接口
        // ----------------------------------------------------------------------------
        static DeviceRegistry& Get();

        // 为指定消费方注册输入源并按需启动采样，返回规范化设备键
        std::string Register(const PadSource& src, const std::string& consumer);

        // 供界面展示与选择的可用输入设备条目
        struct DeviceChoice
        {
            std::string key;
            std::string label;
            bool        connected = false;
        };
        // 枚举当前系统可用的 XInput、DirectInput 手柄与键盘设备
        static std::vector<DeviceChoice> ListChoices();

        static void SetMainWindow(void* glfwWindow);

        // 注销指定消费方并停止其独占且不再被共享的设备采样线程
        void Unregister(const std::string& consumer);
        // 清空全部消费方并同步等待所有后台采样线程退出
        void UnregisterAll();

        // 获取指定输入源的最新快照，无快照时按需创建未连接占位快照
        std::shared_ptr<const PadSnapshot> Latest(const PadSource& src);

        // 在主线程轮询所有依赖 GLFW 的手柄与键盘设备并更新快照
        void PumpMainThread();

        // 首次调用时输出被多个消费方共享读取的设备警告日志
        void LogSharingPlan() const;

        // 立即停止并回收全部已注册设备及其采样线程
        void StopAll();

    private:

        // ----------------------------------------------------------------------------
        // 内部设备状态与线程管理
        // ----------------------------------------------------------------------------
        // 维护单个输入设备的消费方集合、最新快照及后台采集线程
        struct Device
        {
            std::string key;
            PadSource   src;
            bool        useGlfw = false;
            std::thread worker;
            std::atomic<bool> stop{ false };
            std::shared_ptr<const PadSnapshot> snapshot;
            std::set<std::string> consumers;
        };

        // 在持有 m_Mutex 时解析输入源并按需创建及启动设备
        Device& EnsureLocked(const PadSource& src, std::string& keyOut);
        // 在持有 m_Mutex 时为非 GLFW 设备拉起 XInput 后台采样线程
        void    StartDeviceLocked(Device& dev);
        void    PublishLocked(Device& dev, std::shared_ptr<const PadSnapshot> snap);
        // 在后台线程循环轮询指定 XInput 槽位并发布去重后的输入快照
        void    XInputLoop(Device* dev, int slot);

        // ----------------------------------------------------------------------------
        // 同步原语与内部状态成员
        // ----------------------------------------------------------------------------
        mutable std::mutex m_Mutex;
        std::map<std::string, std::unique_ptr<Device>> m_Devices;
        uint64_t m_GlfwGen = 0;
        mutable bool m_LoggedPlan = false;
    };
}
