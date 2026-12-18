#pragma once
// ==========================================================================
// DeviceRegistry — 物理输入设备的统一采样与快照
// --------------------------------------------------------------------------
// 约定（与工程模型一致）：
//   · 一个 graph 只对应一个 gamepad（1:1，由 project::ValidatePipelines 校验）
//   · 物理设备允许被多条链路【同时读】（读共享）：一个设备只有一个采样线程、
//     一份不可变快照，所有消费者只读
//   · 渲染线程永不直接调用 XInput（无线手柄掉线时该调用会阻塞数百毫秒）
// ==========================================================================
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace input
{
    // .input 里的 source: 段；缺省 = auto
    struct PadSource
    {
        std::string kind = "auto";   // auto | xinput | dinput
        int         index = 0;
        std::string Key() const { return kind + ":" + std::to_string(index); }
    };

    // 一次采样结果（不可变；消费者拿到的是 shared_ptr<const>）
    struct PadSnapshot
    {
        uint64_t    generation = 0;
        bool        connected  = false;
        std::string backend;              // "xinput" / "glfw"
        float       lx = 0.0f, ly = 0.0f; // 左摇杆 -1..1
        float       rx = 0.0f, ry = 0.0f; // 右摇杆 -1..1
        float       lt = 0.0f, rt = 0.0f; // 扳机 0..1（松开 = 0）
uint32_t    buttons = 0;          // XInput 位定义（XINPUT_GAMEPAD_*）
        // 键盘：GLFW 键码 0..511 的位图（键盘后端用）
        uint64_t    keys[8] = {};
        bool KeyDown(int glfwKey) const
        {
            if (glfwKey < 0 || glfwKey >= 512)
                return false;
            return (keys[glfwKey / 64] >> (glfwKey % 64)) & 1ull;
        }
    };

    class DeviceRegistry
    {
    public:
        static DeviceRegistry& Get();

        // 注册数据源并登记"谁在用"；auto 会解析成具体后端，返回规范化 key
        std::string Register(const PadSource& src, const std::string& consumer);

        // 当前可选的输入设备（供 UI 下拉用；会探测 XInput 0..3 与 GLFW 手柄）
        struct DeviceChoice
        {
            std::string key;      // "xinput:1" / "dinput:0" / "keyboard:0" / "auto:0"
            std::string label;    // "XInput 手柄 2 (slot 1)"
            bool        connected = false;
        };
        static std::vector<DeviceChoice> ListChoices();

        // 主窗口（键盘/GLFW 手柄采样需要）
        static void SetMainWindow(void* glfwWindow);

// 注销某个消费者；没有任何消费者再用的设备会被停掉并移除（线程 join）
        void Unregister(const std::string& consumer);
        // 注销全部消费者（等价于停掉所有设备，但保留接口语义清晰）
        void UnregisterAll();

        // 取最新快照；未注册则先注册。永不阻塞。
        std::shared_ptr<const PadSnapshot> Latest(const PadSource& src);

        // 主线程每帧调用：GLFW(DirectInput) 后端的采样在这里做（GLFW 非线程安全）
        void PumpMainThread();

        // 启动时打印：每个设备被哪些链路共享（读共享是可接受的，但要可见）
        void LogSharingPlan() const;

        void StopAll();

    private:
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

        Device& EnsureLocked(const PadSource& src, std::string& keyOut);
        void    StartDeviceLocked(Device& dev);
        void    PublishLocked(Device& dev, std::shared_ptr<const PadSnapshot> snap);
        void    XInputLoop(Device* dev, int slot);

        mutable std::mutex m_Mutex;
        std::map<std::string, std::unique_ptr<Device>> m_Devices;
        uint64_t m_GlfwGen = 0;
        mutable bool m_LoggedPlan = false;
    };
} // namespace input
