#pragma once
// ==========================================================================
// preview.h — capture 插件内的文件预览（图片 / 视频）
// --------------------------------------------------------------------------
// 每个文件一个宿主窗口，标题 = 文件名；关窗即释放解码器与纹理。
// 图片走 WIC，视频走 Media Foundation，纹理走宿主 v13 的 texture_* 接口。
// ==========================================================================

namespace cappreview
{
    // 宿主 file_handler：打开一个图片/视频文件（同名窗口已存在则只置前）
    void OnHostOpenFile(void* user, const char* pathUtf8);

    // 宿主 tick（0.1s）：回收已关闭窗口的资源
    void OnTick(void* user, float dt);

    // 插件卸载前关闭全部
    void ShutdownAll();
}
