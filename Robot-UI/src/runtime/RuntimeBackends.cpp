#include "RuntimeBackends.h"
#define NOMINMAX
#include <windows.h>
#include "../../../Walnut/vendor/stb_image/stb_image.h"
#include <algorithm>
#include <filesystem>

namespace runtime
{
    std::shared_ptr<Walnut::Image> ImageVideoSource::Image()
    {
        if (m_image) return m_image;
        int iw = 0, ih = 0, ch = 0;
        std::vector<std::string> candidates;
        candidates.push_back(m_iconPath);
        candidates.push_back("asset/picture/Kernel.png");
        candidates.push_back("../asset/picture/Kernel.png");
        candidates.push_back("../../asset/picture/Kernel.png");
        candidates.push_back("../../../asset/picture/Kernel.png");
        char exePath[MAX_PATH] = {};
        if (GetModuleFileNameA(nullptr, exePath, MAX_PATH))
        {
            std::filesystem::path dir = std::filesystem::path(exePath).parent_path();
            for (int i = 0; i < 6 && !dir.empty(); ++i)
            {
                candidates.push_back((dir / "asset/picture/Kernel.png").string());
                dir = dir.parent_path();
            }
        }
        unsigned char* icon = nullptr;
        for (const auto& c : candidates)
        {
            icon = stbi_load(c.c_str(), &iw, &ih, &ch, 4);
            if (icon) break;
        }
        if (!icon) return nullptr;

        const int W = Width(), H = Height();
        std::vector<unsigned char> canvas((size_t)W * H * 4);
        for (size_t i = 0; i < canvas.size(); i += 4)
        {
            canvas[i + 0] = 18; canvas[i + 1] = 22; canvas[i + 2] = 28; canvas[i + 3] = 255;
        }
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

