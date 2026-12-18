// ==========================================================================
// InputPanel.cpp — 手柄映射面板（InputEditor 的 Draw* 实现）
// ==========================================================================
#include "..\..\model\Input.h"
#include "..\Style.h"

#include <map>
#include <set>
#include <algorithm>
#include <cstdio>
#include <imgui.h>
#include "Walnut/Image.h"

#include <string>
#include <vector>
#include "..\..\runtime\InputRuntime.h"
#include "..\..\io\FileManager.h"
#include "..\..\model\Project.h"
#include <GLFW/glfw3.h>
#include <windows.h>
#include <XInput.h>


namespace
{
    struct PadSpot
    {
        const char* name;
        float nx, ny;   // 归一化位置（image 1540x620）
        float r;        // 高亮半径（图片像素）
    };

    // Xbox 手柄图上的控件位置（硬编码，调这里就行）
    const PadSpot kPadSpots[] = {
        { "LT",    0.3711f, 0.2500f, 30.0f },
        { "RT",    0.6275f, 0.2500f, 30.0f },
        { "LB",    0.3570f, 0.3283f, 26.0f },
        { "RB",    0.6416f, 0.3294f, 26.0f },
        { "VIEW",  0.4680f, 0.4942f, 15.0f },
        { "MENU",  0.5306f, 0.4942f, 15.0f },
        { "Y",     0.6129f, 0.4334f, 21.0f },
        { "B",     0.6402f, 0.4871f, 21.0f },
        { "X",     0.5809f, 0.4977f, 21.0f },
        { "A",     0.6087f, 0.5572f, 21.0f },
        { "UP",    0.4436f, 0.6028f, 17.0f },
        { "DOWN",  0.4454f, 0.6741f, 17.0f },
        { "LEFT",  0.4252f, 0.6390f, 17.0f },
        { "RIGHT", 0.4638f, 0.6379f, 17.0f },
        { "LS",    0.3866f, 0.5374f, 30.0f },
        { "RS",    0.5583f, 0.6776f, 30.0f },
    };

    // 摇杆中心（与上面 LS/RS 一致）
    constexpr float kLSx = 0.3866f, kLSy = 0.5374f;
    constexpr float kRSx = 0.5583f, kRSy = 0.6776f;
}
// Xbox 手柄画布
// ==========================================================================
// 原图显示：把图片里的纯黑背景改成透明（不做任何重绘），其余像素原样保留
// ==========================================================================
// 画布：直接按设备快照求值（不依赖字段管道，避免"工程没编译好就不亮"）
// ==========================================================================
namespace
{
    float SnapshotValue(const input::PadSnapshot& s, const std::string& n)
    {
        if (n == "LT")  return (float)s.lt;
        if (n == "RT")  return (float)s.rt;
        if (n == "LSX") return (float)s.lx;
        if (n == "LSY") return (float)s.ly;
        if (n == "RSX") return (float)s.rx;
        if (n == "RSY") return (float)s.ry;
        static const struct { const char* n; uint32_t mask; } kBtns[] = {
            { "A",     XINPUT_GAMEPAD_A },              { "B",     XINPUT_GAMEPAD_B },
            { "X",     XINPUT_GAMEPAD_X },              { "Y",     XINPUT_GAMEPAD_Y },
            { "LB",    XINPUT_GAMEPAD_LEFT_SHOULDER },  { "RB",    XINPUT_GAMEPAD_RIGHT_SHOULDER },
            { "LS",    XINPUT_GAMEPAD_LEFT_THUMB },     { "RS",    XINPUT_GAMEPAD_RIGHT_THUMB },
            { "VIEW",  XINPUT_GAMEPAD_BACK },           { "MENU",  XINPUT_GAMEPAD_START },
            { "UP",    XINPUT_GAMEPAD_DPAD_UP },        { "DOWN",  XINPUT_GAMEPAD_DPAD_DOWN },
            { "LEFT",  XINPUT_GAMEPAD_DPAD_LEFT },      { "RIGHT", XINPUT_GAMEPAD_DPAD_RIGHT },
        };
        for (const auto& b : kBtns)
            if (n == b.n)
                return (s.buttons & b.mask) ? 1.0f : 0.0f;
        int code = 0;
        if (input::FindKeyCode(n, code))
            return s.KeyDown(code) ? 1.0f : 0.0f;
        return 0.0f;
    }

