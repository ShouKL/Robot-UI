// ==========================================================================
// DeviceRegistry.cpp — 物理输入设备的统一采样与快照
// --------------------------------------------------------------------------
// · xinput  ：指定 XInput 槽位（slot），没连上就扫 0..3 找一个
// · dinput  ：GLFW 手柄，主线程采样
// · keyboard：主线程轮询常用键，位图存 PadSnapshot.keys[]
// 不再有 auto（由用户在 .input 里明确选 XInput / DirectInput）。
// 渲染线程永不直接调用 XInput / GLFW。
// ==========================================================================
#include "DeviceRegistry.h"
#include "../core/Core.h"

#include <windows.h>
#include <XInput.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <thread>

namespace input
{
    namespace
    {
        // ---- XInput 动态加载（不引入链接依赖；老系统只有 xinput9_1_0） ----
        struct XInputApi
        {
            DWORD(WINAPI* getState)(DWORD, XINPUT_STATE*) = nullptr;
            bool available = false;

            XInputApi()
            {
                static const char* kNames[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
                for (const char* name : kNames)
                {
                    HMODULE mod = ::LoadLibraryA(name);
                    if (!mod)
                        continue;
                    getState = reinterpret_cast<DWORD(WINAPI*)(DWORD, XINPUT_STATE*)>(
                        ::GetProcAddress(mod, "XInputGetState"));
                    if (getState)
                    {
                        available = true;
                        return;   // 模块保留到进程结束
                    }
                    ::FreeLibrary(mod);
                }
            }
        };

static GLFWwindow* s_MainWindow = nullptr;

        XInputApi& XI()
        {
            static XInputApi api;
            return api;
        }

        // XInput → 统一快照（摇杆 -1..1，上推为负；扳机 0..1）
        std::shared_ptr<PadSnapshot> FromXInput(const XINPUT_STATE& st, uint64_t gen)
        {
            auto s = std::make_shared<PadSnapshot>();
            s->generation = gen;
            s->connected = true;
            s->backend = "xinput";
            s->lx = (st.Gamepad.sThumbLX + 0.5f) / 32767.5f;
            s->ly = -(st.Gamepad.sThumbLY + 0.5f) / 32767.5f;
            s->rx = (st.Gamepad.sThumbRX + 0.5f) / 32767.5f;
            s->ry = -(st.Gamepad.sThumbRY + 0.5f) / 32767.5f;
            s->lt = st.Gamepad.bLeftTrigger / 255.0f;
            s->rt = st.Gamepad.bRightTrigger / 255.0f;
            s->buttons = st.Gamepad.wButtons;
            return s;
        }

