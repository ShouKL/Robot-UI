// ============================================================================
// File   : Robot-UI/src/ui/common/Icons.h
// Module : UI / Common
// Brief  : 声明 UI 图标纹理工厂、ImDrawList 绘制接口及 SVG 路径光栅化函数
// Details:
//   - Icons 命名空间声明文件、机器人、播放、撤销等 16 种 Create* 图标工厂
//   - 声明 Icons::Draw 纹理绘制及 Icons::DrawKeyboard 矢量键盘绘制函数
//   - IconRaster 命名空间提供通用 Render 光栅化入口及各内置 SVG 路径 getter
// ============================================================================
#pragma once

#include <imgui.h>
#include <cstdint>
#include <vector>
#include <memory>
namespace Walnut { class Image; }

// ----------------------------------------------------------------------------
// UI 图标创建与绘制接口
// ----------------------------------------------------------------------------
// 提供 SVG 图标纹理工厂函数与 ImDrawList 绘制辅助接口
namespace Icons
{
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
    // 以指定中心点与尺寸将图标纹理绘制到 ImDrawList 并应用着色
    void Draw(ImDrawList* draw, Walnut::Image* icon, ImVec2 center, float size, ImU32 tint);
    // 在 ImDrawList 上直接使用矢量图元绘制键盘图标
    void DrawKeyboard(ImDrawList* draw, ImVec2 center, float size, ImU32 tint);
}

// ----------------------------------------------------------------------------
// SVG 栅格化与路径数据接口
// ----------------------------------------------------------------------------
// 提供 SVG 路径栅格化渲染入口及内置图标路径常量访问接口
namespace IconRaster
{
    // 将指定 viewBox 的 SVG 路径光栅化为 px 尺寸的 RGBA 像素数组
    bool Render(const char* svgPath, float viewBox, int px, std::vector<uint8_t>& rgba);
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
