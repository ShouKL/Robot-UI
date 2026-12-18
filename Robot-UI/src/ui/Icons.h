#pragma once
// ==========================================================================
// Icons.h — 把 SVG 路径光栅化成图标纹理
// --------------------------------------------------------------------------
// Codicons 是「实心填充」图标，用描边画会糊成一团；这里改成扫描线填充
// （nonzero 环绕规则，支持镂空），4×4 超采样出带 alpha 的位图，
// 生成纹理后按 1:1 尺寸绘制 —— 边缘干净、任意主题可着色（tint）。
// 图标来源：https://github.com/microsoft/vscode-codicons （CC BY 4.0）
// ==========================================================================
#include <imgui.h>
#include <cstdint>
#include <vector>
#include <memory>
namespace Walnut { class Image; }
namespace Icons
{
    // pixelSize: 期望的显示像素（建议直接传实际绘制尺寸，1:1 最清晰）
    std::unique_ptr<Walnut::Image> CreateFiles(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateExtensions(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateRobot(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateRefresh(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateGear(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateArrowLeft(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateArrowRight(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateAdd(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateFolderOpened(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateSave(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateUndo(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateRedo(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateSimulate(int pixelSize);
    std::unique_ptr<Walnut::Image> CreatePlay(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateStop(int pixelSize);
    std::unique_ptr<Walnut::Image> CreateCode(int pixelSize);
    // 用 tint 着色绘制（图标是白色 + alpha）
    void Draw(ImDrawList* draw, Walnut::Image* icon, ImVec2 center, float size, ImU32 tint);
    // Codicon 风格的键盘图标（键盘快捷键入口）
    void DrawKeyboard(ImDrawList* draw, ImVec2 center, float size, ImU32 tint);
}
// ==========================================================================
// SVG 路径光栅化
// ==========================================================================
namespace IconRaster
{
    // svgPath: <path d="..."> 的内容；viewBox: SVG viewBox 边长；px: 输出边长
    bool Render(const char* svgPath, float viewBox, int px, std::vector<uint8_t>& rgba);
    // 内嵌的 Codicons（vscode-codicons，CC BY 4.0）
    const char* SvgFiles();
    const char* SvgExtensions();
    const char* SvgRobot();
    const char* SvgRefresh();
    const char* SvgGear();
    const char* SvgSimulate();
    const char* SvgPlay();
    const char* SvgStop();
    const char* SvgCode();
    const char* SvgArrowLeft();
    const char* SvgArrowRight();
    const char* SvgAdd();
    const char* SvgFolderOpened();
    const char* SvgSave();
    const char* SvgUndo();
    const char* SvgRedo();
}