// ============================================================================
// snippet_library — 片段库插件
// ----------------------------------------------------------------------------
// 定位：辅助。核心没有它也能工作（协议编辑器里可直接粘贴 YAML）。
// 职责：管理 <插件数据>/snippets/*.yaml —— 新建、编辑、保存、导出、删除。
// 不做协议解析：解析与插入由核心的协议编辑器完成。
// ============================================================================

#include "rui_plugin.h"
#include "rui_ui.h"

#include <imgui.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

namespace fs = std::filesystem;

struct Snippet
{
    std::string path;
    std::string name;
};

std::vector<Snippet> g_Snippets;
int                  g_Selected = -1;
char                 g_Buffer[8192] = {};
std::string          g_Status = "就绪";
std::string          g_DataDir;

std::string SnippetDir()
{
    return g_DataDir + "/snippets";
}

void LoadSelected();   // 前置声明：Refresh 里会用到

void Refresh()
{
    g_Snippets.clear();
    std::error_code ec;
    const std::string dir = SnippetDir();
    if (!fs::exists(fs::u8path(dir), ec))
        fs::create_directories(fs::u8path(dir), ec);

    for (const auto &e : fs::directory_iterator(fs::u8path(dir), ec))
    {
        if (!e.is_regular_file())
            continue;
        Snippet s;
        s.path = e.path().string();
        s.name = e.path().filename().string();
        g_Snippets.push_back(std::move(s));
    }

    if (g_Selected >= (int)g_Snippets.size())
        g_Selected = (int)g_Snippets.size() - 1;

    // 第一次进来默认选中第一个，免得编辑区空着
    if (g_Selected < 0 && !g_Snippets.empty())
    {
        g_Selected = 0;
        LoadSelected();
    }
}

void LoadSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::FILE *fp = nullptr;
    if (fopen_s(&fp, g_Snippets[g_Selected].path.c_str(), "rb") != 0 || !fp)
    {
        g_Status = "打开失败";
        return;
    }
    const size_t n = std::fread(g_Buffer, 1, sizeof(g_Buffer) - 1, fp);
    g_Buffer[n] = 0;
    std::fclose(fp);
    g_Status = "已载入 " + g_Snippets[g_Selected].name;
}

void SaveSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::FILE *fp = nullptr;
    if (fopen_s(&fp, g_Snippets[g_Selected].path.c_str(), "wb") != 0 || !fp)
    {
        g_Status = "写入失败";
        return;
    }
    std::fwrite(g_Buffer, 1, std::strlen(g_Buffer), fp);
    std::fclose(fp);
    g_Status = "已保存 " + g_Snippets[g_Selected].name;
}

void NewSnippet()
{
    static int counter = 1;
    char name[64];
    std::snprintf(name, sizeof(name), "snippet%d.yaml", counter++);
    const std::string path = SnippetDir() + "/" + name;

    std::FILE *fp = nullptr;
    if (fopen_s(&fp, path.c_str(), "wb") == 0 && fp)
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
    g_Status = std::string("已新建 ") + name;
}

void DeleteSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::error_code ec;
    fs::remove(fs::u8path(g_Snippets[g_Selected].path), ec);
    g_Status = "已删除";
    Refresh();
    g_Selected = -1;
    g_Buffer[0] = 0;
}

// 导出到 data/export/，方便拷给别人
void ExportSelected()
{
    if (g_Selected < 0 || g_Selected >= (int)g_Snippets.size())
        return;

    std::error_code ec;
    const std::string dir = g_DataDir + "/export";
    fs::create_directories(fs::u8path(dir), ec);

    const std::string dst = dir + "/" + g_Snippets[g_Selected].name;
    fs::copy_file(fs::u8path(g_Snippets[g_Selected].path), fs::u8path(dst),
                  fs::copy_options::overwrite_existing, ec);

    g_Status = ec ? "导出失败" : ("已导出到 " + dir);
}