        // GLFW 的 gamepad → 同一套快照语义（GLFW 的上为负，与上面一致）
        std::shared_ptr<PadSnapshot> FromGlfw(const GLFWgamepadstate& g, uint64_t gen)
        {
            auto s = std::make_shared<PadSnapshot>();
            s->generation = gen;
            s->connected = true;
            s->backend = "glfw";
            s->lx = g.axes[GLFW_GAMEPAD_AXIS_LEFT_X];
            s->ly = g.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
            s->rx = g.axes[GLFW_GAMEPAD_AXIS_RIGHT_X];
            s->ry = g.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y];
            s->lt = (g.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] + 1.0f) * 0.5f;
            s->rt = (g.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] + 1.0f) * 0.5f;
            s->buttons = 0;
            struct { int glfw; uint32_t xinput; } kMap[] = {
                { GLFW_GAMEPAD_BUTTON_A, XINPUT_GAMEPAD_A },
                { GLFW_GAMEPAD_BUTTON_B, XINPUT_GAMEPAD_B },
                { GLFW_GAMEPAD_BUTTON_X, XINPUT_GAMEPAD_X },
                { GLFW_GAMEPAD_BUTTON_Y, XINPUT_GAMEPAD_Y },
                { GLFW_GAMEPAD_BUTTON_LEFT_BUMPER, XINPUT_GAMEPAD_LEFT_SHOULDER },
                { GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER, XINPUT_GAMEPAD_RIGHT_SHOULDER },
                { GLFW_GAMEPAD_BUTTON_BACK, XINPUT_GAMEPAD_BACK },
                { GLFW_GAMEPAD_BUTTON_START, XINPUT_GAMEPAD_START },
                { GLFW_GAMEPAD_BUTTON_LEFT_THUMB, XINPUT_GAMEPAD_LEFT_THUMB },
                { GLFW_GAMEPAD_BUTTON_RIGHT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB },
                { GLFW_GAMEPAD_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP },
                { GLFW_GAMEPAD_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN },
                { GLFW_GAMEPAD_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT },
                { GLFW_GAMEPAD_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT },
            };
            for (const auto& m : kMap)
                if (g.buttons[m.glfw] == GLFW_PRESS)
                    s->buttons |= m.xinput;
            return s;
        }

        // 键盘：只轮询常用键，避免每帧 512 次 glfwGetKey
        std::shared_ptr<PadSnapshot> FromKeyboard(uint64_t gen)
        {
            static const int kPolled[] = {
                GLFW_KEY_A, GLFW_KEY_B, GLFW_KEY_C, GLFW_KEY_D, GLFW_KEY_E, GLFW_KEY_F,
                GLFW_KEY_G, GLFW_KEY_H, GLFW_KEY_I, GLFW_KEY_J, GLFW_KEY_K, GLFW_KEY_L,
                GLFW_KEY_M, GLFW_KEY_N, GLFW_KEY_O, GLFW_KEY_P, GLFW_KEY_Q, GLFW_KEY_R,
                GLFW_KEY_S, GLFW_KEY_T, GLFW_KEY_U, GLFW_KEY_V, GLFW_KEY_W, GLFW_KEY_X,
                GLFW_KEY_Y, GLFW_KEY_Z,
                GLFW_KEY_0, GLFW_KEY_1, GLFW_KEY_2, GLFW_KEY_3, GLFW_KEY_4,
                GLFW_KEY_5, GLFW_KEY_6, GLFW_KEY_7, GLFW_KEY_8, GLFW_KEY_9,
                GLFW_KEY_SPACE, GLFW_KEY_ENTER, GLFW_KEY_TAB, GLFW_KEY_ESCAPE,
                GLFW_KEY_LEFT_SHIFT, GLFW_KEY_RIGHT_SHIFT,
                GLFW_KEY_LEFT_CONTROL, GLFW_KEY_RIGHT_CONTROL,
                GLFW_KEY_LEFT_ALT, GLFW_KEY_RIGHT_ALT,
                GLFW_KEY_UP, GLFW_KEY_DOWN, GLFW_KEY_LEFT, GLFW_KEY_RIGHT,
                GLFW_KEY_F1, GLFW_KEY_F2, GLFW_KEY_F3, GLFW_KEY_F4, GLFW_KEY_F5, GLFW_KEY_F6,
GLFW_KEY_F7, GLFW_KEY_F8, GLFW_KEY_F9, GLFW_KEY_F10, GLFW_KEY_F11, GLFW_KEY_F12,
                GLFW_KEY_GRAVE_ACCENT, GLFW_KEY_MINUS, GLFW_KEY_EQUAL,
                GLFW_KEY_LEFT_BRACKET, GLFW_KEY_RIGHT_BRACKET, GLFW_KEY_BACKSLASH,
                GLFW_KEY_SEMICOLON, GLFW_KEY_APOSTROPHE, GLFW_KEY_COMMA, GLFW_KEY_PERIOD, GLFW_KEY_SLASH,
                GLFW_KEY_BACKSPACE, GLFW_KEY_CAPS_LOCK, GLFW_KEY_MENU, GLFW_KEY_LEFT_SUPER,
                GLFW_KEY_INSERT, GLFW_KEY_DELETE, GLFW_KEY_HOME, GLFW_KEY_END,
                GLFW_KEY_PAGE_UP, GLFW_KEY_PAGE_DOWN,
GLFW_KEY_PRINT_SCREEN, GLFW_KEY_SCROLL_LOCK, GLFW_KEY_PAUSE,
                GLFW_KEY_NUM_LOCK, GLFW_KEY_KP_DIVIDE, GLFW_KEY_KP_MULTIPLY, GLFW_KEY_KP_SUBTRACT,
                GLFW_KEY_KP_ADD, GLFW_KEY_KP_ENTER, GLFW_KEY_KP_DECIMAL,
                GLFW_KEY_KP_0, GLFW_KEY_KP_1, GLFW_KEY_KP_2, GLFW_KEY_KP_3, GLFW_KEY_KP_4,
                GLFW_KEY_KP_5, GLFW_KEY_KP_6, GLFW_KEY_KP_7, GLFW_KEY_KP_8, GLFW_KEY_KP_9,
                GLFW_KEY_RIGHT_SHIFT, GLFW_KEY_RIGHT_CONTROL, GLFW_KEY_RIGHT_ALT, GLFW_KEY_RIGHT_SUPER,
GLFW_KEY_LEFT_SUPER, GLFW_KEY_KP_EQUAL, GLFW_KEY_WORLD_1, GLFW_KEY_WORLD_2,
                GLFW_KEY_F13, GLFW_KEY_F14, GLFW_KEY_F15, GLFW_KEY_F16, GLFW_KEY_F17, GLFW_KEY_F18,
                GLFW_KEY_F19, GLFW_KEY_F20, GLFW_KEY_F21, GLFW_KEY_F22, GLFW_KEY_F23, GLFW_KEY_F24,
                GLFW_KEY_F25,
            };
            auto s = std::make_shared<PadSnapshot>();
            s->generation = gen;
            s->connected = true;
            s->backend = "keyboard";
            GLFWwindow* win = s_MainWindow;
            if (!win)
            {
                static bool warned = false;
                if (!warned) { warned = true; WL_WARN_TAG("INPUT", "键盘采样拿不到 GLFW 窗口（当前上下文为空）"); }
                return s;
            }
            if (win)
            {
                static uint64_t s_LastBits[8] = {};   // 仅用于 ROBOTUI_KEYLOG 的边沿检测
                for (int k : kPolled)
                {
                    const bool down = (glfwGetKey(win, k) == GLFW_PRESS);
                    const uint64_t bit = 1ull << (k % 64);
                    const bool was = (s_LastBits[k / 64] & bit) != 0;
                    if (down)
                        s->keys[k / 64] |= bit;
                    if (std::getenv("ROBOTUI_KEYLOG") && down != was)
                        WL_INFO_TAG("INPUT", "key {} code {}", down ? "down" : "up", k);   // 不打键名，避免 glfwGetKeyName 误用 scancode
                    if (down) s_LastBits[k / 64] |= bit; else s_LastBits[k / 64] &= ~bit;
                }
            }
            return s;
        }

        bool SameAs(const PadSnapshot& a, const PadSnapshot& b)
        {
            if (a.connected != b.connected)
                return false;
            if (a.lx != b.lx || a.ly != b.ly || a.rx != b.rx || a.ry != b.ry)
                return false;
            if (a.lt != b.lt || a.rt != b.rt)
                return false;
            if (a.buttons != b.buttons)
                return false;
            for (int i = 0; i < 8; ++i)
                if (a.keys[i] != b.keys[i])
                    return false;
            return true;
        }
    } // namespace

