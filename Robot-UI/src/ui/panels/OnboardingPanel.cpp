// ============================================================================
// File   : Robot-UI/src/ui/panels/OnboardingPanel.cpp
// Module : UI / Panels
// Brief  : 实现 10 章节交互式新手引导浮层、聚光灯高亮与手势动效演示
// Details:
//   - 定义 10 个引导章节数据，实现 Start/Stop、EnterStep 与 UpdateSubTasks 推进
//   - 通过 DrawHudReticle、DrawMotionDemo 等函数绘制聚光灯、光束及光标动效
//   - 基于 CurrentPalette 适配明暗主题，渲染手势芯片、子任务行及上下步导航按钮
// ============================================================================
#include "ui/panels/OnboardingPanel.h"
#include "core/StringUtil.h"
#include "ui/common/UiTargets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

// 匿名命名空间，封装数学插值、主题色板及引导绘制辅助函数
namespace
{
    // ----------------------------------------------------------------------------
    // 数学插值与工具函数
    // ----------------------------------------------------------------------------
    constexpr float kPi = 3.14159265f;
    constexpr int   kChapterCount = 10;

    float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

    // 在上下界可能倒置时返回中点以安全限幅的数值钳位函数
    float SafeClamp(float v, float lo, float hi)
    {
        if (lo > hi)
            return (lo + hi) * 0.5f;
        return v < lo ? lo : (v > hi ? hi : v);
    }

    // 三次方缓出函数，用于点击波纹等快速启动后平缓减速动画
    float EaseOutCubic(float t)
    {
        t = Clamp01(t);
        const float u = 1.0f - t;
        return 1.0f - u * u * u;
    }

    // 三次方缓入缓出函数，提供平滑对称的过渡插值曲线
    float EaseInOutCubic(float t)
    {
        t = Clamp01(t);
        return t < 0.5f ? (4.0f * t * t * t) : (1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f);
    }

    // 带回弹过冲效果的三次方缓出函数，用于引导元素弹出动效
    float EaseOutBack(float t)
    {
        t = Clamp01(t);
        const float c1 = 1.70158f;
        const float c3 = c1 + 1.0f;
        const float u = t - 1.0f;
        return 1.0f + c3 * u * u * u + c1 * u * u;
    }

    ImVec2 LerpVec(ImVec2 a, ImVec2 b, float t)
    {
        return ImVec2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
    }

    ImVec4 MixColor(ImVec4 a, ImVec4 b, float t)
    {
        return ImVec4(
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t,
            a.w + (b.w - a.w) * t);
    }

    // 计算颜色感知亮度值，用于主题明暗判定与前景对比度自适应
    float Luma(ImVec4 c)
    {
        return 0.299f * c.x + 0.587f * c.y + 0.114f * c.z;
    }

    // 根据四个控制点计算三次贝塞尔曲线在参数 t 处的坐标
    ImVec2 EvalCubicBezier(ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3, float t)
    {
        const float u = 1.0f - t;
        const float tt = t * t;
        const float uu = u * u;
        const float uuu = uu * u;
        const float ttt = tt * t;
        return ImVec2(
            uuu * p0.x + 3.0f * uu * t * p1.x + 3.0f * u * tt * p2.x + ttt * p3.x,
            uuu * p0.y + 3.0f * uu * t * p1.y + 3.0f * u * tt * p2.y + ttt * p3.y);
    }

    // 在不改变 RGB 分量的前提下按比例缩放 ImU32 透明度
    ImU32 WithAlpha(ImU32 col, float mul)
    {
        const unsigned a = (col >> IM_COL32_A_SHIFT) & 0xFFu;
        const unsigned na = (unsigned)std::clamp((int)std::lround((float)a * Clamp01(mul)), 0, 255);
        return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (na << IM_COL32_A_SHIFT);
    }

    // 忽略大小写判断路径字符串是否以指定扩展名结尾
    bool HasExt(const std::string& path, const char* target)
    {
        if (path.empty() || !target) return false;
        const size_t dot = path.find_last_of('.');
        if (dot == std::string::npos) return false;
        return rui::ToLower(path.substr(dot)) == target;
    }

    // ----------------------------------------------------------------------------
    // 主题色板与自适应配色
    // ----------------------------------------------------------------------------
    // 存储适配当前 ImGui 深浅主题的引导卡片与 HUD 语义色板
    struct ThemePalette
    {
        bool   light = false;
        ImVec4 bg;
        ImVec4 border;
        ImVec4 sep;
        ImVec4 text;
        ImVec4 textMuted;
        ImVec4 pillBg;
        ImVec4 pillHover;
        ImVec4 btnBg;
        ImVec4 btnHover;
        ImVec4 accent;
        ImVec4 accentHover;
        ImVec4 accentText;
        ImVec4 accentSoftBg;
        ImVec4 accentInk;
        ImVec4 success;
        ImVec4 successHover;
        ImVec4 successSoftBg;
        ImVec4 successInk;
        ImU32  veilCol;
        ImU32  hudAccent;
        ImU32  hudAmber;
        ImU32  hudSuccess;
        ImU32  shadowBase;
    };

    // 从当前 ImGui 样式提取主色并自适应推导明暗两套引导色板
    ThemePalette CurrentPalette()
    {
        const ImVec4 winBg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
        const ImVec4 popBg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
        const ImVec4 styleTxt = ImGui::GetStyleColorVec4(ImGuiCol_Text);
        const ImVec4 styleMuted = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        const ImVec4 styleBorder = ImGui::GetStyleColorVec4(ImGuiCol_Border);
        const ImVec4 styleBtn = ImGui::GetStyleColorVec4(ImGuiCol_Button);
        const ImVec4 styleBtnHov = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        const ImVec4 styleCheck = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);

        // 依据窗口背景感知明度判定当前是否处于浅色主题
        const bool isLight = Luma(winBg) > 0.50f;
        ThemePalette p{};
        p.light = isLight;

