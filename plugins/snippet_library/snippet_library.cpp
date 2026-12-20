// ============================================================================
// File   : plugins/snippet_library/snippet_library.cpp
// Module : Plugin / Editor
// Brief  : 提供协议字段 YAML 片段的本地管理、编辑与导入导出插件
// Details:
//   - 维护 Snippet 列表，实现 Refresh、LoadSelected、SaveSelected 与 NewSnippet
//   - 支持单文件导出及 pack.rmod 格式的 ExportAllAsPack 与 ImportOneFile 批量导入
//   - 以 DrawSnippetWindow 绘制列表与编辑区，并在 RUI_SNIPPET_TEST 时运行自测
// ============================================================================
#include "rui_plugin.h"
#include "rui_util.h"

#include <imgui.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// 状态数据结构与路径工具
// ----------------------------------------------------------------------------
// 表示单个代码片段条目的磁盘路径与显示名称
struct Snippet
{
    std::string path;
    std::string name;
};

std::vector<Snippet> g_Snippets;
int                  g_Selected = -1;
char                 g_Buffer[8192] = {};
std::string          g_Status = "Ready";
std::string          g_DataDir;

std::string SnippetDir()
{
    if (g_DataDir.empty())
        return {};
    return g_DataDir + "/snippets";
}

void LoadSelected();

// ----------------------------------------------------------------------------
// 片段列表与文件读写
// ----------------------------------------------------------------------------
// 扫描片段目录重建列表，并在未选中且列表非空时自动加载首项
void Refresh()
{
    g_Snippets.clear();
    const std::string dir = SnippetDir();
    if (dir.empty())
        return;
    std::error_code ec;
    // 使用 UTF-8 路径转换辅助函数以兼容含非 ASCII 字符的跨平台路径
    const fs::path dirPath = rui::Utf8Path(dir);
    if (!fs::exists(dirPath, ec))
        fs::create_directories(dirPath, ec);

    for (const auto &e : fs::directory_iterator(dirPath, ec))
    {
        std::error_code fec;
        if (!e.is_regular_file(fec) || fec)
            continue;
        Snippet s;
        s.path = rui::PathToUtf8(e.path());
        s.name = rui::PathToUtf8(e.path().filename());
        g_Snippets.push_back(std::move(s));
    }

    if (g_Selected >= (int)g_Snippets.size())
        g_Selected = (int)g_Snippets.size() - 1;

    if (g_Selected < 0 && !g_Snippets.empty())
    {
        g_Selected = 0;
        LoadSelected();
    }
}

// 将当前选中片段读入固定大小编辑缓冲区，超出容量时在状态栏提示截断
void LoadSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::FILE *fp = rui::OpenUtf8File(g_Snippets[g_Selected].path, L"rb");
    if (!fp)
    {
        g_Status = "Failed to open";
        return;
    }
    const size_t n = std::fread(g_Buffer, 1, sizeof(g_Buffer) - 1, fp);
    g_Buffer[n] = 0;
    // 缓冲区满后尝试预读一字节以准确判断是否发生内容截断
    const bool truncated = (n == sizeof(g_Buffer) - 1 && std::fgetc(fp) != EOF);
    std::fclose(fp);
    g_Status = (truncated ? "Loaded (truncated) " : "Loaded ") + g_Snippets[g_Selected].name;
}

// 将编辑缓冲区中的文本全量写回当前选中的片段文件
void SaveSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::FILE *fp = rui::OpenUtf8File(g_Snippets[g_Selected].path, L"wb");
    if (!fp)
    {
        g_Status = "Failed to write";
        return;
    }
    const size_t len = std::strlen(g_Buffer);
    const size_t written = std::fwrite(g_Buffer, 1, len, fp);
    std::fclose(fp);
    g_Status = (written == len) ? ("Saved " + g_Snippets[g_Selected].name) : "Failed to write";
}

// 生成不冲突的序号文件名并写入默认 YAML 模板，创建后自动刷新并选中
void NewSnippet()
{
    const std::string dir = SnippetDir();
    if (dir.empty())
    {
        g_Status = "Failed to write";
        return;
    }
    std::error_code ec;
    fs::create_directories(rui::Utf8Path(dir), ec);

    static int counter = 1;
    char name[64] = {};
    std::string path;
    do
    {
        std::snprintf(name, sizeof(name), "snippet%d.yaml", counter++);
        path = dir + "/" + name;
    } while (fs::exists(rui::Utf8Path(path), ec));

    if (std::FILE *fp = rui::OpenUtf8File(path, L"wb"))
    {
        std::fputs("- { name: \"field\", type: f32 }\n", fp);
        std::fclose(fp);
    }

    Refresh();
    for (int i = 0; i < (int)g_Snippets.size(); ++i)
        if (g_Snippets[i].name == name)
        {
            g_Selected = i;
            LoadSelected();
        }
    g_Status = std::string("Created ") + name;
}

