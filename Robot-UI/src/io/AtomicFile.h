#pragma once
// ==========================================================================
// AtomicFile.h — 文本文件原子提交
// --------------------------------------------------------------------------
// 先写同目录临时文件，再替换目标；避免写到一半崩溃留下半个文件。
// ==========================================================================
#include <filesystem>
#include <fstream>
#include <chrono>
#include <iterator>
#include <string>
#include <system_error>
#include <thread>

namespace atomicfile
{
    inline bool WriteText(const std::filesystem::path& path,
        const std::string& text, std::string* error = nullptr)
    {
        std::error_code ec;
        // 文件被 Runtime 增量重载或其他进程短暂读取时，Windows 上删除/覆盖
        // 目标可能返回 Access denied。内容未变化时直接跳过，避免无意义的覆盖。
        {
            std::ifstream existing(path, std::ios::binary);
            if (existing.is_open())
            {
                std::string current((std::istreambuf_iterator<char>(existing)),
                    std::istreambuf_iterator<char>());
                if (current == text)
                    return true;
            }
        }
        // 临时文件用点前缀：文件树会跳过以 '.' 开头的项，保存时不会闪出一个 ".tmp"
        const std::filesystem::path tmp = path.parent_path() /
            ("." + path.filename().string() + ".tmp");
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                if (error) *error = "cannot open temp file";
                return false;
            }
            out.write(text.data(), (std::streamsize)text.size());
            out.flush();
            if (!out)
            {
                if (error) *error = "write temp file failed";
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        // 原子替换失败时短暂重试；典型场景：Runtime/文件监视器刚打开目标文件。
        bool replaced = false;
        for (int attempt = 0; attempt < 20; ++attempt)
        {
            ec.clear();
            std::filesystem::rename(tmp, path, ec);
            if (!ec)
            {
                replaced = true;
                break;
            }
            // Windows 上目标已存在时 rename 通常失败：尝试删除后替换。
            std::error_code removeEc;
            std::filesystem::remove(path, removeEc);
            if (!removeEc)
            {
                ec.clear();
                std::filesystem::rename(tmp, path, ec);
                if (!ec)
                {
                    replaced = true;
                    break;
                }
            }
            else
            {
                ec = removeEc;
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
} // namespace atomicfile