        const ImVec4 baseBg = (popBg.w > 0.85f) ? popBg : winBg;
        if (isLight)
        {
            p.bg = MixColor(ImVec4(baseBg.x, baseBg.y, baseBg.z, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.65f);
            p.border = MixColor(ImVec4(styleBorder.x, styleBorder.y, styleBorder.z, 1.0f), p.bg, 0.20f);
            p.sep = MixColor(p.border, p.bg, 0.45f);
            p.text = (Luma(styleTxt) < 0.45f) ? ImVec4(styleTxt.x, styleTxt.y, styleTxt.z, 1.0f)
                                              : ImVec4(0.11f, 0.135f, 0.18f, 1.0f);
            p.textMuted = (Luma(styleMuted) < 0.65f) ? ImVec4(styleMuted.x, styleMuted.y, styleMuted.z, 1.0f)
                                                     : MixColor(p.text, p.bg, 0.48f);
            p.pillBg = MixColor(p.bg, p.text, 0.065f);
            p.pillHover = MixColor(p.bg, p.text, 0.125f);
            p.btnBg = (styleBtn.w > 0.4f) ? MixColor(ImVec4(styleBtn.x, styleBtn.y, styleBtn.z, 1.0f), p.bg, 0.35f)
                                          : p.pillBg;
            p.btnHover = (styleBtnHov.w > 0.4f) ? MixColor(ImVec4(styleBtnHov.x, styleBtnHov.y, styleBtnHov.z, 1.0f), p.bg, 0.20f)
                                                : p.pillHover;
            p.veilCol = IM_COL32(20, 28, 42, 26);
            p.shadowBase = IM_COL32(15, 23, 42, 24);
        }
        else
        {
            p.bg = MixColor(ImVec4(baseBg.x, baseBg.y, baseBg.z, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.035f);
            p.border = MixColor(ImVec4(styleBorder.x, styleBorder.y, styleBorder.z, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.08f);
            p.sep = MixColor(p.border, p.bg, 0.45f);
            p.text = (Luma(styleTxt) > 0.55f) ? ImVec4(styleTxt.x, styleTxt.y, styleTxt.z, 1.0f)
                                              : ImVec4(0.92f, 0.94f, 0.97f, 1.0f);
            p.textMuted = (Luma(styleMuted) > 0.35f) ? ImVec4(styleMuted.x, styleMuted.y, styleMuted.z, 1.0f)
                                                     : MixColor(p.text, p.bg, 0.45f);
            p.pillBg = MixColor(p.bg, p.text, 0.075f);
            p.pillHover = MixColor(p.bg, p.text, 0.145f);
            p.btnBg = (styleBtn.w > 0.4f) ? MixColor(ImVec4(styleBtn.x, styleBtn.y, styleBtn.z, 1.0f), p.bg, 0.30f)
                                          : p.pillBg;
            p.btnHover = (styleBtnHov.w > 0.4f) ? MixColor(ImVec4(styleBtnHov.x, styleBtnHov.y, styleBtnHov.z, 1.0f), p.bg, 0.18f)
                                                : p.pillHover;
            p.veilCol = IM_COL32(6, 10, 18, 38);
            p.shadowBase = IM_COL32(0, 0, 0, 52);
        }

        ImVec4 rawAcc(styleCheck.x, styleCheck.y, styleCheck.z, 1.0f);
        const float maxC = std::max({ rawAcc.x, rawAcc.y, rawAcc.z });
        const float minC = std::min({ rawAcc.x, rawAcc.y, rawAcc.z });
        // 当 CheckMark 颜色饱和度过低时回退至默认蓝色强调色
        if ((maxC - minC) < 0.12f)
            rawAcc = isLight ? ImVec4(0.145f, 0.440f, 0.920f, 1.0f) : ImVec4(0.240f, 0.545f, 0.960f, 1.0f);

        p.accent = rawAcc;
        p.accentHover = isLight ? MixColor(p.accent, ImVec4(0, 0, 0, 1), 0.12f)
                                : MixColor(p.accent, ImVec4(1, 1, 1, 1), 0.12f);
        // 根据强调色明度自动反转前景文字颜色以保证对比度
        p.accentText = (Luma(p.accent) > 0.64f) ? ImVec4(0.08f, 0.10f, 0.14f, 1.0f)
                                                : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        p.accentSoftBg = MixColor(p.bg, p.accent, isLight ? 0.10f : 0.18f);
        p.accentInk = isLight ? MixColor(p.accent, ImVec4(0, 0, 0, 1), 0.22f)
                              : MixColor(p.accent, ImVec4(1, 1, 1, 1), 0.30f);

        p.success = isLight ? ImVec4(0.095f, 0.565f, 0.320f, 1.0f) : ImVec4(0.175f, 0.640f, 0.380f, 1.0f);
        p.successHover = isLight ? ImVec4(0.075f, 0.495f, 0.275f, 1.0f) : ImVec4(0.220f, 0.720f, 0.440f, 1.0f);
        p.successSoftBg = MixColor(p.bg, p.success, isLight ? 0.12f : 0.22f);
        p.successInk = isLight ? ImVec4(0.070f, 0.450f, 0.245f, 1.0f) : ImVec4(0.460f, 0.900f, 0.630f, 1.0f);

        p.hudAccent = ImGui::ColorConvertFloat4ToU32(p.accent);
        p.hudAmber = isLight ? IM_COL32(217, 119, 6, 255) : IM_COL32(251, 191, 36, 255);
        p.hudSuccess = ImGui::ColorConvertFloat4ToU32(p.success);
        return p;
    }

    // ----------------------------------------------------------------------------
    // 引导动效与控件绘制辅助
    // ----------------------------------------------------------------------------
    // 通过四层渐隐扩展矩形模拟引导卡片的柔和投影效果
    void DrawCardShadow(ImDrawList* dl, ImVec2 minPos, ImVec2 maxPos, float rounding, const ThemePalette& pal, float alpha)
    {
        for (int i = 4; i >= 1; --i)
        {
            const float spread = (float)i * 2.4f;
            const float yOff = (float)i * 1.1f;
            const float mul = (1.0f - (float)(i - 1) * 0.22f) * alpha;
            dl->AddRect(
                ImVec2(minPos.x - spread, minPos.y - spread * 0.6f + yOff),
                ImVec2(maxPos.x + spread, maxPos.y + spread + yOff),
                WithAlpha(pal.shadowBase, mul), rounding + spread * 0.5f, 0, 3.0f);
        }
    }

    // 绘制矢量模拟光标并支持按压缩放与旁侧操作提示徽章
    void DrawVectorCursor(ImDrawList* dl, ImVec2 tip, float pressScale, bool pressed,
        ImU32 badgeBg, const char* hint, const ThemePalette& pal, float alpha)
    {
        // 按压时轻微缩小光标轮廓以模拟鼠标点击下沉反馈
        const float sc = 1.0f - 0.14f * Clamp01(pressScale);
        const ImVec2 raw[7] = {
            { 0.0f,  0.0f },
            { 0.0f, 20.5f },
            { 4.8f, 16.0f },
            { 8.6f, 23.0f },
            { 11.4f, 21.6f },
            { 7.6f, 14.8f },
            { 14.0f, 14.8f }
        };
        ImVec2 pts[7];
        ImVec2 shadowPts[7];
        for (int i = 0; i < 7; ++i)
        {
            pts[i] = ImVec2(tip.x + raw[i].x * sc, tip.y + raw[i].y * sc);
            shadowPts[i] = ImVec2(pts[i].x + 2.0f, pts[i].y + 2.5f);
        }

        dl->AddConvexPolyFilled(shadowPts, 7, WithAlpha(IM_COL32(0, 0, 0, 95), alpha));

        const ImU32 fillCol = pressed ? badgeBg : (pal.light ? IM_COL32(24, 32, 48, 255) : IM_COL32(252, 254, 255, 255));
        const ImU32 strokeCol = pal.light ? IM_COL32(255, 255, 255, 255) : IM_COL32(16, 20, 28, 255);
        dl->AddConvexPolyFilled(pts, 7, WithAlpha(fillCol, alpha));
        dl->AddPolyline(pts, 7, WithAlpha(strokeCol, alpha), ImDrawFlags_Closed, 2.0f);

        if (hint && *hint)
        {
            const ImVec2 ts = ImGui::CalcTextSize(hint);
            const float padX = 7.0f;
            const float padY = 3.5f;
            const ImVec2 bMin(tip.x + 17.0f, tip.y + 10.0f);
            const ImVec2 bMax(bMin.x + ts.x + padX * 2.0f, bMin.y + ts.y + padY * 2.0f);
            dl->AddRectFilled(ImVec2(bMin.x + 1.5f, bMin.y + 2.0f), ImVec2(bMax.x + 1.5f, bMax.y + 2.0f),
                WithAlpha(IM_COL32(0, 0, 0, 70), alpha), 6.0f);
            dl->AddRectFilled(bMin, bMax, WithAlpha(badgeBg, 0.96f * alpha), 6.0f);
            dl->AddRect(bMin, bMax, WithAlpha(IM_COL32(255, 255, 255, 90), alpha), 6.0f, 0, 1.0f);
            dl->AddText(ImVec2(bMin.x + padX, bMin.y + padY),
                WithAlpha(IM_COL32(255, 255, 255, 255), alpha), hint);
        }
    }

    // 在指定中心绘制随相位扩散渐隐的双层点击波纹动效
    void DrawClickRipple(ImDrawList* dl, ImVec2 center, float phase, ImU32 col, float alpha, float maxRadius = 26.0f)
    {
        if (phase <= 0.0f || phase >= 1.0f)
            return;
        const float r = 4.0f + EaseOutCubic(phase) * maxRadius;
        const float a = (1.0f - phase) * alpha;
        dl->AddCircleFilled(center, 4.5f * (1.0f - phase * 0.5f), WithAlpha(col, 0.55f * a), 24);
        dl->AddCircle(center, r, WithAlpha(col, 0.90f * a), 28, 2.4f);
        // 主波纹展开至 16% 相位后叠加次级内圈波纹增强层次感
        if (phase > 0.16f)
        {
            const float p2 = Clamp01((phase - 0.16f) / 0.84f);
            const float r2 = 3.0f + EaseOutCubic(p2) * (maxRadius * 0.72f);
            dl->AddCircle(center, r2, WithAlpha(col, 0.50f * (1.0f - p2) * alpha), 24, 1.6f);
        }
    }

    // 沿矩形四边按固定步长分段绘制高亮虚线框
    void DrawDashedRect(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thick = 2.0f, float dash = 7.0f, float gap = 5.0f)
    {
        auto segLine = [&](ImVec2 p0, ImVec2 p1) {
            const float len = std::hypot(p1.x - p0.x, p1.y - p0.y);
            if (len < 1.0f) return;
            const float ux = (p1.x - p0.x) / len;
            const float uy = (p1.y - p0.y) / len;
            for (float d = 0.0f; d < len; d += dash + gap)
            {
                const float d2 = std::min(len, d + dash);
                dl->AddLine(ImVec2(p0.x + ux * d, p0.y + uy * d),
                            ImVec2(p0.x + ux * d2, p0.y + uy * d2), col, thick);
            }
        };
        segLine(ImVec2(a.x, a.y), ImVec2(b.x, a.y));
        segLine(ImVec2(b.x, a.y), ImVec2(b.x, b.y));
        segLine(ImVec2(b.x, b.y), ImVec2(a.x, b.y));
        segLine(ImVec2(a.x, b.y), ImVec2(a.x, a.y));
    }

    // 解析键位与说明文本并支持自动换行的操作提示标签组
    void DrawGestureChips(const char* const chips[3], const ThemePalette& pal)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float startX = ImGui::GetCursorScreenPos().x;
        const float maxX = startX + ImGui::GetContentRegionAvail().x;
        float x = startX;
        float y = ImGui::GetCursorScreenPos().y;
        const float lineH = ImGui::GetTextLineHeight() + 8.0f;

        for (int i = 0; i < 3; ++i)
        {
            if (!chips[i] || !*chips[i])
                continue;
            // 以竖线分隔键位徽章与说明文字，无分隔符则仅渲染单段标签
            const char* sep = std::strchr(chips[i], '|');
            std::string key = sep ? std::string(chips[i], sep - chips[i]) : std::string(chips[i]);
            std::string desc = sep ? std::string(sep + 1) : std::string();

            const ImVec2 ks = ImGui::CalcTextSize(key.c_str());
            const ImVec2 ds = desc.empty() ? ImVec2(0, 0) : ImGui::CalcTextSize(desc.c_str());
            const float keyW = ks.x + 10.0f;
            const float totalW = keyW + (desc.empty() ? 0.0f : (ds.x + 12.0f));

            if (x > startX && x + totalW > maxX)
            {
                x = startX;
                y += lineH + 5.0f;
            }

            const ImVec2 cMin(x, y);
            const ImVec2 cMax(x + totalW, y + lineH);
            dl->AddRectFilled(cMin, cMax, ImGui::ColorConvertFloat4ToU32(pal.pillBg), 5.0f);
            dl->AddRect(cMin, cMax, ImGui::ColorConvertFloat4ToU32(pal.sep), 5.0f, 0, 1.0f);

            const ImVec2 kMin(cMin.x + 2.0f, cMin.y + 2.0f);
            const ImVec2 kMax(cMin.x + keyW, cMax.y - 2.0f);
            dl->AddRectFilled(kMin, kMax, ImGui::ColorConvertFloat4ToU32(pal.accentSoftBg), 4.0f);
            dl->AddText(ImVec2(kMin.x + 4.0f, cMin.y + 4.0f),
                ImGui::ColorConvertFloat4ToU32(pal.accentInk), key.c_str());
            if (!desc.empty())
            {
                dl->AddText(ImVec2(kMax.x + 5.0f, cMin.y + 4.0f),
                    ImGui::ColorConvertFloat4ToU32(pal.text), desc.c_str());
            }
            x += totalW + 6.0f;
        }
        // 手动推进屏幕光标后追加零尺寸 Dummy 以更新 ImGui 区域边界
        ImGui::SetCursorScreenPos(ImVec2(startX, y + lineH + 2.0f));
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }

    // 绘制带状态图标与自适应换行的子任务条目并响应点击
    bool DrawSubTaskRow(int idx, const char* label, bool active, bool done, const ThemePalette& pal)
    {
        const float w = ImGui::GetContentRegionAvail().x;
        const float padY = 7.0f;
        const float textMaxW = std::max(80.0f, w - 42.0f);
        const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, false, textMaxW);
        const float h = ts.y + padY * 2.0f;
        const ImVec2 p = ImGui::GetCursorScreenPos();

        ImGui::PushID(idx);
        const bool clicked = ImGui::InvisibleButton("##subtask", ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::PopID();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec4 bgV4 = done ? pal.successSoftBg : (active ? pal.accentSoftBg : (hovered ? pal.pillHover : pal.pillBg));
        ImU32 barCol = ImGui::ColorConvertFloat4ToU32(done ? pal.success : (active ? pal.accent : pal.border));
        ImVec4 txtCol = done ? pal.successInk : (active ? pal.accentInk : pal.textMuted);

        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::ColorConvertFloat4ToU32(bgV4), 6.0f);
        if (active || done)
            dl->AddRectFilled(ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + 3.5f, p.y + h - 2.0f), barCol, 2.0f);