// 从磁盘删除当前选中片段文件并重置选中索引与编辑缓冲区
void DeleteSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::error_code ec;
    const bool removed = fs::remove(rui::Utf8Path(g_Snippets[g_Selected].path), ec);
    g_Status = (removed && !ec) ? "Deleted" : "Failed to delete";
    Refresh();
    g_Selected = -1;
    g_Buffer[0] = 0;
}

// ----------------------------------------------------------------------------
// 导入导出与打包解析
// ----------------------------------------------------------------------------
// 将当前选中片段覆盖导出至数据目录下的 export 子目录
void ExportSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size() || g_DataDir.empty())
        return;

    std::error_code ec;
    const std::string dir = g_DataDir + "/export";
    fs::create_directories(rui::Utf8Path(dir), ec);

    const std::string dst = dir + "/" + g_Snippets[g_Selected].name;
    fs::copy_file(rui::Utf8Path(g_Snippets[g_Selected].path), rui::Utf8Path(dst),
                  fs::copy_options::overwrite_existing, ec);

    g_Status = ec ? "Export failed" : ("Exported to " + dir);
}

// 以二进制模式读取指定 UTF-8 路径文件的完整内容
std::string ReadAll(const std::string &path)
{
    std::string out;
    std::FILE *fp = rui::OpenUtf8File(path, L"rb");
    if (!fp)
        return out;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0)
        out.append(buf, n);
    std::fclose(fp);
    return out;
}

// 以二进制模式将字符串内容完整覆盖写入指定 UTF-8 路径文件
void WriteAll(const std::string &path, const std::string &text)
{
    std::FILE *fp = rui::OpenUtf8File(path, L"wb");
    if (!fp)
        return;
    std::fwrite(text.data(), 1, text.size(), fp);
    std::fclose(fp);
}

// 将全部片段按 rmod 文本打包格式合并写入 export/pack.rmod 文件
void ExportAllAsPack()
{
    if (g_Snippets.empty())
    {
        g_Status = "No snippets to export";
        return;
    }

    std::error_code ec;
    const std::string dir = g_DataDir + "/export";
    fs::create_directories(rui::Utf8Path(dir), ec);

    const std::string packPath = dir + "/pack.rmod";
    std::string text = "rmod 1\n";
    text += "name RobotUI-Snippets\n";

    for (const auto &s : g_Snippets)
    {
        text += "snippet " + s.name + "\n";
        text += ReadAll(s.path);
        if (!text.empty() && text.back() != '\n')
            text += "\n";
    }

    WriteAll(packPath, text);
    g_Status = "Exported " + std::to_string(g_Snippets.size()) + " snippet(s) to " + packPath;
}

// 导入单个片段或解包 rmod 集合文件，返回成功导入的片段数量
int ImportOneFile(const std::string &path)
{
    const std::string text = ReadAll(path);
    if (text.empty())
        return 0;

    // 替换路径分隔符与冒号以防止导入文件名构造出目录穿越路径
    auto safeName = [](const std::string &n) {
        std::string out;
        for (char c : n)
            out += (c == '/' || c == '\\' || c == ':') ? '_' : c;
        return out.empty() ? std::string("imported.yaml") : out;
    };

    int imported = 0;
    std::error_code ec;
    const std::string dir = SnippetDir();
    fs::create_directories(rui::Utf8Path(dir), ec);

    // 依据文件首行是否以 rmod 开头区分打包集合与普通单文件片段
    const bool isPack = text.rfind("rmod ", 0) == 0;

    if (!isPack)
    {
        const std::string dst = dir + "/" + safeName(rui::PathToUtf8(rui::Utf8Path(path).filename()));
        fs::copy_file(rui::Utf8Path(path), rui::Utf8Path(dst), fs::copy_options::overwrite_existing, ec);
        return ec ? 0 : 1;
    }

    std::string line;
    std::string curName;
    std::string curBody;
    size_t pos = 0;

    auto flush = [&]() {
        if (curName.empty())
            return;
        WriteAll(dir + "/" + safeName(curName), curBody);
        ++imported;
        curName.clear();
        curBody.clear();
    };

    while (pos <= text.size())
    {
        const size_t nl = text.find('\n', pos);
        line = text.substr(pos, (nl == std::string::npos ? text.size() : nl) - pos);
        // 剥离行尾 CR 字符以兼容 CRLF 换行格式的打包文件
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        pos = (nl == std::string::npos) ? text.size() + 1 : nl + 1;

        if (line.rfind("snippet ", 0) == 0)
        {
            flush();
            curName = line.substr(8);
            continue;
        }
        if (line.rfind("rmod ", 0) == 0 || line.rfind("name ", 0) == 0)
            continue;

        if (!curName.empty())
            curBody += line + "\n";
    }
    flush();
    return imported;
}