// ---------------------------------------------------------------------------
// .rmod 包：纯文本，无压缩，便于 diff 和手工编辑
//   rmod 1
//   name ThrustPack
//   snippet motor.yaml
//   <内容若干行>
//   snippet servo.yaml
//   <内容若干行>
// ---------------------------------------------------------------------------
std::string ReadAll(const std::string &path)
{
    std::FILE *fp = nullptr;
    std::string out;
    if (fopen_s(&fp, path.c_str(), "rb") != 0 || !fp)
        return out;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0)
        out.append(buf, n);
    std::fclose(fp);
    return out;
}

void WriteAll(const std::string &path, const std::string &text)
{
    std::FILE *fp = nullptr;
    if (fopen_s(&fp, path.c_str(), "wb") != 0 || !fp)
        return;
    std::fwrite(text.data(), 1, text.size(), fp);
    std::fclose(fp);
}

void ExportAllAsPack()
{
    if (g_Snippets.empty())
    {
        g_Status = "没有可导出的片段";
        return;
    }

    std::error_code ec;
    const std::string dir = g_DataDir + "/export";
    fs::create_directories(fs::u8path(dir), ec);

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
    g_Status = "已导出 " + std::to_string(g_Snippets.size()) + " 个片段到 " + packPath;
}

// 导入一个 .rmod 或单个片段 YAML
int ImportOneFile(const std::string &path)
{
    const std::string text = ReadAll(path);
    if (text.empty())
        return 0;

    auto safeName = [](const std::string &n) {
        std::string out;
        for (char c : n)
            out += (c == '/' || c == '\\' || c == ':') ? '_' : c;
        return out.empty() ? std::string("imported.yaml") : out;
    };

    int imported = 0;
    std::error_code ec;
    const std::string dir = SnippetDir();
    fs::create_directories(fs::u8path(dir), ec);

    // 判断是不是 rmod 包
    const bool isPack = text.rfind("rmod ", 0) == 0;

    if (!isPack)
    {
        const std::string dst = dir + "/" + safeName(fs::u8path(path).filename().string());
        fs::copy_file(fs::u8path(path), fs::u8path(dst), fs::copy_options::overwrite_existing, ec);
        return ec ? 0 : 1;
    }

    // 逐段解析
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

void ImportFromFolder()
{
    std::error_code ec;
    const std::string dir = g_DataDir + "/import";
    fs::create_directories(fs::u8path(dir), ec);

    int total = 0;
    for (const auto &e : fs::directory_iterator(fs::u8path(dir), ec))
    {
        if (!e.is_regular_file())
            continue;
        const std::string ext = e.path().extension().string();
        if (ext != ".rmod" && ext != ".yaml" && ext != ".yml")
            continue;
        total += ImportOneFile(e.path().string());
    }

    Refresh();
    g_Status = "从 import/ 导入 " + std::to_string(total) + " 个片段";
}

void DrawSnippetWindow(void *, int *)
{
    if (ImGui::Button("刷新"))
        Refresh();
    ImGui::SameLine();
    if (ImGui::Button("新建"))
        NewSnippet();
    ImGui::SameLine();
    if (ImGui::Button("保存"))
        SaveSelected();
    ImGui::SameLine();
    if (ImGui::Button("导出"))
        ExportSelected();
    ImGui::SameLine();
    if (ImGui::Button("导出全部"))
        ExportAllAsPack();
    ImGui::SameLine();
    if (ImGui::Button("导入"))
        ImportFromFolder();
    ImGui::SameLine();
    if (ImGui::Button("删除"))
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

} // namespace

RUI_PLUGIN_SETUP("Snippet Library", "Robot-UI", "片段库：管理可插入的字段片段", "1.0.0")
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

    // 开发自测：导出全部 → 从 import/ 导入 → 再列一遍
    if (std::getenv("RUI_SNIPPET_TEST"))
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