        const ImVec2 iconC(p.x + 16.0f, p.y + h * 0.5f);
        if (done)
        {
            dl->AddCircleFilled(iconC, 7.0f, barCol, 20);
            dl->AddLine(ImVec2(iconC.x - 3.2f, iconC.y), ImVec2(iconC.x - 0.8f, iconC.y + 2.6f), IM_COL32(255, 255, 255, 255), 2.0f);
            dl->AddLine(ImVec2(iconC.x - 0.8f, iconC.y + 2.6f), ImVec2(iconC.x + 3.6f, iconC.y - 2.8f), IM_COL32(255, 255, 255, 255), 2.0f);
        }
        else if (active)
        {
            dl->AddCircle(iconC, 6.5f, barCol, 20, 1.8f);
            dl->AddCircleFilled(iconC, 3.0f, barCol, 16);
        }
        else
        {
            dl->AddCircle(iconC, 6.0f, ImGui::ColorConvertFloat4ToU32(pal.textMuted), 20, 1.4f);
        }

        // 保存 InvisibleButton 后的光标位置，文本换行绘制完毕后再恢复
        const ImVec2 savedCursor = ImGui::GetCursorScreenPos();
        const float wrapLocalX = ImGui::GetWindowContentRegionMax().x - 10.0f;
        ImGui::SetCursorScreenPos(ImVec2(p.x + 30.0f, p.y + padY));
        ImGui::PushTextWrapPos(wrapLocalX);
        ImGui::TextColored(txtCol, "%s", label);
        ImGui::PopTextWrapPos();
        ImGui::SetCursorScreenPos(savedCursor);
        return clicked;
    }
}

// ----------------------------------------------------------------------------
// 新手引导章节静态配置表
// ----------------------------------------------------------------------------
// 返回指定 1-based 章节索引对应的静态引导定义并做越界钳位
const OnboardingPanel::ChapterDef& OnboardingPanel::GetChapter(int step1Based)
{
    using MK = MotionKind;
    using PL = Placement;
    static const ChapterDef kChapters[kChapterCount] = {
        {
            "1 工程", "工程结构 · 打开逻辑图",
            { "单击|打开文件", "双击|重命名", "空白右键|新建文件" },
            1,
            {
                { "单击左侧 Demo.logic 打开逻辑图", "sidebar.file.logic", "sidebar.content", "单击打开", MK::ClickSpot },
                {}, {}
            },
            PL::Right
        },
        {
            "2 逻辑图", "逻辑节点图 (.logic)",
            { "拖标题|移动", "空白右键|新建", "点引脚 -> 再点|连线" },
            3,
            {
                { "拖动「输出」节点顶部的标题栏移动位置", "logic.node.out", "logic.canvas", "拖标题移动", MK::DragNode },
                { "在画布空白处右键，新建任意一个节点", "logic.canvas", "workspace.center", "右键新建", MK::RightClickLogic },
                { "点一下输出圆点松手，再点目标圆点连线（右键取消）", "logic.pin.out", "logic.node.key", "点引脚 -> 再点", MK::ClickToConnect }
            },
            PL::TopRight
        },
        {
            "3 协议", "通信协议 (.protocol)",
            { "拖方块|改字节序", "点方块|改属性", "右键空白|加字段" },
            2,
            {
                { "拖动横向帧条里的方块重排字节顺序", "proto.strip", "workspace.center", "拖动换序", MK::DragReorder },
                { "点击「协议类型」可在自定义帧与 MAVLink 插件间切换", "proto.type", "proto.link", "切换协议类型", MK::ClickSpot }
            },
            PL::TopRight
        },
        {
            "4 输入", "输入设备映射 (.input)",
            { "顶部|切 Xbox/键盘/自定义", "Custom|选字段后按物理键", nullptr },
            2,
            {
                { "点击 Input Type 下拉框，切到 Keyboard（键盘）", "input.type", "workspace.center", "切到键盘", MK::ClickSpot },
                { "按几下键盘按键（如 WASD），观察画布实时点亮", "input.canvas", "workspace.center", "按键盘试键", MK::KeyPressPulse }
            },
            PL::TopRight
        },
        {
            "5 图传源", "图传源配置 (.stream)",
            { "左侧|RTSP & 硬解", "右侧|GStreamer 属性", "右键属性|恢复默认" },
            2,
            {
                { "左侧填写 RTSP 地址（失焦生效）并选择硬件解码器", "stream.conn", "workspace.center", "配地址/硬解", MK::ClickSpot },
                { "右侧展开微调底层属性，改过的项右键可恢复默认", "stream.props", "workspace.center", nullptr, MK::FocusObserve }
            },
            PL::TopRight
        },
        {
            "6 视频图", "视频处理图 (.video)",
            { "拖节点|排版", "点 out -> 点 in|连线", "空白右键|加节点" },
            2,
            {
                { "拖动 Preview 节点或修改 slot 编号决定监视墙顺序", "video.node.preview", "video.canvas", "拖节点/改slot", MK::DragNode },
                { "在画布空白处右键，可添加 Preview / Record / Flip", "video.canvas", "workspace.center", "右键加节点", MK::RightClickVideo }
            },
            PL::TopRight
        },
        {
            "7 监视墙", "监视墙 (Monitor Wall)",
            { "左上|切 1-4 列", "有画面时双击|全屏", "按 slot|自动排序" },
            1,
            {
                { "当前未推流；联机运行视频图后按 slot 铺开，双击画面全屏", "panel.monitor_wall", "workspace.center", nullptr, MK::FocusObserve },
                {}, {}
            },
            PL::TopRight
        },
        {
            "8 预览", "本地预览 & 实时监控",
            { "预览|安全模拟不发实机", "联机|真机运行并锁编辑", nullptr },
            2,
            {
                { "点击顶部高亮的「预览」按钮启动本地安全模拟", "titlebar.preview", "titlebar.run", "点此预览", MK::ClickSpot },
                { "预览已启动！在左侧 Robot Status 实时查看通道与变量", "sidebar.content", "sidebar.content", nullptr, MK::FocusObserve }
            },
            PL::Bottom
        },
        {
            "9 快捷键", "选项 & 快捷键 (Option)",
            { "点击行|录制新键", "Esc|取消录制", "常规页|自动保存" },
            1,
            {
                { "点击右侧任意快捷键行并按下新组合（按 Esc 取消）", "panel.option.first_shortcut", "panel.option.shortcuts", "点击录制", MK::ClickSpot },
                {}, {}
            },
            PL::Right
        },
        {
            "10 插件", "原生扩展插件 (.ruiplug)",
            { "悬停后点齿轮|启停", "单击行|看详情", "24套主题|MAVLink" },
            1,
            {
                { "悬停左侧插件唤出右侧齿轮启停，单击整行看详情", "sidebar.ext.first", "sidebar.content", "悬停后点齿轮", MK::HoverThenGear },
                {}, {}
            },
            PL::Right
        }
    };
    return kChapters[std::clamp(step1Based - 1, 0, kChapterCount - 1)];
}

void OnboardingPanel::PersistVersion()
{
    if (m_Callbacks.onVersionChanged)
        m_Callbacks.onVersionChanged(m_Version);
}

// ----------------------------------------------------------------------------
// 引导流程生命周期与状态切换
// ----------------------------------------------------------------------------
// 启动引导流程，支持按帧延迟触发或在重置运行状态后立即进入初始步骤
void OnboardingPanel::Start(int delayFrames)
{
    if (delayFrames > 0)
    {
        m_PendingStart = true;
        m_DelayFrames = delayFrames;
        return;
    }
    m_PendingStart = false;
    m_Active = true;
    m_Closing = false;
    m_UsedSandbox = false;
    m_StartedSimDuringTour = false;
    m_GlobalAlpha = 0.0f;
    m_AnimTime = 0.0f;
    m_HasCurSpot = false;
    EnterStep(0);
}

// 请求结束引导流程，取消待启动状态并在激活时触发渐隐退出
void OnboardingPanel::Stop(bool completed)
{
    (void)completed;
    m_PendingStart = false;
    if (!m_Active)
        return;
    m_Closing = true;
}

// 切换至指定引导步骤，重置子任务与基线采样状态并按步骤联动打开对应视图或文件
void OnboardingPanel::EnterStep(int newStep)
{
    m_Step = newStep;
    m_StepTime = 0.0f;
    m_SubTime = 0.0f;
    m_ActiveSub = 0;
    m_SubDone[0] = m_SubDone[1] = m_SubDone[2] = false;
    m_CapturedBase = false;
    m_BaseLogicNodes = 0;
    m_BaseLogicLinks = 0;
    m_BaseVideoNodes = 0;
    m_BaseStreamProps = 0;
    m_BaseEnabledPlugins = -1;
    m_BaseProtocolType.clear();
    m_AutoAdvanceTimer = -1.0f;
    m_StepNeedCardPos = true;

    if (m_Step != 9 && m_Callbacks.closeOption)
        m_Callbacks.closeOption();

    switch (m_Step)
    {
    case 1:
        if (m_Callbacks.showSidebarView) m_Callbacks.showSidebarView(0);
        if (m_Callbacks.openWorkspaceFileByExt) m_Callbacks.openWorkspaceFileByExt(".rbt");
        break;
    case 2:
        if (m_Callbacks.showSidebarView) m_Callbacks.showSidebarView(0);
        if (m_Callbacks.openWorkspaceFileByExt) m_Callbacks.openWorkspaceFileByExt(".logic");
        break;
    case 3:
        if (m_Callbacks.openWorkspaceFileByExt) m_Callbacks.openWorkspaceFileByExt(".protocol");
        break;
    case 4:
        if (m_Callbacks.openWorkspaceFileByExt) m_Callbacks.openWorkspaceFileByExt(".input");
        break;
    case 5:
        if (m_Callbacks.openWorkspaceFileByExt) m_Callbacks.openWorkspaceFileByExt(".stream");
        break;
    case 6:
        if (m_Callbacks.openWorkspaceFileByExt) m_Callbacks.openWorkspaceFileByExt(".video");
        break;
    case 7:
        if (m_Callbacks.openMonitorWall) m_Callbacks.openMonitorWall();
        break;
    case 8:
        if (m_Callbacks.showSidebarView) m_Callbacks.showSidebarView(2);
        break;
    case 9:
        if (m_Callbacks.openOptionSection) m_Callbacks.openOptionSection(0);
        break;
    case 10:
        if (m_Callbacks.showSidebarView) m_Callbacks.showSidebarView(1);
        break;
    default:
        break;
    }
}