void DeviceRegistry::SetMainWindow(void* glfwWindow)
    {
        s_MainWindow = static_cast<GLFWwindow*>(glfwWindow);
    }

    DeviceRegistry& DeviceRegistry::Get()
    {
        static DeviceRegistry reg;
        return reg;
    }

    DeviceRegistry::Device& DeviceRegistry::EnsureLocked(const PadSource& src, std::string& keyOut)
    {
        PadSource resolved = src;
        if (resolved.kind == "keyboard")
        {
            resolved.index = 0;   // 键盘由主线程采样，不需要槽位
        }
        else if (resolved.kind == "auto" || resolved.kind.empty())
        {
            resolved.kind = "xinput";   // 不再自动切换，缺省按 XInput slot 0
        }
        const std::string key = resolved.Key();
        keyOut = key;
        auto it = m_Devices.find(key);
        if (it != m_Devices.end())
            return *it->second;

        auto dev = std::make_unique<Device>();
        dev->key = key;
        dev->src = resolved;
        dev->useGlfw = (resolved.kind == "dinput" || resolved.kind == "keyboard");
        Device& ref = *dev;
        m_Devices[key] = std::move(dev);
        StartDeviceLocked(ref);
        return ref;
    }

    void DeviceRegistry::StartDeviceLocked(Device& dev)
    {
        if (dev.useGlfw)
            return;   // GLFW / 键盘后端由 PumpMainThread 采样

        Device* pDev = &dev;
        const int slot = dev.src.index;
        // 不 detach：StopAll 需要 join，避免析构后线程还在访问 Device
        dev.worker = std::thread([this, pDev, slot] { XInputLoop(pDev, slot); });
        WL_INFO_TAG("INPUT", "device '{}' 采样线程已启动（XInput slot {}）", dev.key, slot);
    }

    void DeviceRegistry::PublishLocked(Device& dev, std::shared_ptr<const PadSnapshot> snap)
    {
        dev.snapshot = std::move(snap);
    }

    void DeviceRegistry::XInputLoop(Device* dev, int slot)
    {
        uint64_t gen = 0;
        bool loggedMissing = false;
        while (!dev->stop.load())
        {
            XINPUT_STATE st{};
            DWORD rc = XI().available ? XI().getState((DWORD)slot, &st) : ERROR_DEVICE_NOT_CONNECTED;
            if (rc != ERROR_SUCCESS && !loggedMissing)
            {
                loggedMissing = true;
                WL_WARN_TAG("INPUT", "device '{}' 的 XInput slot {} 没有连接手柄", dev->key, slot);
            }
            std::shared_ptr<const PadSnapshot> snap;
            if (rc == ERROR_SUCCESS)
            {
                loggedMissing = false;
                if (std::getenv("ROBOTUI_BTNLOG"))   // 诊断：按键位变化打一行
                {
                    static WORD lastBtn = 0;
                    if (st.Gamepad.wButtons != lastBtn)
                    {
                        lastBtn = st.Gamepad.wButtons;
                        WL_INFO_TAG("INPUT", "buttons=0x{:04X} LT={} RT={}",
                            (unsigned)st.Gamepad.wButtons,
                            (int)st.Gamepad.bLeftTrigger, (int)st.Gamepad.bRightTrigger);
                    }
                }
                auto s = FromXInput(st, ++gen);
                std::lock_guard<std::mutex> lock(m_Mutex);
                if (dev->snapshot && SameAs(*dev->snapshot, *s))
                    snap = dev->snapshot;      // 值没变就复用，避免每 tick 分配
                else
                    snap = s;
            }
            else
            {
                auto s = std::make_shared<PadSnapshot>();
                s->generation = ++gen;
                s->connected = false;
                s->backend = "xinput";
                snap = s;
            }
            {
                std::lock_guard<std::mutex> lock(m_Mutex);
                PublishLocked(*dev, snap);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }

    void DeviceRegistry::PumpMainThread()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        GLFWgamepadstate g{};
        const bool present = glfwJoystickPresent(GLFW_JOYSTICK_1) == GLFW_TRUE;
        const bool ok = present && glfwGetGamepadState(GLFW_JOYSTICK_1, &g);
        std::shared_ptr<const PadSnapshot> fresh;
        if (ok)
        {
            auto s = FromGlfw(g, ++m_GlfwGen);
            fresh = s;
        }
        else
        {
            auto s = std::make_shared<PadSnapshot>();
            s->generation = ++m_GlfwGen;
            s->connected = false;
            s->backend = "glfw";
            fresh = s;
        }
        for (auto& kv : m_Devices)
        {
            Device& dev = *kv.second;
            if (!dev.useGlfw)
                continue;
            if (dev.src.kind == "keyboard")
            {
                auto kb = FromKeyboard(++m_GlfwGen);
                if (!dev.snapshot || !SameAs(*dev.snapshot, *kb))
                    dev.snapshot = kb;
                continue;
            }
            if (dev.snapshot && SameAs(*dev.snapshot, *fresh))
                continue;                       // 值没变，保留旧快照
            dev.snapshot = fresh;
        }
    }

    std::string DeviceRegistry::Register(const PadSource& src, const std::string& consumer)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        std::string key;
        Device& dev = EnsureLocked(src, key);
        dev.consumers.insert(consumer);
        return key;
    }

    std::shared_ptr<const PadSnapshot> DeviceRegistry::Latest(const PadSource& src)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        std::string key;
        Device& dev = EnsureLocked(src, key);
        if (!dev.snapshot)
        {
            auto s = std::make_shared<PadSnapshot>();
            s->backend = dev.useGlfw
                ? (dev.src.kind == "keyboard" ? "keyboard" : "glfw")
                : "xinput";
            dev.snapshot = s;
        }
        return dev.snapshot;
    }

    void DeviceRegistry::Unregister(const std::string& consumer)
    {
        // 把"没有消费者"的设备整体搬出 map（保住对象生命周期），再在锁外 join 线程
        std::vector<std::unique_ptr<Device>> toStop;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            for (auto it = m_Devices.begin(); it != m_Devices.end();)
            {
                Device& dev = *it->second;
                dev.consumers.erase(consumer);
                if (dev.consumers.empty())
                {
                    dev.stop.store(true);
                    toStop.push_back(std::move(it->second));
                    it = m_Devices.erase(it);
                    continue;
                }
                ++it;
            }
        }
        for (auto& d : toStop)
            if (d && d->worker.joinable())
                d->worker.join();
    }

    void DeviceRegistry::UnregisterAll()
    {
        std::vector<Device*> devs;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            for (auto& kv : m_Devices)
            {
                kv.second->stop.store(true);
                devs.push_back(kv.second.get());
            }
        }
        for (Device* d : devs)
            if (d->worker.joinable())
                d->worker.join();
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Devices.clear();
    }

    std::vector<DeviceRegistry::DeviceChoice> DeviceRegistry::ListChoices()
    {
        std::vector<DeviceChoice> out;
        // XInput 0..3
        if (XI().available && XI().getState)
        {
            for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot)
            {
                XINPUT_STATE st{};
                DeviceChoice d;
                d.key = "xinput:" + std::to_string(slot);
                d.label = "XInput 手柄 " + std::to_string(slot + 1) + " (slot " + std::to_string(slot) + ")";
                d.connected = (XI().getState(slot, &st) == ERROR_SUCCESS);
                out.push_back(std::move(d));
            }
        }
        // GLFW / DirectInput 手柄（主线程）
        for (int j = 0; j < 4; ++j)
        {
            const bool present = glfwJoystickPresent(GLFW_JOYSTICK_1 + j) == GLFW_TRUE;
            if (!present)
                continue;
            const bool isPad = glfwJoystickIsGamepad(GLFW_JOYSTICK_1 + j) == GLFW_TRUE;
            DeviceChoice d;
            d.key = "dinput:" + std::to_string(j);
            d.label = "DirectInput 手柄 " + std::to_string(j + 1);
            if (const char* nm = glfwGetJoystickName(GLFW_JOYSTICK_1 + j))
                d.label += std::string("  ") + nm;
            d.connected = isPad;
            out.push_back(std::move(d));
        }
        // 键盘
        {
            DeviceChoice d;
            d.key = "keyboard:0";
            d.label = "键盘";
            d.connected = true;
            out.push_back(std::move(d));
        }
        return out;
    }

    void DeviceRegistry::LogSharingPlan() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_LoggedPlan)
            return;
        m_LoggedPlan = true;
        for (const auto& kv : m_Devices)
        {
            const Device& dev = *kv.second;
            if (dev.consumers.size() <= 1)
                continue;
            std::string names;
            for (const auto& c : dev.consumers)
            {
                if (!names.empty())
                    names += ", ";
                names += c;
            }
            WL_WARN_TAG("INPUT", "device '{}' 被 {} 条链路共享读取：{}",
                dev.key, (int)dev.consumers.size(), names);
        }
    }

    void DeviceRegistry::StopAll()
    {
        std::vector<Device*> devs;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            for (auto& kv : m_Devices)
            {
                kv.second->stop.store(true);
                devs.push_back(kv.second.get());
            }
        }
        for (Device* d : devs)
            if (d->worker.joinable())
                d->worker.join();
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Devices.clear();
    }
} // namespace input
