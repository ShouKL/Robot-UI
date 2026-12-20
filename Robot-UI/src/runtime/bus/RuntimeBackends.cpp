// ============================================================================
// File   : Robot-UI/src/runtime/bus/RuntimeBackends.cpp
// Module : Runtime / Bus
// Brief  : 实现静态图标视频源的图像查找解码、居中缩放混合与纹理缓存
// Details:
//   - 实现 ImageVideoSource::Image()，按配置路径及相对/程序目录向上搜索图标文件
//   - 调用 stbi_load_from_memory() 解码图标，居中按 2/3 比例缩放并混合到深色画布
//   - 创建并缓存 1280x720 的 RGBA Walnut::Image 对象供后续重复获取
// ============================================================================
#include "runtime/bus/RuntimeBackends.h"
#include "core/StringUtil.h"
#define NOMINMAX
#include <windows.h>
#include "../../../../Walnut/vendor/stb_image/stb_image.h"
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace runtime
{
    // ----------------------------------------------------------------------------
    // 静态占位帧加载与合成
    // ----------------------------------------------------------------------------
    // 惰性查找并解码图标文件，居中合成到深色 RGBA 画布后缓存为 Walnut::Image
    std::shared_ptr<Walnut::Image> ImageVideoSource::Image()
    {
        if (m_image) return m_image;
        int iw = 0, ih = 0, ch = 0;
        std::vector<std::filesystem::path> candidates;
        // 优先使用 UTF-8 转换后的自定义路径，再逐级回退到工作目录与可执行文件目录
        if (!m_iconPath.empty())
            candidates.push_back(rui::Utf8Path(m_iconPath));
        candidates.push_back(L"asset/picture/Kernel.png");
        candidates.push_back(L"../asset/picture/Kernel.png");
        candidates.push_back(L"../../asset/picture/Kernel.png");
        candidates.push_back(L"../../../asset/picture/Kernel.png");
        wchar_t exePath[4096] = {};
        if (GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0]))))
        {
            std::filesystem::path dir = std::filesystem::path(exePath).parent_path();
            for (int i = 0; i < 6 && !dir.empty(); ++i)
            {
                candidates.push_back(dir / L"asset" / L"picture" / L"Kernel.png");
                dir = dir.parent_path();
            }
        }
        unsigned char* icon = nullptr;
        for (const auto& c : candidates)
        {
            std::ifstream fin(c, std::ios::binary | std::ios::ate);
            if (!fin) continue;
            const auto sz = fin.tellg();
            // 限制单文件不超过 32MB，防止异常文件占用内存后强制解码为四通道 RGBA
            if (sz <= 0 || sz > 32 * 1024 * 1024) continue;
            std::vector<unsigned char> raw((size_t)sz);
            fin.seekg(0);
            if (fin.read(reinterpret_cast<char*>(raw.data()), sz))
                icon = stbi_load_from_memory(raw.data(), (int)raw.size(), &iw, &ih, &ch, 4);
            if (icon) break;
        }
        if (!icon) return nullptr;

        const int W = Width(), H = Height();
        std::vector<unsigned char> canvas((size_t)W * H * 4);
        for (size_t i = 0; i < canvas.size(); i += 4)
        {
            canvas[i + 0] = 18; canvas[i + 1] = 22; canvas[i + 2] = 28; canvas[i + 3] = 255;
        }
        // 按画布三分之二区域等比最近邻缩放，并与深色背景像素做 Alpha 混合
        const int maxW = W * 2 / 3, maxH = H * 2 / 3;
        const float scale = std::min((float)maxW / iw, (float)maxH / ih);
        const int dw = std::max(1, (int)(iw * scale));
        const int dh = std::max(1, (int)(ih * scale));
        const int ox = (W - dw) / 2, oy = (H - dh) / 2;
        for (int y = 0; y < dh; ++y)
        {
            const int sy = y * ih / dh;
            for (int x = 0; x < dw; ++x)
            {
                const int sx = x * iw / dw;
                const unsigned char* sp = icon + ((size_t)sy * iw + sx) * 4;
                unsigned char* dp = &canvas[((size_t)(oy + y) * W + (ox + x)) * 4];
                const float a = sp[3] / 255.0f;
                dp[0] = (unsigned char)(sp[0] * a + 18 * (1 - a));
                dp[1] = (unsigned char)(sp[1] * a + 22 * (1 - a));
                dp[2] = (unsigned char)(sp[2] * a + 28 * (1 - a));
                dp[3] = 255;
            }
        }
        stbi_image_free(icon);

        m_image = std::make_shared<Walnut::Image>(W, H, Walnut::ImageFormat::RGBA);
        m_image->SetData(canvas.data());
        return m_image;
    }
}