// 轮询LiveState判定当前步骤子任务完成状态，并在自动推进计时归零后进入下一步
void OnboardingPanel::UpdateSubTasks(float dt, const LiveState& st)
{
    if (m_Step < 1 || m_Step > kChapterCount)
        return;

    const ChapterDef& ch = GetChapter(m_Step);
    // 标记子任务完成并顺延激活首个未完成项，必要时启动章节自动切换倒计时
    auto markDone = [&](int idx, bool autoAdvanceChapter = false) {
        if (idx < 0 || idx >= ch.subCount || m_SubDone[idx])
            return;
        m_SubDone[idx] = true;
        if (m_ActiveSub == idx)
        {
            for (int k = idx + 1; k < ch.subCount; ++k)
            {
                if (!m_SubDone[k])
                {
                    m_ActiveSub = k;
                    m_SubTime = 0.0f;
                    break;
                }
            }
        }
        if (autoAdvanceChapter)
            m_AutoAdvanceTimer = 0.85f;
    };

    switch (m_Step)
    {
    case 1:
        if ((HasExt(st.activeDocPath, ".logic") || HasExt(st.activeDocPath, ".graph")) && m_StepTime > 0.25f)
            markDone(0, true);
        break;
    case 2:
        // 待文档加载出有效节点后再锁存基线计数，防止采样到空状态造成误判
        if (!m_CapturedBase && st.logicNodeCount > 0)
        {
            m_BaseLogicNodes = st.logicNodeCount;
            m_BaseLogicLinks = st.logicLinkCount;
            m_CapturedBase = true;
        }
        if (HasExt(st.activeDocPath, ".logic") && st.activeDocDirty)
            markDone(0);
        if (m_CapturedBase && st.logicNodeCount > m_BaseLogicNodes)
        {
            markDone(0);
            markDone(1);
        }
        if (m_CapturedBase && st.logicLinkCount > m_BaseLogicLinks)
            markDone(2);
        break;
    case 3:
        if (!m_CapturedBase && !st.protocolType.empty())
        {
            m_BaseProtocolType = st.protocolType;
            m_CapturedBase = true;
        }
        if (HasExt(st.activeDocPath, ".protocol") && st.activeDocDirty)
            markDone(0);
        if (m_CapturedBase && !st.protocolType.empty() && st.protocolType != m_BaseProtocolType)
            markDone(1);
        break;
    case 4:
        if (st.inputIsKeyboard || (HasExt(st.activeDocPath, ".input") && st.activeDocDirty))
            markDone(0);
        // 仅在ImGui未捕获文本输入焦点时检测方向键与字母键，避免打字误触发完成
        if (m_SubDone[0] && !m_SubDone[1] && !ImGui::GetIO().WantTextInput)
        {
            for (int k = (int)ImGuiKey_A; k <= (int)ImGuiKey_Z; ++k)
                if (ImGui::IsKeyPressed((ImGuiKey)k)) { markDone(1); break; }
            if (!m_SubDone[1] && (ImGui::IsKeyPressed(ImGuiKey_Space) ||
                ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow) ||
                ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)))
                markDone(1);
        }
        break;
    case 5:
        if (!m_CapturedBase && HasExt(st.activeDocPath, ".stream"))
        {
            m_BaseStreamProps = st.streamPropCount;
            m_CapturedBase = true;
        }
        if (HasExt(st.activeDocPath, ".stream") && st.activeDocDirty)
            markDone(0);
        if (m_CapturedBase && st.streamPropCount != m_BaseStreamProps)
            markDone(1);
        break;
    case 6:
        if (!m_CapturedBase && st.videoNodeCount > 0)
        {
            m_BaseVideoNodes = st.videoNodeCount;
            m_CapturedBase = true;
        }
        if (HasExt(st.activeDocPath, ".video") && st.activeDocDirty)
            markDone(0);
        if (m_CapturedBase && st.videoNodeCount > m_BaseVideoNodes)
        {
            markDone(0);
            markDone(1);
        }
        break;
    case 7:
        if (st.monitorWallOpen && m_StepTime > 0.6f)
            markDone(0);
        break;
    case 8:
        if (st.isSimulating)
        {
            m_StartedSimDuringTour = true;
            markDone(0);
        }
        if (m_SubDone[0] && m_SubTime > 0.6f)
            markDone(1);
        break;
    case 9:
        if (st.shortcutCapturing)
            markDone(0);
        break;
    case 10:
        if (!m_CapturedBase)
        {
            m_BaseEnabledPlugins = st.enabledPluginCount;
            m_CapturedBase = true;
        }
        if (st.extDetailOpen || (m_CapturedBase && st.enabledPluginCount != m_BaseEnabledPlugins))
            markDone(0);
        break;
    default:
        break;
    }

    if (m_AutoAdvanceTimer > 0.0f)
    {
        m_AutoAdvanceTimer -= dt;
        if (m_AutoAdvanceTimer <= 0.0f)
            EnterStep(m_Step + 1);
    }
}

// ----------------------------------------------------------------------------
// HUD高亮准星与交互动作演示渲染
// ----------------------------------------------------------------------------
// 绘制目标区域的多层发光边框、呼吸式四角准星线及可选的扩散脉冲环
void OnboardingPanel::DrawHudReticle(ImDrawList* dl, ImVec2 holeMin, ImVec2 holeMax,
    float alpha, bool pulse, bool done)
{
    const ThemePalette pal = CurrentPalette();
    const ImU32 accent = done ? pal.hudSuccess : pal.hudAccent;
    const float rounding = 7.0f;

    for (int i = 2; i >= 1; --i)
    {
        const float expand = (float)i * 2.5f;
        const float a = (0.18f / (float)i) * alpha;
        dl->AddRect(
            ImVec2(holeMin.x - expand, holeMin.y - expand),
            ImVec2(holeMax.x + expand, holeMax.y + expand),
            WithAlpha(accent, a), rounding + expand * 0.4f, 0, 2.0f);
    }

    dl->AddRect(holeMin, holeMax, WithAlpha(accent, 0.90f * alpha), rounding, 0, 2.0f);

    const float breath = std::sin(m_AnimTime * 3.0f) * 1.8f;
    const float bOff = 4.0f + breath;
    const float maxArm = std::min((holeMax.x - holeMin.x) * 0.25f, (holeMax.y - holeMin.y) * 0.25f);
    const float arm = std::clamp(maxArm, 8.0f, 15.0f);
    const ImU32 cornerCol = WithAlpha(accent, 0.98f * alpha);
    const float thick = 2.6f;

    const float x0 = holeMin.x - bOff, y0 = holeMin.y - bOff;
    const float x1 = holeMax.x + bOff, y1 = holeMax.y + bOff;
    dl->AddLine(ImVec2(x0, y0), ImVec2(x0 + arm, y0), cornerCol, thick);
    dl->AddLine(ImVec2(x0, y0), ImVec2(x0, y0 + arm), cornerCol, thick);
    dl->AddLine(ImVec2(x1, y0), ImVec2(x1 - arm, y0), cornerCol, thick);
    dl->AddLine(ImVec2(x1, y0), ImVec2(x1, y0 + arm), cornerCol, thick);
    dl->AddLine(ImVec2(x0, y1), ImVec2(x0 + arm, y1), cornerCol, thick);
    dl->AddLine(ImVec2(x0, y1), ImVec2(x0, y1 - arm), cornerCol, thick);
    dl->AddLine(ImVec2(x1, y1), ImVec2(x1 - arm, y1), cornerCol, thick);
    dl->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 - arm), cornerCol, thick);

    if (pulse && !done)
    {
        const float phase = std::fmod(m_AnimTime * 0.72f, 1.0f);
        const float expand = 3.0f + EaseOutCubic(phase) * 13.0f;
        const float ringAlpha = (1.0f - phase) * 0.50f * alpha;
        dl->AddRect(
            ImVec2(holeMin.x - expand, holeMin.y - expand),
            ImVec2(holeMax.x + expand, holeMax.y + expand),
            WithAlpha(accent, ringAlpha), rounding + expand * 0.3f, 0, 2.0f);
    }
}