// 遍历 import 目录中的 rmod 与 YAML 文件执行批量导入并刷新列表
void ImportFromFolder()
{
    if (g_DataDir.empty())
        return;
    std::error_code ec;
    const std::string dir = g_DataDir + "/import";
    const fs::path dirPath = rui::Utf8Path(dir);
    fs::create_directories(dirPath, ec);

    int total = 0;
    for (const auto &e : fs::directory_iterator(dirPath, ec))
    {
        std::error_code fec;
        if (!e.is_regular_file(fec) || fec)
            continue;
        const std::string ext = rui::PathToUtf8(e.path().extension());
        if (ext != ".rmod" && ext != ".yaml" && ext != ".yml")
            continue;
        total += ImportOneFile(rui::PathToUtf8(e.path()));
    }

    Refresh();
    g_Status = "Imported " + std::to_string(total) + " snippet(s) from import/";
}

// ----------------------------------------------------------------------------
// ImGui 窗口渲染
// ----------------------------------------------------------------------------
// 绘制片段库工具栏、左侧片段选择列表以及右侧多行编辑器与状态栏
void DrawSnippetWindow(void *, int *)
{
    if (ImGui::Button("Refresh"))
        Refresh();
    ImGui::SameLine();
    if (ImGui::Button("New"))
        NewSnippet();
    ImGui::SameLine();
    if (ImGui::Button("Save"))
        SaveSelected();
    ImGui::SameLine();
    if (ImGui::Button("Export"))
        ExportSelected();
    ImGui::SameLine();
    if (ImGui::Button("Export All"))
        ExportAllAsPack();
    ImGui::SameLine();
    if (ImGui::Button("Import"))
        ImportFromFolder();
    ImGui::SameLine();
    if (ImGui::Button("Delete"))
        DeleteSelected();

    ImGui::Separator();

    ImGui::BeginChild("##list", ImVec2(190, 0), true);
    for (int i = 0; i < (int)g_Snippets.size(); ++i)
    {
        if (ImGui::Selectable(g_Snippets[i].name.c_str(), i == g_Selected))
        {
            g_Selected = i;
            LoadSelected();
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("##editor", ImVec2(0, 0), false);
    ImGui::InputTextMultiline("##yaml", g_Buffer, sizeof(g_Buffer), ImVec2(-1, -28));
    ImGui::TextDisabled("%s", g_Status.c_str());
    ImGui::EndChild();
}

}

// ----------------------------------------------------------------------------
// 插件生命周期与导出符号
// ----------------------------------------------------------------------------
// 插件初始化入口，获取数据目录、注册窗口并按环境变量触发自检流程
RUI_PLUGIN_SETUP("Snippet Library", "Robot-UI", "Manage reusable protocol field snippets", ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();

    if (api && api->data_dir)
        g_DataDir = api->data_dir();

    if (api && api->window_add)
    {
        api->window_add("Snippet Library", &DrawSnippetWindow, nullptr);
        if (api->window_set_size)
            api->window_set_size("Snippet Library", 760.0f, 460.0f);
    }

    Refresh();
    RUI_LOG_INFO("snippet library ready (%d snippets, dir=%s)",
                 (int)g_Snippets.size(), g_DataDir.c_str());

    // 仅在设置 RUI_SNIPPET_TEST 环境变量时执行导出与导入自测
    if (rui::HasEnv("RUI_SNIPPET_TEST"))
    {
        ExportAllAsPack();
        RUI_LOG_INFO("selftest export: %s", g_Status.c_str());

        ImportFromFolder();
        RUI_LOG_INFO("selftest import: %s", g_Status.c_str());

        Refresh();
        for (const auto &s : g_Snippets)
            RUI_LOG_INFO("selftest snippet: %s", s.name.c_str());
    }}

RUI_PLUGIN_SHUTDOWN_BEGIN()
{
}

RUI_PLUGIN_IMGUI_SUPPORT()

RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
