// ============================================================================
// File   : Robot-UI/src/ui/common/WorkspaceThumbCache.h
// Module : UI / Common
// Brief  : 声明工作区缩略图数据结构 WorkspaceThumb 与全局缓存单例 WorkspaceThumbs
// Details:
//   - 定义 WorkspaceThumb 存储像素宽高与 rgba 字节缓冲
//   - WorkspaceThumbs 提供 Scan、Clear、Find 与 ImageFor 纹理获取接口
//   - 声明 .rth 磁盘缓存读写及图片、视频缩略图生成私有方法
// ============================================================================
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Walnut { class Image; }

// ----------------------------------------------------------------------------
// 缩略图数据结构与缓存管理
// ----------------------------------------------------------------------------
// 存储解码并缩放后的 RGBA 像素缓冲及其图像宽高尺寸
struct WorkspaceThumb
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

// 工作区资产缩略图单例管理器，负责磁盘缓存、媒体解码及 GPU 纹理上传
class WorkspaceThumbs
{
public:
    static WorkspaceThumbs& Get();

    // ----------------------------------------------------------------------------
    // 扫描预热与纹理获取
    // ----------------------------------------------------------------------------
    // 递归扫描工作区媒体与文本资产，更新磁盘与内存缩略图缓存
    void Scan(const std::string& root);
    void Clear();

    const WorkspaceThumb* Find(const std::string& path) const;
    // 按路径懒加载并缓存对应的 Walnut::Image GPU 纹理指针
    Walnut::Image* ImageFor(const std::string& path);

private:

    // ----------------------------------------------------------------------------
    // 内部持久化与解码接口
    // ----------------------------------------------------------------------------
    // 结合文件大小与修改时间生成哈希，计算本地 .rth 缩略图缓存路径
    std::string CachePathFor(const std::string& path) const;
    bool LoadDisk(const std::string& path, WorkspaceThumb& out) const;
    bool SaveDisk(const std::string& path, const WorkspaceThumb& t) const;
    bool MakeImageThumb(const std::string& path, WorkspaceThumb& out) const;
    bool MakeVideoThumb(const std::string& path, WorkspaceThumb& out) const;

    std::string m_Root;
    std::map<std::string, WorkspaceThumb> m_Thumbs;
    std::map<std::string, std::shared_ptr<Walnut::Image>> m_Images;
};
