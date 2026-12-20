// ============================================================================
// File   : Robot-UI/src/ui/common/Icons.cpp
// Module : UI / Common
// Brief  : 实现内置 SVG 路径光栅化、图标纹理上传及 ImDrawList 绘制辅助函数
// Details:
//   - Flattener 与 Rasterize 解析 SVG 贝塞尔路径并子采样生成 RGBA 像素
//   - IconRaster::Render 及各 Svg* 函数向外部提供矢量路径定义与光栅化能力
//   - Icons::Create* 上传 Walnut::Image 纹理，Draw 与 DrawKeyboard 执行绘制
// ============================================================================
#include "ui/common/Icons.h"
#include "Walnut/Image.h"

// ----------------------------------------------------------------------------
// SVG 上传与纹理构建辅助
// ----------------------------------------------------------------------------
namespace {
    // 将 SVG 路径栅格化为 RGBA 像素并创建 Walnut::Image 纹理对象
    std::unique_ptr<Walnut::Image> Upload(const char* svgPath, float viewBox, int px)
    {
        if (px <= 0)
            return nullptr;
        std::vector<uint8_t> rgba;
        if (!IconRaster::Render(svgPath, viewBox, px, rgba))
            return nullptr;
        return std::make_unique<Walnut::Image>((uint32_t)px, (uint32_t)px,
            Walnut::ImageFormat::RGBA, rgba.data());
    }
}

