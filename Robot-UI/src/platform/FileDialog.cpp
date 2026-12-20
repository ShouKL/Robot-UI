// ============================================================================
// File   : Robot-UI/src/platform/FileDialog.cpp
// Module : Platform / Dialog
// Brief  : 基于 Win32 对话框 API 实现文件打开、保存与选目录
// Details:
//   - Open 与 Save 调用 GetOpenFileNameW / GetSaveFileNameW
//   - PickFolder 调用 SHBrowseForFolderW 与 BrowseCallback 选目录
//   - 使用 FilterUtf8ToWide 与 rui 字符串函数转换 UTF-8 与宽字符
// ============================================================================
#include "platform/FileDialog.h"
#include "core/StringUtil.h"

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

#include <string>
#include <vector>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")

// ----------------------------------------------------------------------------
// 内部辅助函数
// ----------------------------------------------------------------------------
namespace
{
    // 获取当前可执行文件所在目录的宽字符串路径并保留末尾分隔符
    std::wstring ExeDirWide()
    {
        wchar_t exePath[4096] = {};
        const DWORD n = ::GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
        if (n == 0)
            return {};
        std::wstring ws(exePath, n);
        const size_t pos = ws.find_last_of(L"\\/");
        return pos == std::wstring::npos ? std::wstring() : ws.substr(0, pos + 1);
    }

    // 将双空字符结尾的 UTF-8 过滤器字符串转换为 Win32 宽字符缓冲
    std::vector<wchar_t> FilterUtf8ToWide(const char* filter)
    {
        const char* src = filter ? filter : "All Files (*.*)\0*.*\0";
        std::vector<wchar_t> out;
        // Win32 文件过滤器以双空字符终止，需逐段转换并保留分隔空字符
        while (*src)
        {
            const std::wstring seg = rui::Utf8ToWide(src);
            out.insert(out.end(), seg.begin(), seg.end());
            out.push_back(L'\0');
            src += std::strlen(src) + 1;
        }
        out.push_back(L'\0');
        return out;
    }

    // 目录选择框初始化完成时将初始高亮路径发送至对话框窗口
    int CALLBACK BrowseCallback(HWND hwnd, UINT msg, LPARAM  , LPARAM data)
    {
        if (msg == BFFM_INITIALIZED && data)
            ::SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
        return 0;
    }
}

// ----------------------------------------------------------------------------
// 文件与目录选择对话框接口
// ----------------------------------------------------------------------------
namespace filedialog
{
    // 弹出系统打开文件对话框并返回用户选中的 UTF-8 文件路径
    std::string Open(const char* filter)
    {
        HWND hwnd = ::GetActiveWindow();
        wchar_t filePath[4096] = {};
        const std::wstring exeDir = ExeDirWide();
        const std::vector<wchar_t> wideFilter = FilterUtf8ToWide(filter);
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = wideFilter.data();
        ofn.lpstrFile = filePath;
        ofn.nMaxFile = (DWORD)(sizeof(filePath) / sizeof(filePath[0]));
        ofn.lpstrInitialDir = exeDir.empty() ? nullptr : exeDir.c_str();
        // 启用 OFN_NOCHANGEDIR 防止对话框切换进程当前工作目录
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (::GetOpenFileNameW(&ofn))
            return rui::WideToUtf8(filePath);
        return "";
    }

    // 弹出系统保存文件对话框并返回用户指定的 UTF-8 保存路径
    std::string Save(const char* filter, const char* defaultExt)
    {
        HWND hwnd = ::GetActiveWindow();
        wchar_t filePath[4096] = {};
        const std::wstring exeDir = ExeDirWide();
        const std::vector<wchar_t> wideFilter = FilterUtf8ToWide(filter);
        const std::wstring wideExt = defaultExt ? rui::Utf8ToWide(defaultExt) : std::wstring();
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = wideFilter.data();
        ofn.lpstrFile = filePath;
        ofn.nMaxFile = (DWORD)(sizeof(filePath) / sizeof(filePath[0]));
        ofn.lpstrDefExt = wideExt.empty() ? nullptr : wideExt.c_str();
        ofn.lpstrInitialDir = exeDir.empty() ? nullptr : exeDir.c_str();
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (::GetSaveFileNameW(&ofn))
            return rui::WideToUtf8(filePath);
        return "";
    }

    // 弹出系统目录浏览对话框并返回用户选中的 UTF-8 目录路径
    std::string PickFolder(const char* title, const std::string& initialDir)
    {
        const std::wstring wideTitle = rui::Utf8ToWide(title ? title : "Choose folder");
        const std::wstring wideInitial = rui::Utf8ToWide(initialDir);
        wchar_t path[MAX_PATH] = {};
        BROWSEINFOW info = {};
        info.hwndOwner = ::GetActiveWindow();
        info.lpszTitle = wideTitle.empty() ? nullptr : wideTitle.c_str();
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
        info.lpfn = BrowseCallback;
        info.lParam = wideInitial.empty() ? 0 : (LPARAM)wideInitial.c_str();
        PIDLIST_ABSOLUTE idList = ::SHBrowseForFolderW(&info);
        if (!idList)
            return {};
        const bool ok = ::SHGetPathFromIDListW(idList, path) != FALSE;
        // SHBrowseForFolderW 返回的 PIDL 由外壳分配，必须调用 CoTaskMemFree 释放
        ::CoTaskMemFree(idList);
        return ok ? rui::WideToUtf8(path) : std::string();
    }
}