// 按MotionKind分派绘制各类交互演示动画，含虚拟光标轨迹、波纹、拖拽虚影与右键菜单
void OnboardingPanel::DrawMotionDemo(ImDrawList* dl, MotionKind kind,
    ImVec2 tgtMin, ImVec2 tgtMax, const char* cursorHint, float alpha)
{
    const ThemePalette pal = CurrentPalette();
    const ImVec2 tgtCenter((tgtMin.x + tgtMax.x) * 0.5f, (tgtMin.y + tgtMax.y) * 0.5f);
    const ImVec2 tgtSize(tgtMax.x - tgtMin.x, tgtMax.y - tgtMin.y);

    switch (kind)
    {
    case MotionKind::FocusObserve:
        break;

    case MotionKind::ClickSpot:
    {
        // 基于m_SubTime取模归一化动画周期相位，分段插值光标移动、按压与波纹效果
        const float cycle = std::fmod(m_SubTime, 2.1f) / 2.1f;
        const ImVec2 dest = tgtCenter;
        const ImVec2 origin(dest.x + 48.0f, dest.y + 38.0f);

        ImVec2 curPos = dest;
        float press = 0.0f;
        float ripple = 0.0f;
        if (cycle < 0.38f)
        {
            curPos = LerpVec(origin, dest, EaseInOutCubic(cycle / 0.38f));
        }
        else if (cycle < 0.52f)
        {
            press = std::sin(((cycle - 0.38f) / 0.14f) * kPi);
            ripple = (cycle - 0.42f) / 0.45f;
        }
        else if (cycle < 0.87f)
        {
            ripple = (cycle - 0.42f) / 0.45f;
        }
        else
        {
            curPos = LerpVec(dest, origin, EaseInOutCubic((cycle - 0.87f) / 0.13f));
        }

        DrawClickRipple(dl, dest, ripple, pal.hudAccent, alpha, 26.0f);
        DrawVectorCursor(dl, curPos, press, press > 0.35f, pal.hudAccent, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::HoverThenGear:
    {
        const float cycle = std::fmod(m_SubTime, 2.6f) / 2.6f;
        const ImVec2 hoverPt(tgtMin.x + tgtSize.x * 0.45f, tgtCenter.y);
        const ImVec2 gearPt(tgtMax.x - 14.0f, tgtCenter.y);
        const ImVec2 origin(tgtMax.x + 26.0f, tgtMax.y + 24.0f);

        ImVec2 curPos = hoverPt;
        float press = 0.0f;
        float ripple = 0.0f;
        if (cycle < 0.24f)
            curPos = LerpVec(origin, hoverPt, EaseInOutCubic(cycle / 0.24f));
        else if (cycle < 0.46f)
            curPos = LerpVec(hoverPt, gearPt, EaseInOutCubic((cycle - 0.24f) / 0.22f));
        else if (cycle < 0.60f)
        {
            curPos = gearPt;
            press = std::sin(((cycle - 0.46f) / 0.14f) * kPi);
            ripple = (cycle - 0.50f) / 0.38f;
        }
        else if (cycle < 0.86f)
        {
            curPos = gearPt;
            ripple = (cycle - 0.50f) / 0.38f;
        }
        else
        {
            curPos = LerpVec(gearPt, origin, EaseInOutCubic((cycle - 0.86f) / 0.14f));
        }

        DrawClickRipple(dl, gearPt, ripple, pal.hudAccent, alpha, 22.0f);
        DrawVectorCursor(dl, curPos, press, press > 0.35f, pal.hudAccent, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::DragNode:
    {
        const float cycle = std::fmod(m_SubTime, 2.7f) / 2.7f;
        const ImVec2 grabPt(tgtCenter.x, tgtMin.y + std::min(16.0f, tgtSize.y * 0.25f));
        const ImVec2 dragDelta(72.0f, 34.0f);
        const ImVec2 dropPt(grabPt.x + dragDelta.x, grabPt.y + dragDelta.y);
        const ImVec2 restPt(grabPt.x - 24.0f, grabPt.y + 36.0f);

        ImVec2 curPos = grabPt;
        bool dragging = false;
        float dragT = 0.0f;
        float press = 0.0f;

        if (cycle < 0.20f)
        {
            curPos = LerpVec(restPt, grabPt, EaseInOutCubic(cycle / 0.20f));
        }
        else if (cycle < 0.30f)
        {
            press = EaseOutCubic((cycle - 0.20f) / 0.10f);
            DrawClickRipple(dl, grabPt, (cycle - 0.20f) / 0.22f, pal.hudAccent, alpha, 18.0f);
        }
        else if (cycle < 0.72f)
        {
            dragging = true;
            press = 1.0f;
            dragT = EaseInOutCubic((cycle - 0.30f) / 0.42f);
            curPos = LerpVec(grabPt, dropPt, dragT);
        }
        else if (cycle < 0.86f)
        {
            curPos = dropPt;
            dragT = 1.0f;
            DrawClickRipple(dl, dropPt, (cycle - 0.72f) / 0.14f, pal.hudSuccess, alpha, 20.0f);
        }
        else
        {
            const float fadeBack = EaseInOutCubic((cycle - 0.86f) / 0.14f);
            curPos = LerpVec(dropPt, restPt, fadeBack);
        }

        // 拖拽松手后的停留阶段继续渲染虚影并线性淡出，避免目标框瞬间消失
        if (dragging || (cycle >= 0.72f && cycle < 0.86f))
        {
            const ImVec2 curOff(dragDelta.x * dragT, dragDelta.y * dragT);
            const ImVec2 gMin(tgtMin.x + curOff.x, tgtMin.y + curOff.y);
            const ImVec2 gMax(tgtMax.x + curOff.x, tgtMax.y + curOff.y);
            const float ghostAlpha = (cycle >= 0.72f) ? (1.0f - (cycle - 0.72f) / 0.14f) : 1.0f;
            dl->AddLine(grabPt, curPos, WithAlpha(pal.hudAccent, 0.55f * ghostAlpha * alpha), 2.2f);
            dl->AddRectFilled(gMin, gMax, WithAlpha(pal.hudAccent, 0.10f * ghostAlpha * alpha), 6.0f);
            DrawDashedRect(dl, gMin, gMax, WithAlpha(pal.hudAccent, 0.85f * ghostAlpha * alpha), 2.0f);
        }

        DrawVectorCursor(dl, curPos, press, dragging, pal.hudAccent, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::RightClickLogic:
    case MotionKind::RightClickVideo:
    {
        const bool isVideo = (kind == MotionKind::RightClickVideo);
        const float cycle = std::fmod(m_SubTime, 2.8f) / 2.8f;
        const ImVec2 spot(
            tgtMin.x + std::clamp(tgtSize.x * 0.38f, 60.0f, 340.0f),
            tgtMin.y + std::clamp(tgtSize.y * 0.68f, 120.0f, 380.0f));
        const ImVec2 origin(spot.x - 42.0f, spot.y + 30.0f);

        ImVec2 curPos = spot;
        float press = 0.0f;
        float ripple = 0.0f;
        float menuAlpha = 0.0f;

        if (cycle < 0.24f)
        {
            curPos = LerpVec(origin, spot, EaseInOutCubic(cycle / 0.24f));
        }
        else if (cycle < 0.36f)
        {
            press = std::sin(((cycle - 0.24f) / 0.12f) * kPi);
            ripple = (cycle - 0.26f) / 0.35f;
        }
        else if (cycle < 0.84f)
        {
            ripple = (cycle - 0.26f) / 0.35f;
            menuAlpha = EaseOutCubic((cycle - 0.34f) / 0.14f);
            if (cycle > 0.72f)
                menuAlpha *= 1.0f - (cycle - 0.72f) / 0.12f;
        }
        else
        {
            curPos = LerpVec(spot, origin, EaseInOutCubic((cycle - 0.84f) / 0.16f));
        }

        DrawClickRipple(dl, spot, ripple, pal.hudAmber, alpha, 28.0f);

        // 使用ImDrawList直接绘制模拟右键菜单预览，并按视频或逻辑节点分支切换文案
        if (menuAlpha > 0.02f)
        {
            const float ma = menuAlpha * alpha;
            const ImVec2 mMin(spot.x + 12.0f, spot.y + 6.0f);
            const ImVec2 mMax(mMin.x + 146.0f, mMin.y + 74.0f);
            dl->AddRectFilled(mMin, mMax, WithAlpha(ImGui::ColorConvertFloat4ToU32(pal.bg), 0.95f * ma), 7.0f);
            dl->AddRect(mMin, mMax, WithAlpha(pal.hudAmber, 0.85f * ma), 7.0f, 0, 1.5f);
            dl->AddRectFilled(ImVec2(mMin.x + 4.0f, mMin.y + 24.0f), ImVec2(mMax.x - 4.0f, mMin.y + 44.0f),
                WithAlpha(pal.hudAmber, 0.18f * ma), 4.0f);
            dl->AddText(ImVec2(mMin.x + 10.0f, mMin.y + 6.0f), WithAlpha(ImGui::ColorConvertFloat4ToU32(pal.textMuted), ma),
                isVideo ? "右键添加视频节点" : "右键新建逻辑节点");
            dl->AddText(ImVec2(mMin.x + 10.0f, mMin.y + 27.0f), WithAlpha(ImGui::ColorConvertFloat4ToU32(pal.text), ma),
                isVideo ? "+ Add Preview / Record" : "+ 数学 / 整形 / 触发 >");
            dl->AddText(ImVec2(mMin.x + 10.0f, mMin.y + 50.0f), WithAlpha(ImGui::ColorConvertFloat4ToU32(pal.textMuted), ma),
                isVideo ? "+ Add Flip / Rotate" : "+ 输入 / 输出 / 变量");
        }

        DrawVectorCursor(dl, curPos, press, press > 0.35f, pal.hudAmber, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::ClickToConnect:
    {
        const float cycle = std::fmod(m_SubTime, 2.8f) / 2.8f;
        ImVec2 inMin, inMax;
        // 尝试从uitargets查询输入引脚位置，未命中时兜底向右偏移190像素作为连线终点
        const bool hasIn = uitargets::Get("logic.pin.in", inMin, inMax);
        const ImVec2 pinA(tgtMin.x + 8.0f, tgtCenter.y);
        const ImVec2 pinB = hasIn
            ? ImVec2(inMin.x + 8.0f, (inMin.y + inMax.y) * 0.5f)
            : ImVec2(pinA.x + 190.0f, pinA.y);

        ImVec2 curPos = pinA;
        float wireT = 0.0f;
        float press = 0.0f;
        bool wireVisible = false;

        if (cycle < 0.16f)
        {
            curPos = LerpVec(ImVec2(pinA.x - 26.0f, pinA.y + 26.0f), pinA, EaseInOutCubic(cycle / 0.16f));
        }
        else if (cycle < 0.28f)
        {
            curPos = pinA;
            press = std::sin(((cycle - 0.16f) / 0.12f) * kPi);
            DrawClickRipple(dl, pinA, (cycle - 0.18f) / 0.24f, pal.hudAccent, alpha, 20.0f);
            wireVisible = (cycle > 0.22f);
        }
        else if (cycle < 0.72f)
        {
            wireVisible = true;
            wireT = EaseInOutCubic((cycle - 0.28f) / 0.44f);
            curPos = LerpVec(pinA, pinB, wireT);
        }
        else if (cycle < 0.86f)
        {
            wireVisible = true;
            wireT = 1.0f;
            curPos = pinB;
            press = std::sin(((cycle - 0.72f) / 0.14f) * kPi);
            DrawClickRipple(dl, pinB, (cycle - 0.74f) / 0.24f, pal.hudSuccess, alpha, 24.0f);
        }
        else
        {
            curPos = pinB;
            wireT = 1.0f;
            wireVisible = true;
        }

        if (wireVisible)
        {
            const float fade = (cycle > 0.86f) ? (1.0f - (cycle - 0.86f) / 0.14f) : 1.0f;
            const ImVec2 endPt = LerpVec(pinA, pinB, wireT);
            dl->AddLine(pinA, endPt, WithAlpha(pal.hudAccent, 0.26f * fade * alpha), 6.0f);
            dl->AddLine(pinA, endPt, WithAlpha(pal.hudAccent, 0.94f * fade * alpha), 2.4f);
            dl->AddCircleFilled(pinA, 5.0f, WithAlpha(pal.hudAccent, fade * alpha));
            dl->AddCircle(pinB, 7.0f, WithAlpha(pal.hudSuccess, 0.88f * fade * alpha), 20, 2.0f);
        }

        DrawVectorCursor(dl, curPos, press, press > 0.35f,
            cycle >= 0.72f ? pal.hudSuccess : pal.hudAccent, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::DragReorder:
    {
        const float cycle = std::fmod(m_SubTime, 2.6f) / 2.6f;
        ImVec2 f0Min, f0Max, f1Min, f1Max;
        // 优先读取 proto.field 锚点，缺失时按目标区相对坐标兜底构造
        const bool hasF0 = uitargets::Get("proto.field.0", f0Min, f0Max);
        const bool hasF1 = uitargets::Get("proto.field.1", f1Min, f1Max);
        const ImVec2 aMin = hasF0 ? f0Min : ImVec2(tgtMin.x + 14.0f, tgtMin.y + 12.0f);
        const ImVec2 aMax = hasF0 ? f0Max : ImVec2(aMin.x + 88.0f, tgtMax.y - 12.0f);
        const ImVec2 bCenter = hasF1
            ? ImVec2((f1Min.x + f1Max.x) * 0.5f, (f1Min.y + f1Max.y) * 0.5f)
            : ImVec2(aMax.x + 56.0f, (aMin.y + aMax.y) * 0.5f);
        const ImVec2 aCenter((aMin.x + aMax.x) * 0.5f, (aMin.y + aMax.y) * 0.5f);

        ImVec2 curPos = aCenter;
        bool dragging = false;
        float t = 0.0f;
        if (cycle < 0.20f)
        {
            curPos = LerpVec(ImVec2(aCenter.x, aMax.y + 24.0f), aCenter, EaseInOutCubic(cycle / 0.20f));
        }
        else if (cycle < 0.74f)
        {
            dragging = true;
            t = EaseInOutCubic((cycle - 0.20f) / 0.54f);
            curPos = LerpVec(aCenter, bCenter, t);
        }
        else
        {
            curPos = bCenter;
            t = 1.0f;
            DrawClickRipple(dl, bCenter, (cycle - 0.74f) / 0.26f, pal.hudSuccess, alpha, 22.0f);
        }

        // 拖拽进行及收尾阶段渲染半透明虚线预览框，并在周期末平滑淡出
        if (dragging || t > 0.99f)
        {
            const float dx = (bCenter.x - aCenter.x) * t;
            const float fade = (cycle > 0.86f) ? (1.0f - (cycle - 0.86f) / 0.14f) : 1.0f;
            const ImVec2 gMin(aMin.x + dx, aMin.y - 4.0f);
            const ImVec2 gMax(aMax.x + dx, aMax.y - 4.0f);
            dl->AddRectFilled(gMin, gMax, WithAlpha(pal.hudAccent, 0.16f * fade * alpha), 5.0f);
            DrawDashedRect(dl, gMin, gMax, WithAlpha(pal.hudAccent, 0.92f * fade * alpha), 2.0f);
        }

        DrawVectorCursor(dl, curPos, dragging ? 1.0f : 0.0f, dragging, pal.hudAccent, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::DoubleClickSpot:
    {
        const float cycle = std::fmod(m_SubTime, 2.3f) / 2.3f;
        const ImVec2 origin(tgtCenter.x + 54.0f, tgtCenter.y + 40.0f);
        ImVec2 curPos = tgtCenter;
        float press = 0.0f;

        if (cycle < 0.28f)
        {
            curPos = LerpVec(origin, tgtCenter, EaseInOutCubic(cycle / 0.28f));
        }
        else if (cycle < 0.40f)
        {
            press = std::sin(((cycle - 0.28f) / 0.12f) * kPi);
            DrawClickRipple(dl, tgtCenter, (cycle - 0.30f) / 0.30f, pal.hudAccent, alpha, 22.0f);
        }
        else if (cycle < 0.54f)
        {
            press = std::sin(((cycle - 0.42f) / 0.12f) * kPi);
            DrawClickRipple(dl, tgtCenter, (cycle - 0.30f) / 0.30f, pal.hudAccent, alpha, 22.0f);
            DrawClickRipple(dl, tgtCenter, (cycle - 0.44f) / 0.34f, pal.hudSuccess, alpha, 34.0f);
        }
        else if (cycle < 0.82f)
        {
            DrawClickRipple(dl, tgtCenter, (cycle - 0.44f) / 0.34f, pal.hudSuccess, alpha, 34.0f);
            // 双击触发后向外展开四角准星线框并在收尾阶段渐隐
            const float expT = EaseOutCubic((cycle - 0.50f) / 0.22f);
            const float half = 22.0f + expT * 36.0f;
            const float arm = 10.0f;
            const float fa = (1.0f - Clamp01((cycle - 0.70f) / 0.12f)) * alpha;
            const ImU32 fc = WithAlpha(pal.hudSuccess, fa);
            dl->AddLine(ImVec2(tgtCenter.x - half, tgtCenter.y - half), ImVec2(tgtCenter.x - half + arm, tgtCenter.y - half), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x - half, tgtCenter.y - half), ImVec2(tgtCenter.x - half, tgtCenter.y - half + arm), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x + half, tgtCenter.y - half), ImVec2(tgtCenter.x + half - arm, tgtCenter.y - half), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x + half, tgtCenter.y - half), ImVec2(tgtCenter.x + half, tgtCenter.y - half + arm), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x - half, tgtCenter.y + half), ImVec2(tgtCenter.x - half + arm, tgtCenter.y + half), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x - half, tgtCenter.y + half), ImVec2(tgtCenter.x - half, tgtCenter.y + half - arm), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x + half, tgtCenter.y + half), ImVec2(tgtCenter.x + half - arm, tgtCenter.y + half), fc, 2.4f);
            dl->AddLine(ImVec2(tgtCenter.x + half, tgtCenter.y + half), ImVec2(tgtCenter.x + half, tgtCenter.y + half - arm), fc, 2.4f);
        }
        else
        {
            curPos = LerpVec(tgtCenter, origin, EaseInOutCubic((cycle - 0.82f) / 0.18f));
        }

        DrawVectorCursor(dl, curPos, press, press > 0.35f, pal.hudAccent, cursorHint, pal, alpha);
        break;
    }

    case MotionKind::KeyPressPulse:
    {
        const float p1 = std::fmod(m_SubTime * 0.75f, 1.0f);
        const float p2 = std::fmod(m_SubTime * 0.75f + 0.5f, 1.0f);
        const ImVec2 leftStick(tgtMin.x + tgtSize.x * 0.34f, tgtMin.y + tgtSize.y * 0.48f);
        const ImVec2 rightBtns(tgtMin.x + tgtSize.x * 0.68f, tgtMin.y + tgtSize.y * 0.45f);
        DrawClickRipple(dl, leftStick, p1, pal.hudAccent, alpha, 26.0f);
        DrawClickRipple(dl, rightBtns, p2, pal.hudSuccess, alpha, 24.0f);
        DrawVectorCursor(dl, ImVec2(rightBtns.x + 4.0f, rightBtns.y + 4.0f),
            p2 < 0.25f ? 0.8f : 0.0f, p2 < 0.25f, pal.hudSuccess, cursorHint, pal, alpha);
        break;
    }
    }
}

// 绘制引导卡片指向目标区域的贝塞尔光束及箭头，重叠或过近时跳过
void OnboardingPanel::DrawDirectionalBeam(ImDrawList* dl,
    ImVec2 cardMin, ImVec2 cardMax, ImVec2 targetMin, ImVec2 targetMax, float alpha, bool done)
{
    // 卡片与目标框重叠超过 16px 阈值时跳过绘制，避免连线遮挡内容
    const bool overlaps =
        cardMin.x < targetMax.x - 16.0f && cardMax.x > targetMin.x + 16.0f &&
        cardMin.y < targetMax.y - 16.0f && cardMax.y > targetMin.y + 16.0f;
    if (overlaps)
        return;

    const ThemePalette pal = CurrentPalette();
    const ImVec2 cardCenter((cardMin.x + cardMax.x) * 0.5f, (cardMin.y + cardMax.y) * 0.5f);
    const ImVec2 tgtCenter((targetMin.x + targetMax.x) * 0.5f, (targetMin.y + targetMax.y) * 0.5f);

    ImVec2 start = cardCenter;
    ImVec2 end = tgtCenter;
    ImVec2 c1, c2;

    const float dx = tgtCenter.x - cardCenter.x;
    const float dy = tgtCenter.y - cardCenter.y;
    // 按主偏移轴选择卡片出射边与目标入射边，并在中点对齐构造贝塞尔控制点
    const bool horiz = std::fabs(dx) >= std::fabs(dy);

    if (horiz)
    {
        if (dx < 0.0f)
        {
            start = ImVec2(cardMin.x - 2.0f, SafeClamp(tgtCenter.y, cardMin.y + 24.0f, cardMax.y - 24.0f));
            end = ImVec2(targetMax.x + 10.0f, SafeClamp(start.y, targetMin.y + 10.0f, targetMax.y - 10.0f));
        }
        else
        {
            start = ImVec2(cardMax.x + 2.0f, SafeClamp(tgtCenter.y, cardMin.y + 24.0f, cardMax.y - 24.0f));
            end = ImVec2(targetMin.x - 10.0f, SafeClamp(start.y, targetMin.y + 10.0f, targetMax.y - 10.0f));
        }
        const float midX = (start.x + end.x) * 0.5f;
        c1 = ImVec2(midX, start.y);
        c2 = ImVec2(midX, end.y);
    }
    else
    {
        if (dy < 0.0f)
        {
            start = ImVec2(SafeClamp(tgtCenter.x, cardMin.x + 28.0f, cardMax.x - 28.0f), cardMin.y - 2.0f);
            end = ImVec2(SafeClamp(start.x, targetMin.x + 10.0f, targetMax.x - 10.0f), targetMax.y + 10.0f);
        }
        else
        {
            start = ImVec2(SafeClamp(tgtCenter.x, cardMin.x + 28.0f, cardMax.x - 28.0f), cardMax.y + 2.0f);
            end = ImVec2(SafeClamp(start.x, targetMin.x + 10.0f, targetMax.x - 10.0f), targetMin.y - 10.0f);
        }
        const float midY = (start.y + end.y) * 0.5f;
        c1 = ImVec2(start.x, midY);
        c2 = ImVec2(end.x, midY);
    }

    const float dist = std::hypot(end.x - start.x, end.y - start.y);
    if (dist < 14.0f)
        return;

    const ImU32 beamCol = done ? pal.hudSuccess : pal.hudAccent;
    const float drawProg = EaseOutCubic(m_SubTime / 0.26f);

    constexpr int kSegs = 24;
    const int activeSegs = std::max(1, (int)std::ceil(kSegs * drawProg));
    ImVec2 prev = start;
    ImVec2 lastDir(end.x - start.x, end.y - start.y);
    for (int i = 1; i <= activeSegs; ++i)
    {
        const float t = (float)i / (float)kSegs;
        const ImVec2 pt = EvalCubicBezier(start, c1, c2, end, t);
        dl->AddLine(prev, pt, WithAlpha(beamCol, 0.18f * alpha), 5.0f);
        dl->AddLine(prev, pt, WithAlpha(beamCol, 0.88f * alpha), 2.0f);
        lastDir = ImVec2(pt.x - prev.x, pt.y - prev.y);
        prev = pt;
    }

    dl->AddCircleFilled(start, 3.5f, WithAlpha(beamCol, 0.92f * alpha));

    // 光束接近完全展开后叠加两枚半周期错位的流动光斑以提示引导方向
    if (drawProg >= 0.95f)
    {
        for (int k = 0; k < 2; ++k)
        {
            const float ft = std::fmod(m_AnimTime * 0.85f + k * 0.5f, 1.0f);
            const ImVec2 fp = EvalCubicBezier(start, c1, c2, end, ft);
            const float fade = std::sin(ft * kPi);
            dl->AddCircleFilled(fp, 3.2f, WithAlpha(IM_COL32(255, 255, 255, 255), 0.90f * fade * alpha));
            dl->AddCircleFilled(fp, 6.0f, WithAlpha(beamCol, 0.35f * fade * alpha));
        }
    }

    // 取曲线末端切向量与正交法向量在光束终点构造三角形箭头
    const float len = std::hypot(lastDir.x, lastDir.y);
    if (len > 0.001f)
    {
        const float ux = lastDir.x / len;
        const float uy = lastDir.y / len;
        const float px = -uy;
        const float py = ux;
        const float headLen = 10.0f;
        const float headHalfW = 5.0f;
        const ImVec2 tip = prev;
        const ImVec2 baseL(tip.x - ux * headLen + px * headHalfW, tip.y - uy * headLen + py * headHalfW);
        const ImVec2 baseR(tip.x - ux * headLen - px * headHalfW, tip.y - uy * headLen - py * headHalfW);
        dl->AddTriangleFilled(tip, baseL, baseR, WithAlpha(beamCol, 0.96f * alpha));
    }
}

// ----------------------------------------------------------------------------
// 引导卡片与主渲染区
// ----------------------------------------------------------------------------
// 居中渲染新手引导欢迎卡片，提供载入示例工程或直接退出的入口
void OnboardingPanel::DrawWelcomeCard(ImVec2 vpMin, ImVec2 vpSize, float alpha)
{
    const ThemePalette pal = CurrentPalette();
    const float enter = EaseOutBack(m_StepTime / 0.45f);
    const float cardW = 400.0f;
    const float yShift = (1.0f - std::min(1.0f, enter)) * 12.0f;
    const ImVec2 centerPos(vpMin.x + vpSize.x * 0.5f, vpMin.y + vpSize.y * 0.5f + yShift);

    // 每帧强制置中并聚焦无装饰窗口，使欢迎卡片始终悬浮于视口中央
    ImGui::SetNextWindowPos(centerPos, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(cardW, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowFocus();

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f, 24.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border);
    ImGui::PushStyleColor(ImGuiCol_Text, pal.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, pal.textMuted);
    ImGui::PushStyleColor(ImGuiCol_Button, pal.btnBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.btnHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.btnHover);

    if (ImGui::Begin("##onboarding_welcome", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_AlwaysAutoResize))
    {
        const ImVec2 wPos = ImGui::GetWindowPos();
        const ImVec2 wSz = ImGui::GetWindowSize();
        // 在 ImGui 前景层绘制卡片阴影，避免被窗口自身裁剪区截断
        DrawCardShadow(ImGui::GetForegroundDrawList(), wPos, ImVec2(wPos.x + wSz.x, wPos.y + wSz.y), 12.0f, pal, alpha);

        const float logoSize = 52.0f;
        const ImVec2 cStart = ImGui::GetCursorScreenPos();
        const ImVec2 center(cStart.x + (cardW - 52.0f) * 0.5f, cStart.y + logoSize * 0.5f + 2.0f);
        ImGui::Dummy(ImVec2(0.0f, logoSize + 10.0f));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float s = (logoSize * 0.5f) * (0.78f + 0.22f * std::min(1.06f, enter));
        const float pulsePhase = std::fmod(m_AnimTime * 0.65f, 1.0f);
        dl->AddCircle(center, s + pulsePhase * 14.0f, WithAlpha(pal.hudAccent, (1.0f - pulsePhase) * 0.45f), 32, 2.0f);
        dl->AddRectFilled(ImVec2(center.x - s, center.y - s), ImVec2(center.x + s, center.y + s),
            pal.hudAccent, 12.0f);

        const ImU32 iconInk = ImGui::ColorConvertFloat4ToU32(pal.accentText);
        const float r = s * 0.52f;
        dl->AddRect(ImVec2(center.x - r, center.y - r * 0.7f), ImVec2(center.x + r, center.y + r * 0.78f),
            iconInk, 5.0f, 0, 2.0f);
        dl->AddCircleFilled(ImVec2(center.x - r * 0.38f, center.y + r * 0.04f), 2.4f, iconInk);
        dl->AddCircleFilled(ImVec2(center.x + r * 0.38f, center.y + r * 0.04f), 2.4f, iconInk);
        dl->AddLine(ImVec2(center.x, center.y - r * 0.7f), ImVec2(center.x, center.y - r * 1.15f), iconInk, 2.0f);
        dl->AddCircleFilled(ImVec2(center.x, center.y - r * 1.22f), 2.5f, pal.hudSuccess);

        auto centered = [&](const char* txt, bool muted) {
            const float tw = ImGui::CalcTextSize(txt).x;
            const float avail = ImGui::GetContentRegionAvail().x;
            if (tw < avail)
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - tw) * 0.5f);
            if (muted) ImGui::TextColored(pal.textMuted, "%s", txt);
            else ImGui::TextUnformatted(txt);
        };

        ImGui::SetWindowFontScale(1.26f);
        centered("欢迎使用 Robot UI", false);
        ImGui::SetWindowFontScale(1.0f);
        ImGui::Spacing();
        centered("动态指针手把手带你实操全部核心界面", true);
        centered("将载入内置示例工程，结束后自动还原原工作区", true);
        ImGui::Dummy(ImVec2(0.0f, 14.0f));

        const float availW = ImGui::GetContentRegionAvail().x;
        ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.accentHover);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.accentText);
        if (ImGui::Button("开始新手引导", ImVec2(availW, 36.0f)))
        {
            // 成功打开示例工程后置位 m_UsedSandbox，确保结束时还原原工作区
            if (m_Callbacks.openTutorialWorkspace && m_Callbacks.openTutorialWorkspace())
                m_UsedSandbox = true;
            EnterStep(1);
        }
        ImGui::PopStyleColor(3);

        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, pal.textMuted);
        if (ImGui::Button("暂不需要", ImVec2(availW, 26.0f)))
            Stop(false);
        ImGui::PopStyleColor(2);
    }
    ImGui::End();
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(5);
}

// 渲染引导完成卡片，绘制圆环与对勾展开动效并提供退出还原按钮
void OnboardingPanel::DrawDoneCard(ImVec2 vpMin, ImVec2 vpSize, float alpha)
{
    const ThemePalette pal = CurrentPalette();
    const float cardW = 368.0f;
    const ImVec2 centerPos(vpMin.x + vpSize.x * 0.5f, vpMin.y + vpSize.y * 0.5f);

    ImGui::SetNextWindowPos(centerPos, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(cardW, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowFocus();

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f, 24.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border);
    ImGui::PushStyleColor(ImGuiCol_Text, pal.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, pal.textMuted);

    if (ImGui::Begin("##onboarding_done", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_AlwaysAutoResize))
    {
        const ImVec2 wPos = ImGui::GetWindowPos();
        const ImVec2 wSz = ImGui::GetWindowSize();
        DrawCardShadow(ImGui::GetForegroundDrawList(), wPos, ImVec2(wPos.x + wSz.x, wPos.y + wSz.y), 12.0f, pal, alpha);

        const ImVec2 cStart = ImGui::GetCursorScreenPos();
        const ImVec2 center(cStart.x + (cardW - 52.0f) * 0.5f, cStart.y + 30.0f);
        ImGui::Dummy(ImVec2(0.0f, 64.0f));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 green = pal.hudSuccess;
        const float ringProg = EaseOutCubic(m_StepTime / 0.35f);
        dl->AddCircle(center, 24.0f * (0.7f + 0.3f * ringProg), WithAlpha(green, 0.40f * ringProg), 36, 2.2f);
        dl->AddCircleFilled(center, 20.0f * ringProg, WithAlpha(green, 0.14f), 36);

        // 以 0.4 为界分段插值绘制对勾两段折线，实现顺序书写动画
        const float checkProg = EaseOutCubic((m_StepTime - 0.14f) / 0.36f);
        const ImVec2 p0(center.x - 9.0f, center.y + 1.0f);
        const ImVec2 p1(center.x - 2.5f, center.y + 7.5f);
        const ImVec2 p2(center.x + 11.0f, center.y - 7.5f);
        if (checkProg > 0.01f)
        {
            const float seg1 = Clamp01(checkProg * 2.5f);
            dl->AddLine(p0, LerpVec(p0, p1, seg1), green, 3.0f);
            if (checkProg > 0.4f)
                dl->AddLine(p1, LerpVec(p1, p2, Clamp01((checkProg - 0.4f) / 0.6f)), green, 3.0f);
        }

        const char* heading = "全部实操已完成";
        const float hw = ImGui::CalcTextSize(heading).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - hw) * 0.5f));
        ImGui::TextUnformatted(heading);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(pal.textMuted, "随时可在「帮助 -> 新手引导」再次体验。");
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, 14.0f));

        ImGui::PushStyleColor(ImGuiCol_Button, pal.success);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.successHover);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        if (ImGui::Button(m_UsedSandbox ? "完成并返回原工作区" : "开始使用", ImVec2(-1.0f, 34.0f)))
            Stop(true);
        ImGui::PopStyleColor(3);
    }
    ImGui::End();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(5);
}