    // Xbox 模板的 20 个物理控件（自定义类型绑定时用；与字段名无关）
    const std::vector<KeyInfo>& XboxPhysicalKeys()
    {
        static std::vector<KeyInfo> keys;
        if (keys.empty())
        {
            auto add = [](const char* name, bool axis) {
                KeyInfo k;
                k.name = name;
                k.label = name;
                k.glfw_id = 0;
                k.is_axis = axis;
                k.radius = 10.0f;
                keys.push_back(k);
            };
            add("A", false); add("B", false); add("X", false); add("Y", false);
            add("LB", false); add("RB", false); add("LS", false); add("RS", false);
            add("VIEW", false); add("MENU", false);
            add("UP", false); add("DOWN", false); add("LEFT", false); add("RIGHT", false);
            add("LT", true); add("RT", true);
            add("LSX", true); add("LSY", true); add("RSX", true); add("RSY", true);
        }
        return keys;
    }

    // 某物理键是否已有字段绑定；有则返回字段名
    bool SpotBound(const InputMapper& mapper, const std::string& phys, std::string& field)
    {
        for (const auto& mp : mapper.mappings)
        {
            if (mp.is_bound && mp.gamepad_key == phys)
            {
                field = mp.key_name;
                return true;
            }
        }
        return false;
    }

    std::shared_ptr<const input::PadSnapshot> LiveSnapshot(const InputMapper& mapper)
    {
        input::PadSource src;
        src.kind = mapper.sourceKind;
        src.index = mapper.sourceIndex;
        return input::DeviceRegistry::Get().Latest(src);
    }
}

// ==========================================================================
// 自定义手柄画布
// ==========================================================================
// ==========================================================================
// 按键网格
// ==========================================================================
// ==========================================================================
// 主绘制入口
// ==========================================================================

// 键盘模板的画布：专业键盘图（白线稿）+ 按键点亮
namespace
{
    struct KeySpot
    {
        const char* name;
        float nx, ny;   // 键中心（归一化）
        float nw, nh;   // 键尺寸（归一化）
    };