// ----------------------------------------------------------------------------
// Icons 命名空间接口实现
// ----------------------------------------------------------------------------
namespace Icons {
    std::unique_ptr<Walnut::Image> CreateFiles(int pixelSize)
    {
        return Upload(IconRaster::SvgFiles(), 24.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateExtensions(int pixelSize)
    {
        return Upload(IconRaster::SvgExtensions(), 16.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateRobot(int pixelSize)
    {
        return Upload(IconRaster::SvgRobot(), 16.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateRefresh(int pixelSize)
    {
        return Upload(IconRaster::SvgRefresh(), 16.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateGear(int pixelSize)
    {
        return Upload(IconRaster::SvgGear(), 24.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateArrowLeft(int pixelSize) { return Upload(IconRaster::SvgArrowLeft(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateArrowRight(int pixelSize) { return Upload(IconRaster::SvgArrowRight(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateAdd(int pixelSize)
    {
        return Upload(IconRaster::SvgAdd(), 16.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateFolderOpened(int pixelSize)
    {
        return Upload(IconRaster::SvgFolderOpened(), 16.0f, pixelSize);
    }
    std::unique_ptr<Walnut::Image> CreateSave(int pixelSize) { return Upload(IconRaster::SvgSave(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateUndo(int pixelSize) { return Upload(IconRaster::SvgUndo(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateRedo(int pixelSize) { return Upload(IconRaster::SvgRedo(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateSimulate(int pixelSize) { return Upload(IconRaster::SvgSimulate(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreatePlay(int pixelSize) { return Upload(IconRaster::SvgPlay(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateStop(int pixelSize) { return Upload(IconRaster::SvgStop(), 16.0f, pixelSize); }
    std::unique_ptr<Walnut::Image> CreateCode(int pixelSize) { return Upload(IconRaster::SvgCode(), 16.0f, pixelSize); }
    // 以指定中心点与尺寸将 Walnut::Image 图标绘制到 ImDrawList
    void Draw(ImDrawList* draw, Walnut::Image* icon, ImVec2 center, float size, ImU32 tint)
    {
        // Vulkan 描述符句柄无效时跳过绘制，避免 ImGui 提交空纹理
        if (!draw || !icon || icon->GetDescriptorSet() == VK_NULL_HANDLE)
            return;
        const ImVec2 half(size * 0.5f, size * 0.5f);
        draw->AddImage((ImTextureID)icon->GetDescriptorSet(),
            ImVec2(center.x - half.x, center.y - half.y),
            ImVec2(center.x + half.x, center.y + half.y),
            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint);
    }
    // 按指定尺寸与着色直接用 ImDrawList 矢量图元绘制键盘图标
    void DrawKeyboard(ImDrawList* draw, ImVec2 center, float size, ImU32 tint)
    {
        if (!draw)
            return;
        const float s = size / 16.0f;
        const ImVec2 a(center.x - 7.0f * s, center.y - 4.5f * s);
        const ImVec2 b(center.x + 7.0f * s, center.y + 4.5f * s);
        draw->AddRect(a, b, tint, 1.5f * s, 0, 1.2f * s);
        for (int row = 0; row < 2; ++row)
        {
            for (int col = 0; col < 5; ++col)
            {
                const float x = center.x - 5.4f * s + col * 2.6f * s;
                const float y = center.y - 3.1f * s + row * 2.3f * s;
                draw->AddRectFilled(ImVec2(x, y), ImVec2(x + 1.5f * s, y + 1.3f * s),
                    tint, 0.35f * s);
            }
        }
        draw->AddRectFilled(ImVec2(center.x - 3.6f * s, center.y + 1.9f * s),
            ImVec2(center.x + 3.6f * s, center.y + 3.2f * s), tint, 0.4f * s);
    }
}
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

// ----------------------------------------------------------------------------
// SVG 路径解析与曲线展平
// ----------------------------------------------------------------------------
namespace {
    struct Pt { float x = 0.0f, y = 0.0f; };
    using Contour = std::vector<Pt>;
    // 维护轮廓点集并将 SVG 路径指令逐步展平为多边形折线
    struct Flattener
    {
        std::vector<Contour> contours;
        Contour current;
        float curX = 0, curY = 0;
        float startX = 0, startY = 0;
        void MoveTo(float x, float y)
        {
            Close();
            curX = startX = x;
            curY = startY = y;
            current.clear();
            current.push_back({ x, y });
        }
        void LineTo(float x, float y)
        {
            curX = x; curY = y;
            current.push_back({ x, y });
        }
        // 按 16 段等距参数采样将三次贝塞尔曲线离散为折线段
        void CubicTo(float x1, float y1, float x2, float y2, float x, float y)
        {
            const int steps = 16;
            const float sx = curX, sy = curY;
            for (int i = 1; i <= steps; ++i)
            {
                const float t = (float)i / (float)steps;
                const float u = 1.0f - t;
                current.push_back({ u * u * u * sx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x,
                                    u * u * u * sy + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y });
            }
            curX = x; curY = y;
        }
        // 按 12 段等距参数采样将二次贝塞尔曲线离散为折线段
        void QuadTo(float x1, float y1, float x, float y)
        {
            const int steps = 12;
            const float sx = curX, sy = curY;
            for (int i = 1; i <= steps; ++i)
            {
                const float t = (float)i / (float)steps;
                const float u = 1.0f - t;
                current.push_back({ u * u * sx + 2 * u * t * x1 + t * t * x,
                                    u * u * sy + 2 * u * t * y1 + t * t * y });
            }
            curX = x; curY = y;
        }
        // 闭合当前轮廓并存入结果集，同时将当前点重置为起点
        void Close()
        {
            if (current.size() >= 2)
                contours.push_back(current);
            current.clear();
            curX = startX; curY = startY;
        }
    };
    void SkipSeparators(const char*& p)
    {
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r' || *p == '\t')
            ++p;
    }
    bool ReadNumber(const char*& p, float& out)
    {
        SkipSeparators(p);
        if (!*p)
            return false;
        char* end = nullptr;
        const double v = std::strtod(p, &end);
        if (end == p)
            return false;
        out = (float)v;
        p = end;
        return true;
    }
    bool IsCommand(char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    }
    // 解析 SVG d 路径字符串中的绝对与相对命令并输出闭合轮廓
    void Flatten(const char* d, std::vector<Contour>& out)
    {
        Flattener f;
        const char* p = d;
        char cmd = 0;
        float lastCtrlX = 0, lastCtrlY = 0;
        while (*p)
        {
            SkipSeparators(p);
            if (!*p)
                break;
            if (IsCommand(*p))
            {
                cmd = *p++;
                if (cmd == 'Z' || cmd == 'z')
                {
                    f.Close();
                    lastCtrlX = f.curX; lastCtrlY = f.curY;
                    continue;
                }
            }
            float a = 0, b = 0, c = 0, e = 0, g = 0, h = 0;
            switch (cmd)
            {
            case 'M':
                if (!ReadNumber(p, a) || !ReadNumber(p, b)) return;
                f.MoveTo(a, b); cmd = 'L'; break;
            case 'm':
                if (!ReadNumber(p, a) || !ReadNumber(p, b)) return;
                f.MoveTo(f.curX + a, f.curY + b); cmd = 'l'; break;
            case 'L':
                if (!ReadNumber(p, a) || !ReadNumber(p, b)) return;
                f.LineTo(a, b); break;
            case 'l':
                if (!ReadNumber(p, a) || !ReadNumber(p, b)) return;
                f.LineTo(f.curX + a, f.curY + b); break;
            case 'H':
                if (!ReadNumber(p, a)) return;
                f.LineTo(a, f.curY); break;
            case 'h':
                if (!ReadNumber(p, a)) return;
                f.LineTo(f.curX + a, f.curY); break;
            case 'V':
                if (!ReadNumber(p, a)) return;
                f.LineTo(f.curX, a); break;
            case 'v':
                if (!ReadNumber(p, a)) return;
                f.LineTo(f.curX, f.curY + a); break;
            case 'C':
                if (!ReadNumber(p, a) || !ReadNumber(p, b) || !ReadNumber(p, c) ||
                    !ReadNumber(p, e) || !ReadNumber(p, g) || !ReadNumber(p, h)) return;
                f.CubicTo(a, b, c, e, g, h);
                lastCtrlX = c; lastCtrlY = e; break;
            case 'c':
                if (!ReadNumber(p, a) || !ReadNumber(p, b) || !ReadNumber(p, c) ||
                    !ReadNumber(p, e) || !ReadNumber(p, g) || !ReadNumber(p, h)) return;
                f.CubicTo(f.curX + a, f.curY + b, f.curX + c, f.curY + e, f.curX + g, f.curY + h);
                lastCtrlX = f.curX - g + c; lastCtrlY = f.curY - h + e; break;
            case 'S':
                if (!ReadNumber(p, a) || !ReadNumber(p, b) || !ReadNumber(p, c) || !ReadNumber(p, e)) return;
                // 简写贝塞尔指令 S 通过当前点对上一控制点中心对称推导首控制点
                f.CubicTo(2 * f.curX - lastCtrlX, 2 * f.curY - lastCtrlY, a, b, c, e);
                lastCtrlX = a; lastCtrlY = b; break;
            case 's':
                if (!ReadNumber(p, a) || !ReadNumber(p, b) || !ReadNumber(p, c) || !ReadNumber(p, e)) return;
                f.CubicTo(2 * f.curX - lastCtrlX, 2 * f.curY - lastCtrlY,
                    f.curX + a, f.curY + b, f.curX + c, f.curY + e);
                lastCtrlX = f.curX - c + a; lastCtrlY = f.curY - e + b; break;
            case 'Q':
                if (!ReadNumber(p, a) || !ReadNumber(p, b) || !ReadNumber(p, c) || !ReadNumber(p, e)) return;
                f.QuadTo(a, b, c, e);
                lastCtrlX = a; lastCtrlY = b; break;
            case 'q':
                if (!ReadNumber(p, a) || !ReadNumber(p, b) || !ReadNumber(p, c) || !ReadNumber(p, e)) return;
                f.QuadTo(f.curX + a, f.curY + b, f.curX + c, f.curY + e);
                lastCtrlX = f.curX - c + a; lastCtrlY = f.curY - e + b; break;
            case 'T':
                if (!ReadNumber(p, a) || !ReadNumber(p, b)) return;
                f.QuadTo(2 * f.curX - lastCtrlX, 2 * f.curY - lastCtrlY, a, b);
                lastCtrlX = f.curX; lastCtrlY = f.curY; break;
            case 't':
                if (!ReadNumber(p, a) || !ReadNumber(p, b)) return;
                f.QuadTo(2 * f.curX - lastCtrlX, 2 * f.curY - lastCtrlY, f.curX + a, f.curY + b);
                lastCtrlX = f.curX; lastCtrlY = f.curY; break;
            default:
                return;
            }
        }
        f.Close();
        out = std::move(f.contours);
    }
    constexpr int kSubSamples = 4;

    // ----------------------------------------------------------------------------
    // 扫描线抗锯齿栅格化
    // ----------------------------------------------------------------------------
    // 将轮廓按 4 倍垂直超采样与非零环绕规则栅格化为白色透明掩码
    void Rasterize(std::vector<Contour> contours, float viewBox, int px, std::vector<uint8_t>& rgba)
    {
        rgba.assign((size_t)px * (size_t)px * 4u, 0u);
        const float scale = (float)px / viewBox;
        for (auto& contour : contours)
            for (auto& pt : contour)
            {
                pt.x *= scale;
                pt.y *= scale;
            }
        struct Crossing { float x; int dir; };
        std::vector<Crossing> crossings;
        std::vector<float> row((size_t)px, 0.0f);
        for (int py = 0; py < px; ++py)
        {
            std::fill(row.begin(), row.end(), 0.0f);
            // 每行执行 4 路垂直子采样并累加像素水平重叠宽度以实现抗锯齿
            for (int s = 0; s < kSubSamples; ++s)
            {
                const float y = (float)py + ((float)s + 0.5f) / (float)kSubSamples;
                crossings.clear();
                for (const auto& contour : contours)
                {
                    const size_t n = contour.size();
                    for (size_t i = 0; i < n; ++i)
                    {
                        const Pt& a = contour[i];
                        const Pt& b = contour[(i + 1) % n];
                        if (a.y == b.y)
                            continue;
                        const float lo = std::min(a.y, b.y);
                        const float hi = std::max(a.y, b.y);
                        if (y < lo || y >= hi)
                            continue;
                        const float t = (y - a.y) / (b.y - a.y);
                        crossings.push_back({ a.x + t * (b.x - a.x), b.y > a.y ? 1 : -1 });
                    }
                }
                if (crossings.size() < 2)
                    continue;
                std::sort(crossings.begin(), crossings.end(),
                    [](const Crossing& l, const Crossing& r) { return l.x < r.x; });
                const float weight = 1.0f / (float)kSubSamples;
                int winding = 0;
                for (size_t i = 0; i < crossings.size(); ++i)
                {
                    // 依据非零环绕数判定内外填充区间，正确处理镂空与复合路径
                    winding += crossings[i].dir;
                    if (winding == 0 || i + 1 >= crossings.size())
                        continue;
                    const float xa = crossings[i].x;
                    const float xb = crossings[i + 1].x;
                    if (xb <= xa)
                        continue;
                    const int ix0 = (int)std::floor(xa);
                    const int ix1 = (int)std::ceil(xb) - 1;
                    for (int ix = std::max(0, ix0); ix <= std::min(px - 1, ix1); ++ix)
                    {
                        const float overlap = std::min(xb, (float)ix + 1.0f) - std::max(xa, (float)ix);
                        if (overlap > 0.0f)
                            row[(size_t)ix] += overlap * weight;
                    }
                }
            }
            for (int x = 0; x < px; ++x)
            {
                const float cov = std::min(1.0f, row[(size_t)x]);
                if (cov <= 0.0f)
                    continue;
                const size_t o = ((size_t)py * (size_t)px + (size_t)x) * 4u;
                // 固定写入纯白 RGB 并仅将覆盖率存入 Alpha，供绘制时通过 tint 着色
                rgba[o + 0] = 255;
                rgba[o + 1] = 255;
                rgba[o + 2] = 255;
                rgba[o + 3] = (uint8_t)std::lround(cov * 255.0f);
            }
        }
    }

    // ----------------------------------------------------------------------------
    // 内置图标 SVG 路径数据
    // ----------------------------------------------------------------------------
    const char* kFiles =
        "M7.5 22.5H17.595C17.07 23.4 16.11 24 15 24H7.5C4.185 24 1.5 21.315 1.5 18V6"
        "C1.5 4.89 2.1 3.93 3 3.405V18C3 20.475 5.025 22.5 7.5 22.5ZM21 8.121V18"
        "C21 19.6545 19.6545 21 18 21H7.5C5.8455 21 4.5 19.6545 4.5 18V3"
        "C4.5 1.3455 5.8455 0 7.5 0H12.879C13.4715 0 14.0505 0.24 14.4705 0.6585"
        "L20.3415 6.5295C20.766 6.954 21 7.5195 21 8.121ZM13.5 6.75C13.5 7.164 13.8375 7.5 14.25 7.5"
        "H19.1895L13.5 1.8105V6.75ZM19.5 18V9H14.25C13.0095 9 12 7.9905 12 6.75V1.5H7.5"
        "C6.672 1.5 6 2.1735 6 3V18C6 18.8265 6.672 19.5 7.5 19.5H18C18.828 19.5 19.5 18.8265 19.5 18Z";
    const char* kExtensions =
        "M15 4.95703C15 4.58711 14.8563 4.24054 14.5949 3.97992L12.0096 1.39234"
        "C11.4879 0.86922 10.5788 0.86922 10.0571 1.39234L8 3.45119V3.32321"
        "C8 2.55068 7.37187 1.922 6.6 1.922H2.4C1.62813 1.922 1 2.55068 1 3.32321V13.5988"
        "C1 14.3713 1.62813 15 2.4 15H12.6667C13.4385 15 14.0667 14.3713 14.0667 13.5988V9.39514"
        "C14.0667 8.62261 13.4385 7.99393 12.6667 7.99393H12.5379L14.5949 5.93508"
        "C14.8553 5.67445 15 5.32602 15 4.95703ZM2.4 2.85521H6.6C6.85667 2.85521 7.06667 3.06446 7.06667 3.32228"
        "V7.99299H1.93333V3.32228C1.93333 3.06446 2.14333 2.85521 2.4 2.85521ZM1.93333 13.5979V8.92714H7.06667V14.0649"
        "H2.4C2.14333 14.0649 1.93333 13.8547 1.93333 13.5979ZM13.1333 9.39421V13.5979"
        "C13.1333 13.8547 12.9233 14.0649 12.6667 14.0649H8V8.92714H12.6667"
        "C12.9233 8.92714 13.1333 9.13638 13.1333 9.39421ZM8 7.99299V6.46287L9.5288 7.99299H8Z"
        "M13.9351 5.2737L11.3488 7.86221C11.1789 8.03223 10.8859 8.03223 10.716 7.86221L8.12973 5.2737"
        "C8.0448 5.18963 7.99813 5.07753 7.99813 4.95796C7.99813 4.83839 8.0448 4.7263 8.12973 4.64129"
        "L10.716 2.05278C10.8009 1.96777 10.9129 1.92106 11.0324 1.92106C11.1519 1.92106 11.2639 1.96777 11.3488 2.05278"
        "L13.9351 4.64129C14.02 4.72536 14.0667 4.83746 14.0667 4.95703C14.0667 5.0766 14.02 5.1887 13.9351 5.2737Z";
    const char* kRobot =
        "M12 9H4C3.173 9 2.5 9.673 2.5 10.5V11C2.5 11.123 2.562 14 8 14C13.438 14 13.5 11.123 13.5 11V10.5"
        "C13.5 9.673 12.827 9 12 9ZM12.5 10.991C12.497 11.073 12.372 13 8 13C3.628 13 3.503 11.073 3.5 11V10.5"
        "C3.5 10.224 3.724 10 4 10H12C12.276 10 12.5 10.224 12.5 10.5V10.991Z"
        "M5.5 8H10.5C11.327 8 12 7.327 12 6.5V3.5C12 2.673 11.327 2 10.5 2H8.5V1.5"
        "C8.5 1.224 8.276 1 8 1C7.724 1 7.5 1.224 7.5 1.5V2H5.5C4.673 2 4 2.673 4 3.5V6.5"
        "C4 7.327 4.673 8 5.5 8ZM5 3.5C5 3.224 5.224 3 5.5 3H10.5C10.776 3 11 3.224 11 3.5V6.5"
        "C11 6.776 10.776 7 10.5 7H5.5C5.224 7 5 6.776 5 6.5V3.5Z"
        "M5.75 5C5.75 4.586 6.086 4.25 6.5 4.25C6.914 4.25 7.25 4.586 7.25 5C7.25 5.414 6.914 5.75 6.5 5.75"
        "C6.086 5.75 5.75 5.414 5.75 5Z"
        "M8.75 5C8.75 4.586 9.086 4.25 9.5 4.25C9.914 4.25 10.25 4.586 10.25 5C10.25 5.414 9.914 5.75 9.5 5.75"
        "C9.086 5.75 8.75 5.414 8.75 5Z";
    const char* kRefresh =
        "M3 8C3 5.23858 5.23858 3 8 3C9.63527 3 11.0878 3.78495 12.0005 5H10C9.72386 5 9.5 5.22386 9.5 5.5"
        "C9.5 5.77614 9.72386 6 10 6H12.8904C12.8973 6.00014 12.9041 6.00014 12.911 6H13C13.2761 6 13.5 5.77614 13.5 5.5"
        "V2.5C13.5 2.22386 13.2761 2 13 2C12.7239 2 12.5 2.22386 12.5 2.5V4.03138"
        "C11.4009 2.78613 9.79253 2 8 2C4.68629 2 2 4.68629 2 8C2 11.3137 4.68629 14 8 14"
        "C11.1301 14 13.6999 11.6035 13.9756 8.54488C14.0003 8.26985 13.7975 8.0268 13.5225 8.00202"
        "C13.2474 7.97723 13.0044 8.1801 12.9796 8.45512C12.75 11.003 10.6079 13 8 13C5.23858 13 3 10.7614 3 8Z";
    const char* kGear =
        "M12 9C10.3425 9 9.00002 10.3425 9.00002 12C9.00002 13.6575 10.3425 15 12 15C13.6575 15 15 13.6575 15 12"
        "C15 10.3425 13.6575 9 12 9ZM12 13.5C11.172 13.5 10.5 12.828 10.5 12C10.5 11.172 11.172 10.5 12 10.5"
        "C12.828 10.5 13.5 11.172 13.5 12C13.5 12.828 12.828 13.5 12 13.5Z"
        "M21.8475 14.5725L19.9185 12.942C19.8675 12.8985 19.8195 12.8505 19.776 12.7995"
        "C19.332 12.279 19.3965 11.5005 19.9185 11.058L21.8475 9.4275C22.0395 9.2655 22.113 9.0045 22.0365 8.766"
        "C21.579 7.3545 20.823 6.06 19.8285 4.962C19.7085 4.83 19.5405 4.758 19.368 4.758"
        "C19.2975 4.758 19.227 4.77 19.1595 4.794L16.779 5.6415C16.716 5.664 16.65 5.682 16.584 5.694"
        "C16.509 5.7075 16.434 5.715 16.3605 5.715C15.7725 5.715 15.2505 5.298 15.141 4.701L14.6865 2.223"
        "C14.6415 1.977 14.451 1.782 14.205 1.7295C13.485 1.5765 12.7485 1.5 12.0015 1.5"
        "C11.2545 1.5 10.5165 1.578 9.79652 1.7295C9.55052 1.782 9.36002 1.977 9.31502 2.223L8.86202 4.701"
        "C8.85002 4.767 8.83202 4.8315 8.80952 4.8945C8.62802 5.4 8.15102 5.715 7.64102 5.715"
        "C7.50302 5.715 7.36202 5.691 7.22402 5.643L4.84352 4.7955C4.77602 4.7715 4.70402 4.7595 4.63502 4.7595"
        "C4.46252 4.7595 4.29452 4.8315 4.17452 4.9635C3.17852 6.0615 2.42402 7.356 1.96502 8.7675"
        "C1.88702 9.006 1.96202 9.267 2.15402 9.429L4.08302 11.0595C4.13402 11.103 4.18202 11.151 4.22552 11.202"
        "C4.66952 11.7225 4.60502 12.501 4.08302 12.9435L2.15402 14.574C1.96202 14.736 1.88852 14.997 1.96502 15.2355"
        "C2.42252 16.647 3.17852 17.9415 4.17452 19.0395C4.29452 19.1715 4.46252 19.2435 4.63502 19.2435"
        "C4.70552 19.2435 4.77602 19.2315 4.84352 19.2075L7.22402 18.36C7.28702 18.3375 7.35302 18.3195 7.41902 18.3075"
        "C7.49402 18.294 7.56902 18.288 7.64252 18.288C8.23052 18.288 8.75252 18.705 8.86202 19.302L9.31502 21.78"
        "C9.36002 22.026 9.55052 22.221 9.79652 22.2735C10.5165 22.4265 11.2545 22.503 12.0015 22.503"
        "C12.7485 22.503 13.4865 22.425 14.205 22.2735C14.451 22.221 14.6415 22.026 14.6865 21.78L15.141 19.302"
        "C15.153 19.236 15.171 19.1715 15.1935 19.1085C15.375 18.603 15.852 18.288 16.362 18.288"
        "C16.5 18.288 16.641 18.312 16.779 18.36L19.158 19.2075C19.227 19.2315 19.2975 19.2435 19.3665 19.2435"
        "C19.539 19.2435 19.707 19.1715 19.827 19.0395C20.823 17.9415 21.5775 16.647 22.035 15.2355"
        "C22.113 14.997 22.038 14.736 21.846 14.574L21.8475 14.5725ZM19.092 17.589L17.2815 16.944"
        "C16.9845 16.839 16.6755 16.785 16.362 16.785C15.2085 16.785 14.1705 17.514 13.782 18.5985"
        "C13.731 18.738 13.6935 18.882 13.6665 19.029L13.3215 20.9055C12.8865 20.9685 12.444 21 12.0015 21"
        "C11.559 21 11.1165 20.9685 10.68 20.904L10.3365 19.0275C10.098 17.727 8.96552 16.7835 7.64252 16.7835"
        "C7.48052 16.7835 7.31552 16.7985 7.14902 16.8285C7.00352 16.8555 6.86102 16.893 6.72002 16.9425L4.90952 17.5875"
        "C4.35752 16.896 3.91652 16.1385 3.59102 15.321L5.05202 14.0865C5.61152 13.614 5.95202 12.951 6.01202 12.222"
        "C6.07202 11.493 5.84252 10.785 5.36702 10.227C5.27102 10.1145 5.16452 10.008 5.05202 9.912L3.59102 8.6775"
        "C3.91652 7.86 4.35752 7.101 4.90952 6.411L6.72002 7.056C7.01702 7.161 7.32602 7.215 7.64102 7.215"
        "C8.79452 7.215 9.83252 6.486 10.221 5.4015C10.272 5.2605 10.3095 5.1165 10.3365 4.971L10.68 3.0945"
        "C11.1165 3.0315 11.559 2.9985 12.0015 2.9985C12.444 2.9985 12.8865 3.03 13.3215 3.093L13.665 4.9695"
        "C13.9035 6.27 15.036 7.2135 16.359 7.2135C16.521 7.2135 16.686 7.1985 16.851 7.1685"
        "C16.9965 7.1415 17.1405 7.104 17.2815 7.0545L19.092 6.4095C19.644 7.0995 20.085 7.8585 20.4105 8.676"
        "L18.951 9.9105C18.3915 10.383 18.0495 11.046 17.991 11.775C17.931 12.504 18.1605 13.2135 18.636 13.77"
        "C18.7335 13.884 18.8385 13.989 18.9525 14.085L20.4135 15.3195C20.088 16.137 19.647 16.896 19.095 17.586"
        "L19.092 17.589Z";
}

// ----------------------------------------------------------------------------
// IconRaster 公共接口实现
// ----------------------------------------------------------------------------
namespace IconRaster {
    // 校验参数并将 SVG 路径文本展平栅格化为正方形 RGBA 像素缓冲
    bool Render(const char* svgPath, float viewBox, int px, std::vector<uint8_t>& rgba)
    {
        if (!svgPath || viewBox <= 0.0f || px <= 0)
            return false;
        std::vector<Contour> contours;
        Flatten(svgPath, contours);
        if (contours.empty())
            return false;
        Rasterize(std::move(contours), viewBox, px, rgba);
        return true;
    }
    const char* SvgFiles() { return kFiles; }
    const char* SvgExtensions() { return kExtensions; }
    const char* SvgRobot() { return kRobot; }
    const char* SvgRefresh() { return kRefresh; }
    const char* kArrowLeft = "M13.5 8.00023H3.70701L7.85301 3.85423C8.04801 3.65923 8.04801 3.34223 7.85301 3.14723C7.65801 2.95223 7.34101 2.95223 7.14601 3.14723L2.14601 8.14723C1.95101 8.34223 1.95101 8.65923 2.14601 8.85423L7.14601 13.8542C7.24401 13.9522 7.37201 14.0002 7.50001 14.0002C7.62801 14.0002 7.75601 13.9512 7.85401 13.8542C8.04901 13.6592 8.04901 13.3422 7.85401 13.1472L3.70801 9.00123H13.501C13.777 9.00123 14.001 8.77723 14.001 8.50123C14.001 8.22523 13.777 8.00123 13.501 8.00123L13.5 8.00023Z";
    const char* kArrowRight = "M13.854 8.14576L8.854 3.14576C8.659 2.95076 8.342 2.95076 8.147 3.14576C7.952 3.34076 7.952 3.65776 8.147 3.85276L12.293 7.99876H2.5C2.224 7.99876 2 8.22276 2 8.49876C2 8.77476 2.224 8.99876 2.5 8.99876H12.293L8.147 13.1448C7.952 13.3398 7.952 13.6568 8.147 13.8518C8.245 13.9498 8.373 13.9978 8.501 13.9978C8.629 13.9978 8.757 13.9488 8.855 13.8518L13.855 8.85176C14.05 8.65676 14.05 8.33976 13.855 8.14476L13.854 8.14576Z";
    const char* kAdd = "M14 7v1H8v6H7V8H1V7h6V1h1v6h6z";
    const char* kFolderOpened = "M2 4.5V9.10022L2.92389 7.5C3.45979 6.5718 4.45017 6 5.52196 6L11.9146 6C11.7087 5.4174 11.1531 5 10.5 5H7C6.86739 5 6.74021 4.94732 6.64645 4.85355L4.93934 3.14645C4.84557 3.05268 4.71839 3 4.58579 3H3.5C2.67157 3 2 3.67157 2 4.5ZM7.06895 13.9953C7.04641 13.9984 7.02339 14 7 14H3.5C2.11929 14 1 12.8807 1 11.5V4.5C1 3.11929 2.11929 2 3.5 2H4.58579C4.98361 2 5.36514 2.15804 5.64645 2.43934L7.20711 4H10.5C11.724 4 12.7426 4.87965 12.958 6.04127C14.605 6.34148 15.5443 8.22106 14.6616 9.75L13.0766 12.4953C12.5407 13.4235 11.5503 13.9953 10.4785 13.9953H7.06895ZM5.52196 7C4.80743 7 4.14718 7.3812 3.78991 8L2.20492 10.7453C1.62757 11.7453 2.34926 12.9953 3.50396 12.9953L10.4785 12.9953C11.193 12.9953 11.8533 12.6141 12.2105 11.9953L13.7955 9.25C14.3729 8.25 13.6512 7 12.4965 7L5.52196 7Z";
    const char* kSave = "M14.414 3.207L12.793 1.586C12.421 1.213 11.905 1 11.379 1H3C1.897 1 1 1.897 1 3V13C1 14.103 1.897 15 3 15H13C14.103 15 15 14.103 15 13V4.621C15 4.095 14.787 3.579 14.414 3.207ZM9 2V3.5C9 3.776 8.776 4 8.5 4H6.5C6.224 4 6 3.776 6 3.5V2H9ZM5 14V9.5C5 9.224 5.224 9 5.5 9H10.5C10.776 9 11 9.224 11 9.5V14H5ZM14 13C14 13.551 13.551 14 13 14H12V9.5C12 8.673 11.327 8 10.5 8H5.5C4.673 8 4 8.673 4 9.5V14H3C2.449 14 2 13.551 2 13V3C2 2.449 2.449 2 3 2H5V3.5C5 4.327 5.673 5 6.5 5H8.5C9.327 5 10 4.327 10 3.5V2H11.379C11.642 2 11.9 2.107 12.086 2.293L13.707 3.914C13.893 4.1 14 4.358 14 4.621V13Z";
    const char* kUndo = "M3.00098 2.5C3.00098 2.22386 3.22483 2 3.50098 2C3.77712 2 4.00098 2.22386 4.00098 2.5V6.34262L7.17202 3.17157C8.73412 1.60948 11.2668 1.60948 12.8289 3.17157C14.391 4.73367 14.391 7.26633 12.8289 8.82843L7.80375 13.8536C7.60849 14.0488 7.2919 14.0488 7.09664 13.8536C6.90138 13.6583 6.90138 13.3417 7.09664 13.1464L12.1218 8.12132C13.2933 6.94975 13.2933 5.05025 12.1218 3.87868C10.9502 2.70711 9.0507 2.70711 7.87913 3.87868L4.75781 7H8.50098C8.77712 7 9.00098 7.22386 9.00098 7.5C9.00098 7.77614 8.77712 8 8.50098 8H3.60098C3.26961 8 3.00098 7.73137 3.00098 7.4V2.5Z";
    const char* kRedo = "M13.0004 2.5C13.0004 2.22386 12.7766 2 12.5004 2C12.2243 2 12.0004 2.22386 12.0004 2.5V6.34262L8.8294 3.17157C7.26731 1.60948 4.73465 1.60948 3.17255 3.17157C1.61045 4.73367 1.61045 7.26633 3.17255 8.82843L8.19768 13.8536C8.39294 14.0488 8.70952 14.0488 8.90478 13.8536C9.10004 13.6583 9.10004 13.3417 8.90478 13.1464L3.87966 8.12132C2.70808 6.94975 2.70808 5.05025 3.87966 3.87868C5.05123 2.70711 6.95072 2.70711 8.1223 3.87868L11.2436 7H7.50045C7.22431 7 7.00045 7.22386 7.00045 7.5C7.00045 7.77614 7.22431 8 7.50045 8H12.4004C12.7318 8 13.0004 7.73137 13.0004 7.4V2.5Z";
    const char* kPlay = "M4 3.5C4 2.67 4.9 2.15 5.65 2.57L13 7.07C13.73 7.49 13.73 8.51 13 8.93L5.65 13.43C4.9 13.85 4 13.33 4 12.5V3.5Z";
    const char* kSimulate = "M4 3.5C4 2.67 4.9 2.15 5.65 2.57L13 7.07C13.73 7.49 13.73 8.51 13 8.93L5.65 13.43C4.9 13.85 4 13.33 4 12.5V3.5ZM5.8 4.8V11.2L11.6 8L5.8 4.8Z";
    const char* kStop = "M4 4H12V12H4Z";
    const char* kCode = "M9.80307 3.0431C10.0554 3.15525 10.1691 3.45073 10.0569 3.70307L6.05691 12.7031C5.94475 12.9554 5.64927 13.0691 5.39693 12.9569C5.14459 12.8448 5.03094 12.5493 5.14309 12.2969L9.14309 3.29693C9.25525 3.04459 9.55073 2.93094 9.80307 3.0431ZM4.33218 5.3763C4.53857 5.55976 4.55716 5.87579 4.3737 6.08218L2.66898 8L4.3737 9.91782C4.55716 10.1242 4.53857 10.4402 4.33218 10.6237C4.12579 10.8072 3.80975 10.7886 3.6263 10.5822L1.6263 8.33218C1.4579 8.14274 1.4579 7.85726 1.6263 7.66782L3.6263 5.41782C3.80975 5.21143 4.12579 5.19284 4.33218 5.3763ZM11.6678 5.3763C11.8742 5.19284 12.1902 5.21143 12.3737 5.41782L14.3737 7.66782C14.5421 7.85726 14.5421 8.14274 14.3737 8.33218L12.3737 10.5822C12.1902 10.7886 11.8742 10.8072 11.6678 10.6237C11.4614 10.4402 11.4428 10.1242 11.6263 9.91782L13.331 8L11.6263 6.08218C11.4428 5.87579 11.4614 5.55976 11.6678 5.3763Z";
    const char* SvgArrowLeft() { return kArrowLeft; }
    const char* SvgArrowRight() { return kArrowRight; }
    const char* SvgAdd() { return kAdd; }
    const char* SvgFolderOpened() { return kFolderOpened; }
    const char* SvgSave() { return kSave; }
    const char* SvgUndo() { return kUndo; }
    const char* SvgRedo() { return kRedo; }
    const char* SvgSimulate() { return kSimulate; }
    const char* SvgPlay() { return kPlay; }
    const char* SvgStop() { return kStop; }
    const char* SvgCode() { return kCode; }
    const char* SvgGear() { return kGear; }
}
