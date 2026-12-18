#pragma once
// ==========================================================================
// WorkspaceThumbs — 工作区启动扫描 + 图片/视频首帧缩略图缓存
// --------------------------------------------------------------------------
// 扫描在 UI 线程的启动阶段执行，循环里 PumpSplash() 保持开机动画不冻结。
// 缓存：<workspace>/.cache/thumbs/<hash>.rgba（RTH1 头 + RGBA8）。
// ==========================================================================
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Walnut { class Image; }

struct WorkspaceThumb
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

class WorkspaceThumbs
{
public:
    static WorkspaceThumbs& Get();

    // 同步扫描 root 下所有可读文件；期间更新 splash 状态并泵消息。
    void Scan(const std::string& root);
    void Clear();

    const WorkspaceThumb* Find(const std::string& path) const;
    // UI 线程调用：把缩略图上传成纹理，按 path 缓存。
    Walnut::Image* ImageFor(const std::string& path);

private:
    std::string CachePathFor(const std::string& path) const;
    bool LoadDisk(const std::string& path, WorkspaceThumb& out) const;
    bool SaveDisk(const std::string& path, const WorkspaceThumb& t) const;
    bool MakeImageThumb(const std::string& path, WorkspaceThumb& out) const;
    bool MakeVideoThumb(const std::string& path, WorkspaceThumb& out) const;

    std::string m_Root;
    std::map<std::string, WorkspaceThumb> m_Thumbs;
    std::map<std::string, std::shared_ptr<Walnut::Image>> m_Images;
};