    // 由 asset/picture/keyboardmap.png（1074x404，87 键）实测生成
    const KeySpot kKeySpots[] = {
        { "Key_0", 0.451256f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_1", 0.079025f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_2", 0.120384f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_3", 0.161743f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_4", 0.203102f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_5", 0.244461f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_6", 0.28582f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_7", 0.327179f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_8", 0.368538f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_9", 0.409897f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_A", 0.110044f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_Alt", 0.146233f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_Apostrophe", 0.523634f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_B", 0.29616f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_Backslash", 0.606352f, 0.425743f, 0.057607f, 0.128713f },
        { "Key_Backspace", 0.596012f, 0.277228f, 0.078287f, 0.128713f },
        { "Key_C", 0.213442f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_CapsLock", 0.053176f, 0.574257f, 0.067947f, 0.128713f },
        { "Key_Comma", 0.420236f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_Ctrl", 0.042836f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_D", 0.192762f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_Delete", 0.672821f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Down", 0.71418f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_E", 0.182422f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_End", 0.71418f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Enter", 0.590842f, 0.574257f, 0.088626f, 0.128713f },
        { "Key_Equal", 0.533973f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_Escape", 0.037666f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F", 0.234121f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_F1", 0.079025f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F10", 0.451256f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F11", 0.492614f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F12", 0.533973f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F2", 0.120384f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F3", 0.161743f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F4", 0.203102f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F5", 0.244461f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F6", 0.28582f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F7", 0.327179f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F8", 0.368538f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_F9", 0.409897f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_G", 0.27548f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_Grave", 0.037666f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_H", 0.316839f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_Home", 0.71418f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_I", 0.389217f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Insert", 0.672821f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_J", 0.358198f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_K", 0.399557f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_KP_0", 0.858936f, 0.722772f, 0.078287f, 0.128713f },
        { "Key_KP_1", 0.838257f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_KP_2", 0.879616f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_KP_3", 0.920975f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_KP_4", 0.838257f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_KP_5", 0.879616f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_KP_6", 0.920975f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_KP_7", 0.838257f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_KP_8", 0.879616f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_KP_9", 0.920975f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_KP_Add", 0.962334f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_KP_Decimal", 0.920975f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_KP_Divide", 0.879616f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_KP_Enter", 0.962334f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_KP_Multiply", 0.920975f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_KP_Subtract", 0.962334f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_L", 0.440916f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_Left", 0.672821f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_LeftBracket", 0.513294f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_M", 0.378877f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_Menu", 0.559823f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_Minus", 0.492614f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_N", 0.337518f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_NumLock", 0.838257f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_O", 0.430576f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_P", 0.471935f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_PageDown", 0.755539f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_PageUp", 0.755539f, 0.277228f, 0.036928f, 0.128713f },
        { "Key_Pause", 0.682866f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_Period", 0.461595f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_PrintScreen", 0.600148f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_Q", 0.099705f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_R", 0.223781f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Right", 0.755539f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_RightAlt", 0.456425f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_RightBracket", 0.554653f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_RightCtrl", 0.611521f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_RightShift", 0.580502f, 0.722772f, 0.109306f, 0.128713f },
        { "Key_RightWin", 0.508124f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_S", 0.151403f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_ScrollLock", 0.641507f, 0.128713f, 0.036928f, 0.128713f },
        { "Key_Semicolon", 0.482275f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_Shift", 0.063516f, 0.722772f, 0.088626f, 0.128713f },
        { "Key_Slash", 0.502954f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_Space", 0.301329f, 0.871287f, 0.254062f, 0.128713f },
        { "Key_T", 0.26514f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Tab", 0.048006f, 0.425743f, 0.057607f, 0.128713f },
        { "Key_U", 0.347858f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Up", 0.71418f, 0.574257f, 0.036928f, 0.128713f },
        { "Key_V", 0.254801f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_W", 0.141064f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Win", 0.094535f, 0.871287f, 0.047267f, 0.128713f },
        { "Key_X", 0.172083f, 0.722772f, 0.036928f, 0.128713f },
        { "Key_Y", 0.306499f, 0.425743f, 0.036928f, 0.128713f },
        { "Key_Z", 0.130724f, 0.722772f, 0.036928f, 0.128713f },
    };
}
void InputEditor::DrawContent()
{
    ImGui::Indent(10.0f);
    ImGui::Spacing();
    DrawInputMapper(m_Mapper);
    ImGui::Unindent(10.0f);
}
void InputEditor::DrawXboxCanvas(InputMapper& mapper)
{
    auto live = LiveSnapshot(mapper);
    auto val = [&](const char* n) { return (live && live->connected) ? SnapshotValue(*live, n) : 0.0f; };
    (void)mapper;
    // ---- 一次性准备"黑底透明"的纹理 ----
    static std::shared_ptr<Walnut::Image> s_tex;
    static int s_w = 0, s_h = 0;
    if (!s_tex)
    {
        const std::string path = FileManager::GetExeDir() + "..\\..\\..\\asset\\picture\\gamepadmap.png";
        std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
        if (!in.is_open())
        {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), TR("Failed to load gamepad image!"));
            return;
        }
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        uint32_t w = 0, h = 0;
        void* px = Walnut::Image::Decode(bytes.data(), bytes.size(), w, h);
        if (!px || w == 0 || h == 0)
        {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), TR("Failed to load gamepad image!"));
            return;
        }
        // 去噪：源图黑底带灰阶噪点，只把 <14 判黑不够。
        // 按亮度重建 alpha：暗噪点(<=40)全透明，40~140 淡入，>=140 纯白（去掉线条里的灰阶颗粒）。
        uint8_t* p = (uint8_t*)px;
        const size_t np = (size_t)w * h;
        std::vector<uint8_t> lum(np);
        for (size_t i = 0; i < np; ++i)
        {
            const uint8_t* q = p + i * 4;
            lum[i] = std::max(q[0], std::max(q[1], q[2]));
        }
        for (size_t i = 0; i < np; ++i)
        {
            uint8_t* q = p + i * 4;
            const int v = lum[i];
            if (v <= 40)
            {
                q[0] = q[1] = q[2] = 0;
                q[3] = 0;
            }
            else
            {
                q[3] = (uint8_t)std::min(255, (v - 40) * 255 / 100);
                if (v >= 140) q[0] = q[1] = q[2] = 255;
            }
        }
        s_w = (int)w;
        s_h = (int)h;
        s_tex = std::make_shared<Walnut::Image>(w, h, Walnut::ImageFormat::RGBA, px);
        std::free(px);
    }
    if (!s_tex)
        return;

    // ---- 等比居中显示 ----
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float scale = std::min(avail.x / (float)s_w, avail.y / (float)s_h);
    const ImVec2 renderSz((float)s_w * scale, (float)s_h * scale);
    const ImVec2 canvasTL = ImGui::GetCursorScreenPos();
    const ImVec2 imgOrigin(canvasTL.x + (avail.x - renderSz.x) * 0.5f,
        canvasTL.y + (avail.y - renderSz.y) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(imgOrigin);
    ImGui::Image(s_tex->GetDescriptorSet(), renderSz);

    auto P = [&](float x, float y) {
        return ImVec2(imgOrigin.x + x * scale, imgOrigin.y + y * scale);
    };

    // ---- 按键 / 扳机 / 摇杆高亮（模拟量按数值淡入深）----
    {
        for (const auto& sp : kPadSpots)
        {
            // 绑定的物理控件：细蓝圈；当前选中的字段 -> 粗蓝圈 + 名字；悬停显示提示
            {
                std::string boundField;
                const bool bound = SpotBound(mapper, sp.name, boundField);
                const ImVec2 c(imgOrigin.x + sp.nx * renderSz.x, imgOrigin.y + sp.ny * renderSz.y);
                const bool sel = (!mapper.GetSelectedKey().empty() && boundField == mapper.GetSelectedKey());
                if (bound && mapper.gamepad_type == InputType::Custom)
                {
                    dl->AddCircle(c, sp.r * scale, IM_COL32(80, 170, 255, sel ? 255 : 200), 0,
                        (sel ? 3.0f : 1.6f) * scale);
                    if (sel)
                        dl->AddText(ImVec2(c.x - sp.r * scale, c.y - sp.r * scale - 15.0f * scale),
                            IM_COL32(140, 200, 255, 255), boundField.c_str());
                }
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const float dx = mouse.x - c.x, dy = mouse.y - c.y;
                if (dx * dx + dy * dy <= (sp.r * scale) * (sp.r * scale))
                {
                    dl->AddCircle(c, sp.r * scale, IM_COL32(255, 255, 255, 200), 0, 1.5f * scale);
                    if (bound)
                        ImGui::SetTooltip("%s ← %s", boundField.c_str(), sp.name);
                    else
                        ImGui::SetTooltip(TR("%s (unbound)"), sp.name);
                }
            }
            const float v = val(sp.name);
            const float clamped = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
            if (clamped <= 0.02f)
                continue;
            const ImVec2 c(imgOrigin.x + sp.nx * renderSz.x, imgOrigin.y + sp.ny * renderSz.y);
            if (std::strcmp(sp.name, "LT") == 0 || std::strcmp(sp.name, "RT") == 0)
            {
                // 扳机：越按越大越亮
                const float r = sp.r * scale * (0.55f + 0.75f * clamped);
                dl->AddCircleFilled(c, r, IM_COL32(255, 170, 40, (int)(60 + 195 * clamped)));
                dl->AddCircle(c, r, IM_COL32(255, 210, 120, 200), 0, 2.0f * scale);
            }
            else
            {
                const float r = sp.r * scale * (1.0f + 0.15f * clamped);
                dl->AddCircleFilled(c, r, IM_COL32(255, 170, 40, (int)(90 + 165 * clamped)));
            }
        }

        // 摇杆：中心到当前位置的连线 + 随幅度变大变亮的小球
        auto drawStick = [&](const char* cxName, const char* cyName, float nx, float ny, float radius) {
            const float ax = val(cxName);
            const float ay = val(cyName);
            const float mag = std::max(std::fabs(ax), std::fabs(ay));
            const ImVec2 c(imgOrigin.x + nx * renderSz.x, imgOrigin.y + ny * renderSz.y);
            const float travel = radius * scale * 0.85f;
            const ImVec2 p(c.x + ax * travel, c.y + ay * travel);
            if (mag > 0.02f)
                dl->AddLine(c, p, IM_COL32(120, 230, 140, 160), 2.0f * scale);
            const float dot = (5.0f + 4.0f * mag) * scale;
            dl->AddCircleFilled(p, dot, IM_COL32(90, 220, 120, (int)(90 + 165 * std::min(1.0f, mag * 1.4f))));
            dl->AddCircle(p, dot, IM_COL32(180, 255, 200, 220), 0, 1.5f * scale);
        };
        drawStick("LSX", "LSY", kLSx, kLSy, 42.0f);
        drawStick("RSX", "RSY", kRSx, kRSy, 42.0f);
    }
}
void InputEditor::DrawKeyGrid(InputMapper& mapper, bool analog, float height)
{
    const char* label = analog ? "ANALOG ACTIONS" : "DIGITAL ACTIONS";
    const char* childId = analog ? "##Analog" : "##Digital";
    const char* ctxId = analog ? "##AnalogCtx" : "##DigitalCtx";
    const char* addLabel = analog ? "Add Analog Key" : "Add Digital Key";
    const char* keyPrefix = analog ? "Axis" : "Key";
    ImVec4 selectedColor = analog ? ImVec4(0, 0.6f, 1, 1) : ImVec4(1, 0.5f, 0, 1);
    ImGui::TextDisabled("%s", label);
    ImGui::BeginChild(childId, ImVec2(0, height), true);
    int count = 0;
    for (auto& m : mapper.mappings)
    {
        if (m.is_analog != analog) continue;
        ImGui::PushID(m.key_id);
        // --- 内联改名模式 ---
        if (mapper.IsRenaming(m.key_id))
        {
            ImGui::SetNextItemWidth(180);
            if (!ImGui::IsAnyItemActive())
                ImGui::SetKeyboardFocusHere();      // 进入改名时自动获得焦点
            char* renameBuf = mapper.GetRenameBuffer();
            bool confirm = ImGui::InputText("##rename", renameBuf, 128,
                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            bool canceled = ImGui::IsItemDeactivatedAfterEdit()
                && !ImGui::IsKeyDown(ImGuiKey_Enter)
                && !ImGui::IsKeyDown(ImGuiKey_KeypadEnter);
            if (confirm || canceled)
                mapper.EndRename(confirm && renameBuf[0] != '\0');
        }
        else
        {
            bool selected = (mapper.GetSelectedKey() == m.key_name);
            if (selected)
                ImGui::PushStyleColor(ImGuiCol_Button, selectedColor);
            else if (m.is_bound)
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 1, 0.5f, 1));
            {
                char cap[96];
                if (m.is_bound && !m.gamepad_key.empty() && m.gamepad_key != m.key_name)
                    std::snprintf(cap, sizeof(cap), "%s\n[%s]", m.key_name.c_str(), m.gamepad_key.c_str());
                else
                    std::snprintf(cap, sizeof(cap), "%s", m.key_name.c_str());
                if (ImGui::Button(cap, ImVec2(180, 45)))
                    mapper.SetSelectedKey(m.key_name);
            }
            // 双击进入内联改名
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                mapper.BeginRename(m.key_id, m.key_name);
            if (selected || m.is_bound)
                ImGui::PopStyleColor();
        }
        // 右键菜单（仅保留删除）
        if (ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem(TR("Delete")))
                mapper.SetPendingDeleteKeyId(m.key_id);
            ImGui::EndPopup();
        }
        ImGui::PopID();
        if (++count % 6 != 0)
            ImGui::SameLine();
    }
    // 右键空白区域添加按键
    if (ImGui::BeginPopupContextWindow(ctxId,
        ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem(addLabel))
        {
            int n = 1;
            while (true)
            {
                std::string name = std::string(keyPrefix) + std::to_string(n);
                bool dup = false;
                for (auto& m : mapper.mappings)
                    if (m.key_name == name) { dup = true; break; }
                if (!dup) { mapper.AddKey(name, analog); break; }
                ++n;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::EndChild();
}
void InputEditor::DrawInputMapper(InputMapper& mapper)
{
    // 任何"被显示出来"的 mapper 都在这里取一次当前字段值（从 InputRuntime，
    // 不轮询硬件）。否则只有被 App 显式喂值的实例才有数据，其它面板会全是 0。
    // 实时值：优先用运行期编译好的字段；若这份 .input 没被工程引用（或工程还没编译），
    // 就用本文件自己的 source 直接采样一次——保证编辑器里永远能看到手柄/键盘动作。
    {
        std::map<std::string, float> fields;
        bool got = input::InputRuntime::Get().ApplyFirst(fields) && !fields.empty();
        bool mine = false;
        if (got && !mapper.deviceName.empty())
        {
            const std::string pre = mapper.deviceName + ".";
            for (const auto& kv : fields)
                if (kv.first.rfind(pre, 0) == 0) { mine = true; break; }
        }
        if (!mine)
        {
            input::PadSource src;
            src.kind = mapper.sourceKind;
            src.index = mapper.sourceIndex;
            auto snap = input::DeviceRegistry::Get().Latest(src);
            {
                // 用本文件的字段表编译一次（缓存到 mapper 变化为止）
                static std::string s_sig;
                static input::GraphInput s_gp;
                const std::string sig = mapper.gamepad_type == InputType::Keyboard ? "kb"
                    : (mapper.gamepad_type == InputType::Custom ? ("custom:" + mapper.baseType) : "xbox");
                if (s_sig != sig)
                {
                    s_sig = sig;
                    std::set<std::string> axes, btns;
                    for (const auto& m : mapper.mappings)
                        (m.is_analog ? axes : btns).insert(m.key_name);
                    std::vector<std::string> errs;
                    // 自定义类型的绑定表：字段名 → 物理键（编辑器预览也要传，否则会报缺 physical）
                    std::map<std::string, std::string> phys;
                    for (const auto& mp : mapper.mappings)
                        if (mp.is_bound && !mp.gamepad_key.empty() && mp.gamepad_key != mp.key_name)
                            phys[mp.key_name] = mp.gamepad_key;
                    s_gp.Compile(axes, btns, errs, phys, mapper.deviceName,
                        mapper.gamepad_type == InputType::Custom ? mapper.baseType
                        : (mapper.gamepad_type == InputType::Keyboard ? "keyboard" : "xbox"),
                        mapper.gamepad_type == InputType::Custom);
                    for (const auto& e : errs)
                        WL_WARN_TAG("GAMEPAD", "'{}': {}", mapper.deviceName, e);
                }
                if (s_gp.Count() > 0)
                {
                    std::map<std::string, float> own;
                    s_gp.Apply(*snap, own);
                    for (const auto& kv : own)
                        fields[kv.first] = kv.second;
                    got = !fields.empty();
                }
            }
        }
        if (got)
            mapper.ApplyFields(fields);
        // 物理键的实时值单独喂一份：绑定时 BindKey() 读的是 m_RawKeyValues[物理键名]，
        // 与"字段值"是两回事（自定义字段名不参与绑定匹配）
        {
            input::PadSource psrc;
            psrc.kind = mapper.sourceKind;
            psrc.index = mapper.sourceIndex;
            auto psnap = input::DeviceRegistry::Get().Latest(psrc);
            if (psnap && psnap->connected)
            {
                auto feed = [&](const std::vector<KeyInfo>& list) {
                    for (const auto& k : list)
                        mapper.SetRawKeyValue(k.name, SnapshotValue(*psnap, k.name));
                };
                if (mapper.gamepad_type == InputType::Keyboard ||
                    (mapper.gamepad_type == InputType::Custom && mapper.baseType == "keyboard"))
                    mapper.RebuildKeyboardKeys();
                feed(mapper.GetActivePhysicalKeys());   // 按模板喂全部物理键，绑定时才有值
            }
        }
    }
    // --- 手柄类型选择 ---
    ImGui::SetNextItemWidth(180.0f);
    int typeIdx = (int)mapper.gamepad_type;
    if (ImGui::Combo("Input Type", &typeIdx, "Xbox\0Keyboard\0Custom\0\0"))
    {
        mapper.gamepad_type = (InputType)typeIdx;
        mapper.inputType = (typeIdx == 1) ? "keyboard" : (typeIdx == 2 ? "custom" : "xbox");
        // 类型换了，来源也要跟着合法：键盘↔手柄 不允许错配
        if (mapper.gamepad_type == InputType::Keyboard)
        {
            mapper.sourceKind = "keyboard";
            mapper.sourceIndex = 0;
        }
        else if (mapper.sourceKind == "keyboard" || mapper.sourceKind.empty())
        {
            mapper.sourceKind = "xinput";
            mapper.sourceIndex = 0;
        }
    }
    if (mapper.gamepad_type == InputType::Custom)
    {
        int baseIdx = (mapper.baseType == "keyboard") ? 1 : 0;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::Combo("Template", &baseIdx, "Xbox\0Keyboard\0\0"))
        {
            mapper.baseType = (baseIdx == 1) ? "keyboard" : "xbox";
            const bool kb = (mapper.baseType == "keyboard");
            if (kb) { mapper.sourceKind = "keyboard"; mapper.sourceIndex = 0; }
            else if (mapper.sourceKind == "keyboard") { mapper.sourceKind = "xinput"; mapper.sourceIndex = 0; }
        }
    }
    // --- 来源：只列已连接的手柄（XInput / DirectInput），不支持自动切换 ---
    {
        const bool kbSource = (mapper.gamepad_type == InputType::Keyboard ||
            (mapper.gamepad_type == InputType::Custom && mapper.baseType == "keyboard"));
        ImGui::SameLine();
        if (kbSource)
        {
            mapper.sourceKind = "keyboard";
            mapper.sourceIndex = 0;
            // 键盘由系统汇总，只有这一项可选（保持一致的下拉外观）
            ImGui::SetNextItemWidth(200.0f);
            if (ImGui::BeginCombo("Source", TR("Keyboard")))
            {
                ImGui::Selectable(TR("Keyboard (system-wide, multiple devices cannot be distinguished)"), true);
                ImGui::EndCombo();
            }
        }
        else
        {
            static std::vector<input::DeviceRegistry::DeviceChoice> s_choices;
            static double s_probeAt = 0.0;
            const double now = ImGui::GetTime();
            // 每 2 秒刷新一次（只保留已连接的手柄）
            if (s_choices.empty() || now - s_probeAt > 2.0)
            {
                s_choices.clear();
                for (const auto& d : input::DeviceRegistry::ListChoices())
                {
                    if (!d.connected)
                        continue;
                    if (d.key.rfind("keyboard", 0) == 0 || d.key.rfind("auto", 0) == 0)
                        continue;
                    s_choices.push_back(d);
                }
                s_probeAt = now;
            }
            const std::string curKey = mapper.sourceKind + ":" + std::to_string(mapper.sourceIndex);
            std::string curLabel = "（未连接）";
            for (const auto& d : s_choices)
                if (d.key == curKey) { curLabel = d.label; break; }
            ImGui::SetNextItemWidth(240.0f);
            if (ImGui::BeginCombo("Source", curLabel.c_str()))
            {
                if (s_choices.empty())
                    ImGui::TextDisabled(TR("No gamepad detected"));
                for (const auto& d : s_choices)
                {
                    const bool sel = (d.key == curKey);
                    if (ImGui::Selectable(d.label.c_str(), sel))
                    {
                        const size_t colon = d.key.find(':');
                        mapper.sourceKind = d.key.substr(0, colon);
                        mapper.sourceIndex = std::atoi(d.key.c_str() + colon + 1);
                    }
                    if (sel)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        }
    }
    mapper.RefreshBoundKeys();
    mapper.TickBinding();   // 点键后推手柄/按键盘即完成绑定
    // --- 设备状态：当前来源是否连上（连不上就别指望图上有反应）---
    {
        input::PadSource st;
        st.kind = mapper.sourceKind;
        st.index = mapper.sourceIndex;
        auto snap = input::DeviceRegistry::Get().Latest(st);
        const bool conn = snap && snap->connected;
        const std::string backend = snap ? snap->backend : std::string("?");
        if (conn)
            ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f), TR("%s:%d  Connected (%s)"),
                mapper.sourceKind.c_str(), mapper.sourceIndex, backend.c_str());
        else
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), TR("%s:%d  Not connected -> select the actual device in Source above"),
                mapper.sourceKind.c_str(), mapper.sourceIndex);
    }
    // --- 绑定状态提示：点了字段之后按物理键即可绑定 ---
    if (!mapper.GetSelectedKey().empty())
    {
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f),
            "已选中 '%s' —— 现在按手柄/键盘上的键即可绑定（Esc 取消）", mapper.GetSelectedKey().c_str());
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            mapper.SetSelectedKey("");
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const bool fixedFields = (mapper.gamepad_type != InputType::Custom);
    // 非 custom：字段由类型定死，不显示 digital/analog 编辑栏
    if (fixedFields)
    {
        ImGui::TextDisabled(TR("Fields are fixed by input type (Xbox / keyboard). Add and remap fields only for custom types."));
    }
    else
    {
        DrawKeyGrid(mapper, false, avail.y * 0.22f);
    }
    // --- 画布 ---
    // 固定字段类型没有下面的编辑栏 → 画布直接吃满剩余高度（图片尽量放大）
    ImGui::BeginChild("##Canvas", ImVec2(0, fixedFields ? 0.0f : avail.y * 0.55f), false);
    if (mapper.gamepad_type == InputType::Xbox ||
        (mapper.gamepad_type == InputType::Custom && mapper.baseType != "keyboard"))
    {
        // 原生矢量绘制，不依赖 png（无黑边）
        DrawXboxCanvas(mapper);
    }
    else if (mapper.gamepad_type == InputType::Keyboard ||
             (mapper.gamepad_type == InputType::Custom && mapper.baseType == "keyboard"))
    {
        mapper.RebuildKeyboardKeys();
        DrawKeyboardCanvas(mapper);
    }
    else
    {
        mapper.RebuildKeyboardKeys();
        DrawKeyboardCanvas(mapper);
    }
    ImGui::EndChild();
    if (!fixedFields)
    {
        // --- 模拟按键区域（仅自定义） ---
        DrawKeyGrid(mapper, true, 0);
    }
    // --- 延迟删除 ---
    mapper.ProcessPendingDeletes();
}
void InputEditor::DrawKeyboardCanvas(InputMapper& mapper)
{
    auto live = LiveSnapshot(mapper);
    // ---- 键盘图（一次性加载，透明背景直接叠在深色底上）----
    static std::shared_ptr<Walnut::Image> s_tex;
    static int s_w = 0, s_h = 0;
    if (!s_tex)
    {
        const std::string path = FileManager::GetExeDir() + "..\\..\\..\\asset\\picture\\keyboardmap.png";
        std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
        if (in.is_open())
        {
            std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            uint32_t w = 0, h = 0;
            void* px = Walnut::Image::Decode(bytes.data(), bytes.size(), w, h);
            if (px && w && h)
            {
                s_w = (int)w;
                s_h = (int)h;
                s_tex = std::make_shared<Walnut::Image>(w, h, Walnut::ImageFormat::RGBA, px);
                std::free(px);
            }
        }
        if (!s_tex)
        {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), TR("Failed to load keyboard map: keyboardmap.png"));
            return;
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float scale = std::min(avail.x / (float)s_w, avail.y / (float)s_h);
    const ImVec2 renderSz((float)s_w * scale, (float)s_h * scale);
    const ImVec2 canvasTL = ImGui::GetCursorScreenPos();
    const ImVec2 imgOrigin(canvasTL.x + (avail.x - renderSz.x) * 0.5f,
        canvasTL.y + (avail.y - renderSz.y) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(imgOrigin);
    ImGui::Image(s_tex->GetDescriptorSet(), renderSz);

    // ---- 按键点亮：按 rect 填充暖色，越"深"越不透明 ----
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const std::string selectedKey = mapper.GetSelectedKey();
    for (const auto& ks : kKeySpots)
    {
        const ImVec2 c(imgOrigin.x + ks.nx * renderSz.x, imgOrigin.y + ks.ny * renderSz.y);
        const float hw = ks.nw * renderSz.x * 0.5f;
        const float hh = ks.nh * renderSz.y * 0.5f;
        const float rnd = 5.0f * scale;
        const bool hovered = (mouse.x >= c.x - hw && mouse.x <= c.x + hw &&
                              mouse.y >= c.y - hh && mouse.y <= c.y + hh);

        std::string boundField;
        const bool bound = SpotBound(mapper, ks.name, boundField);

        // 已占用（仅自定义）：细蓝框；若正是当前选中字段 -> 粗蓝框 + 名字
        if (bound && mapper.gamepad_type == InputType::Custom)
        {
            const bool isSel = (!selectedKey.empty() && boundField == selectedKey);
            dl->AddRect(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x + hw, c.y + hh),
                IM_COL32(80, 170, 255, isSel ? 255 : 200), rnd, 0, (isSel ? 3.0f : 1.6f) * scale);
            if (isSel)
                dl->AddText(ImVec2(c.x - hw, c.y - hh - 15.0f * scale),
                    IM_COL32(140, 200, 255, 255), boundField.c_str());
        }
        // 悬停提示：这个键绑给了谁 / 空闲
        if (hovered)
        {
            dl->AddRect(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x + hw, c.y + hh),
                IM_COL32(255, 255, 255, 200), rnd, 0, 1.5f * scale);
            if (bound)
                ImGui::SetTooltip("%s ← %s", boundField.c_str(), ks.name);
            else
                ImGui::SetTooltip(TR("%s (unbound)"), ks.name);
        }

        int code = 0;
        const bool down = (live && live->connected && input::FindKeyCode(ks.name, code) && live->KeyDown(code));
        if (!down)
            continue;
        dl->AddRectFilled(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x + hw, c.y + hh),
            IM_COL32(255, 170, 40, 230), rnd);
        dl->AddRect(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x + hw, c.y + hh),
            IM_COL32(255, 210, 130, 220), rnd, 0, 1.6f * scale);
    }
}