// ----------------------------------------------------------------------------
// 主绘制与引导流程调度
// ----------------------------------------------------------------------------
// 驱动新手引导的帧更新、淡入淡出生命周期、目标高亮及卡片交互
void OnboardingPanel::Draw(float dt)
{
    // 将帧步长钳制在 1ms 至 50ms，避免切后台或卡顿导致动画跳变
    dt = std::clamp(dt, 0.001f, 0.05f);
    m_AnimTime += dt;

    // 延迟启动期间按帧倒数，等待主界面首次布局稳定后再开启引导
    if (m_PendingStart)
    {
        if (--m_DelayFrames <= 0)
            Start(0);
        return;
    }

    if (!m_Active)
        return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 vpMin = vp->Pos;
    const ImVec2 vpSize = vp->Size;
    const ImVec2 vpMax(vpMin.x + vpSize.x, vpMin.y + vpSize.y);

    m_StepTime += dt;
    m_SubTime += dt;
    if (m_Closing)
    {
        m_GlobalAlpha = std::max(0.0f, m_GlobalAlpha - dt * 4.5f);
        // 淡出完成后依序停止预览、关闭弹窗、还原沙盒工作区并持久化版本
        if (m_GlobalAlpha <= 0.001f)
        {
            m_Active = false;
            m_Closing = false;
            m_Version = kCurrentVersion;
            if (m_StartedSimDuringTour && m_Callbacks.stopPreviewIfRunning)
                m_Callbacks.stopPreviewIfRunning();
            if (m_Callbacks.closeOption)
                m_Callbacks.closeOption();
            if (m_UsedSandbox && m_Callbacks.restoreWorkspace)
                m_Callbacks.restoreWorkspace();
            m_UsedSandbox = false;
            m_StartedSimDuringTour = false;
            if (m_Callbacks.showSidebarView)
                m_Callbacks.showSidebarView(0);
            PersistVersion();
            return;
        }
    }
    else
    {
        m_GlobalAlpha = std::min(1.0f, m_GlobalAlpha + dt * 4.5f);
    }

    if (!m_Closing && ImGui::IsKeyPressed(ImGuiKey_Escape))
        Stop(false);

    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const ThemePalette pal = CurrentPalette();

    if (m_Step == 0)
    {
        fg->AddRectFilled(vpMin, vpMax, WithAlpha(pal.veilCol, m_GlobalAlpha));
        DrawWelcomeCard(vpMin, vpSize, m_GlobalAlpha);
        return;
    }
    if (m_Step > kChapterCount)
    {
        fg->AddRectFilled(vpMin, vpMax, WithAlpha(pal.veilCol, m_GlobalAlpha));
        DrawDoneCard(vpMin, vpSize, m_GlobalAlpha);
        return;
    }

    LiveState live{};
    if (m_Callbacks.queryLiveState)
        live = m_Callbacks.queryLiveState();
    UpdateSubTasks(dt, live);

    const ChapterDef& ch = GetChapter(m_Step);
    m_ActiveSub = std::clamp(m_ActiveSub, 0, ch.subCount - 1);
    const SubTask& curSub = ch.subs[m_ActiveSub];
    const bool curSubDone = m_SubDone[m_ActiveSub];
    bool allDone = true;
    for (int i = 0; i < ch.subCount; ++i)
        if (!m_SubDone[i]) { allDone = false; break; }

    ImVec2 tgtMin(0, 0), tgtMax(0, 0);
    // 依次查询主目标、备选目标与 workspace.center 兜底区域确定高亮框
    bool hasTarget = uitargets::Get(curSub.targetId, tgtMin, tgtMax);
    if (!hasTarget && curSub.fallbackTarget && *curSub.fallbackTarget)
        hasTarget = uitargets::Get(curSub.fallbackTarget, tgtMin, tgtMax);
    if (!hasTarget && std::string(curSub.fallbackTarget ? curSub.fallbackTarget : "") == "workspace.center")
    {
        ImVec2 sbMin, sbMax;
        const float leftX = uitargets::Get("sidebar.content", sbMin, sbMax)
            ? sbMax.x + 8.0f : (vpMin.x + 284.0f);
        tgtMin = ImVec2(leftX, vpMin.y + 72.0f);
        tgtMax = ImVec2(vpMax.x - 16.0f, vpMax.y - 24.0f);
        hasTarget = (tgtMax.x - tgtMin.x > 120.0f && tgtMax.y - tgtMin.y > 120.0f);
    }

    const float pad = 4.0f;
    if (hasTarget)
    {
        tgtMin = ImVec2(std::max(vpMin.x + 2.0f, tgtMin.x - pad), std::max(vpMin.y + 2.0f, tgtMin.y - pad));
        tgtMax = ImVec2(std::min(vpMax.x - 2.0f, tgtMax.x + pad), std::min(vpMax.y - 2.0f, tgtMax.y + pad));
        // 首次锁定目标时直接对齐，后续帧通过指数平滑过渡高亮矩形
        if (!m_HasCurSpot)
        {
            m_CurSpotMin = tgtMin;
            m_CurSpotMax = tgtMax;
            m_HasCurSpot = true;
        }
        const float smooth = 1.0f - std::exp(-dt * 14.0f);
        m_CurSpotMin = LerpVec(m_CurSpotMin, tgtMin, smooth);
        m_CurSpotMax = LerpVec(m_CurSpotMax, tgtMax, smooth);

        DrawHudReticle(fg, m_CurSpotMin, m_CurSpotMax, m_GlobalAlpha, !curSubDone, curSubDone);
    }

    const float cardW = 392.0f;
    // 仅在进入章节首帧按预设方位定位任务卡片，之后允许用户自由拖动
    if (m_StepNeedCardPos)
    {
        ImVec2 initPos(vpMax.x - cardW - 20.0f, vpMin.y + 92.0f);
        if (hasTarget)
        {
            if (ch.placement == Placement::Right)
            {
                initPos.x = std::max(tgtMax.x + 28.0f, vpMin.x + 310.0f);
                initPos.y = vpMin.y + 96.0f;
                if (initPos.x + cardW > vpMax.x - 16.0f)
                    initPos.x = vpMax.x - cardW - 20.0f;
            }
            else if (ch.placement == Placement::Bottom)
            {
                initPos.x = (tgtMin.x + tgtMax.x - cardW) * 0.5f;
                initPos.y = tgtMax.y + 34.0f;
            }
            else if (ch.placement == Placement::TopRight)
            {
                initPos.x = vpMax.x - cardW - 20.0f;
                initPos.y = vpMin.y + 92.0f;
            }
        }
        initPos.x = std::clamp(initPos.x, vpMin.x + 12.0f, std::max(vpMin.x + 12.0f, vpMax.x - cardW - 12.0f));
        initPos.y = std::clamp(initPos.y, vpMin.y + 44.0f, std::max(vpMin.y + 44.0f, vpMax.y - 280.0f));
        ImGui::SetNextWindowPos(initPos, ImGuiCond_Always);
        m_StepNeedCardPos = false;
    }
    ImGui::SetNextWindowSize(ImVec2(cardW, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, m_GlobalAlpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 11.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(15.0f, 13.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border);
    ImGui::PushStyleColor(ImGuiCol_Separator, pal.sep);
    ImGui::PushStyleColor(ImGuiCol_Text, pal.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, pal.textMuted);
    ImGui::PushStyleColor(ImGuiCol_Button, pal.btnBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.btnHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.btnHover);

    ImVec2 cardMin(0, 0), cardMax(0, 0);
    if (ImGui::Begin("##onboarding_mission_card", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoFocusOnAppearing))
    {
        const ImVec2 wPos = ImGui::GetWindowPos();
        const ImVec2 wSz = ImGui::GetWindowSize();
        // 将用户拖动后的卡片位置钳制在视口安全边距内，防止移出可见区
        const float cx = std::clamp(wPos.x, vpMin.x + 8.0f, std::max(vpMin.x + 8.0f, vpMax.x - wSz.x - 8.0f));
        const float cy = std::clamp(wPos.y, vpMin.y + 42.0f, std::max(vpMin.y + 42.0f, vpMax.y - wSz.y - 8.0f));
        if (std::fabs(cx - wPos.x) > 0.5f || std::fabs(cy - wPos.y) > 0.5f)
            ImGui::SetWindowPos(ImVec2(cx, cy));
        cardMin = ImVec2(cx, cy);
        cardMax = ImVec2(cx + wSz.x, cy + wSz.y);

        DrawCardShadow(fg, cardMin, cardMax, 11.0f, pal, m_GlobalAlpha);

        // 按 5 列网格布局章节跳转按钮，区分当前、已完成与未开始样式
        constexpr int kCols = 5;
        const float gap = 4.0f;
        const float cellW = (ImGui::GetContentRegionAvail().x - gap * (kCols - 1)) / (float)kCols;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        for (int i = 0; i < kChapterCount; ++i)
        {
            if (i % kCols != 0) ImGui::SameLine();
            const bool cur = (m_Step == i + 1);
            const bool past = (m_Step > i + 1);
            if (cur)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.accentHover);
                ImGui::PushStyleColor(ImGuiCol_Text, pal.accentText);
            }
            else if (past)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, pal.successSoftBg);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.pillHover);
                ImGui::PushStyleColor(ImGuiCol_Text, pal.successInk);
            }
            else
            {
                ImGui::PushStyleColor(ImGuiCol_Button, pal.pillBg);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.pillHover);
                ImGui::PushStyleColor(ImGuiCol_Text, pal.textMuted);
            }
            char btn[32];
            std::snprintf(btn, sizeof(btn), "%s##m%d", GetChapter(i + 1).pillLabel, i);
            if (ImGui::Button(btn, ImVec2(cellW, 22.0f)))
                EnterStep(i + 1);
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar();

        ImGui::Spacing();
        ImGui::TextColored(allDone ? pal.successInk : pal.accentInk, "%s", ch.title);
        ImGui::Spacing();

        DrawGestureChips(ch.chips, pal);
        ImGui::Spacing();

        for (int i = 0; i < ch.subCount; ++i)
        {
            if (i > 0) ImGui::Dummy(ImVec2(0.0f, 3.0f));
            if (DrawSubTaskRow(i, ch.subs[i].label, m_ActiveSub == i, m_SubDone[i], pal))
            {
                m_ActiveSub = i;
                m_SubTime = 0.0f;
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.textMuted, "%d / %d · 可拖动", m_Step, kChapterCount);
        const float btnAreaW = (m_Step > 1) ? 204.0f : 134.0f;
        ImGui::SameLine();
        const float bx = ImGui::GetWindowContentRegionMax().x - btnAreaW;
        if (bx > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(bx);

        if (ImGui::Button("退出", ImVec2(52.0f, 25.0f)))
            Stop(false);
        if (m_Step > 1)
        {
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("上一步", ImVec2(64.0f, 25.0f)))
                EnterStep(m_Step - 1);
        }
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, allDone ? pal.success : pal.accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, allDone ? pal.successHover : pal.accentHover);
        ImGui::PushStyleColor(ImGuiCol_Text, allDone ? ImVec4(1.0f, 1.0f, 1.0f, 1.0f) : pal.accentText);
        if (ImGui::Button(m_Step == kChapterCount ? "完成" : "下一步", ImVec2(76.0f, 25.0f)))
            EnterStep(m_Step + 1);
        ImGui::PopStyleColor(3);
    }
    ImGui::End();
    ImGui::PopStyleColor(8);
    ImGui::PopStyleVar(5);

    // 目标有效时在前景层绘制指向光束，子任务未完成前持续播放动作演示
    if (hasTarget)
    {
        DrawDirectionalBeam(fg, cardMin, cardMax, m_CurSpotMin, m_CurSpotMax, m_GlobalAlpha, curSubDone);
        if (!curSubDone)
            DrawMotionDemo(fg, curSub.motion, m_CurSpotMin, m_CurSpotMax, curSub.cursorHint, m_GlobalAlpha);
    }
}
