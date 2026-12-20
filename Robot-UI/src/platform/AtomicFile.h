// ============================================================================
// File   : Robot-UI/src/platform/AtomicFile.h
// Module : Platform / IO
// Brief  : 提供基于临时文件与重试重命名的原子文本写入内联工具
// Details:
//   - atomicfile::WriteText 在文本内容未变化时跳过磁盘写入
//   - 先写隐藏 .tmp 文件并 flush，失败时清理临时文件
//   - 通过最多 20 次退避重试 rename 原子替换目标文件
// ============================================================================
#pragma once

#include <filesystem>
#include <fstream>
#include <chrono>
#include <iterator>
#include <string>
#include <system_error>
#include <thread>

// ----------------------------------------------------------------------------
// 原子文件写入工具
// ----------------------------------------------------------------------------
// 提供基于临时文件与重命名替换的原子文本写入能力
namespace atomicfile
{
    // 以写临时文件再原子替换的方式安全覆盖目标文本文件
    inline bool WriteText(const std::filesystem::path& path,
        const std::string& text, std::string* error = nullptr)
    {
        std::error_code ec;
        {
            // 内容未变化时直接跳过写入，避免触发多余的文件监听事件
            std::ifstream existing(path, std::ios::binary);
            if (existing.is_open())
            {
                std::string current((std::istreambuf_iterator<char>(existing)),
                    std::istreambuf_iterator<char>());
                if (current == text)
                    return true;
            }
        }
// Windows 下使用宽字符拼接同目录隐藏临时文件名
#ifdef _WIN32
        const std::filesystem::path tmp = path.parent_path() /
            (L"." + path.filename().wstring() + L".tmp");
#else
        const std::filesystem::path tmp = path.parent_path() /
            ("." + path.filename().string() + ".tmp");
#endif
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                if (error) *error = "cannot open temp file";
                return false;
            }
            out.write(text.data(), (std::streamsize)text.size());
            // 关闭前显式刷盘并校验流状态，确保落盘完整后再替换
            out.flush();
            if (!out)
            {
                if (error) *error = "write temp file failed";
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        bool replaced = false;
        // 退避重试重命名以应对 Windows 杀毒或文件监听短暂占用
        for (int attempt = 0; attempt < 20; ++attempt)
        {
            ec.clear();
            std::filesystem::rename(tmp, path, ec);
            if (!ec)
            {
                replaced = true;
                break;
            }
            if (attempt + 1 < 20)
                std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
        }
        if (!replaced)
        {
            if (error) *error = ec.message();
            std::filesystem::remove(tmp, ec);
            return false;
        }
        return true;
    }
}
