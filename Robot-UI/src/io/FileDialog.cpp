// ==========================================================================
// FileDialog.cpp — Win32 打开/保存/选文件夹对话框
// ==========================================================================
#include "FileDialog.h"

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

#include <string>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")

namespace
{
    // FileManager 里的 exe 目录（对话框初始位置）；这里独立实现，避免反向依赖
    std::string ExeDir()
    {
        char exePath[MAX_PATH] = "";
        GetModuleFileNameA(nullptr, exePath, sizeof(exePath));
        const size_t pos = std::string(exePath).find_last_of("\\/");
        return pos == std::string::npos ? std::string() : std::string(exePath).substr(0, pos + 1);
    }

    std::wstring Utf8ToWide(const std::string& text)
    {
        if (text.empty()) return {};
        const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
        if (size <= 0) return {};
        std::wstring out((size_t)size, L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
        return out;
    }

    std::string WideToUtf8(const wchar_t* text)
    {
        if (!text || !text[0]) return {};
        const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
        if (size <= 1) return {};
        std::string out((size_t)size - 1, '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size - 1, nullptr, nullptr);
        return out;
    }

    int CALLBACK BrowseCallback(HWND hwnd, UINT msg, LPARAM /*lp*/, LPARAM data)
    {
        if (msg == BFFM_INITIALIZED && data)
            ::SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
        return 0;
    }
} // namespace

namespace filedialog
{
    std::string Open(const char* filter)
    {
        HWND hwnd = GetActiveWindow();
        char filePath[MAX_PATH] = "";
        const std::string exeDir = ExeDir();
        OPENFILENAMEA ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = filter ? filter : "All Files (*.*)\0*.*\0";
        ofn.lpstrFile = filePath;
        ofn.nMaxFile = sizeof(filePath);
        ofn.lpstrInitialDir = exeDir.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (GetOpenFileNameA(&ofn))
            return filePath;
        return "";
    }

    std::string Save(const char* filter, const char* defaultExt)
    {
        HWND hwnd = GetActiveWindow();
        char filePath[MAX_PATH] = "";
        const std::string exeDir = ExeDir();
        OPENFILENAMEA ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = filter ? filter : "All Files (*.*)\0*.*\0";
        ofn.lpstrFile = filePath;
        ofn.nMaxFile = sizeof(filePath);
        ofn.lpstrDefExt = defaultExt;
        ofn.lpstrInitialDir = exeDir.c_str();
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (GetSaveFileNameA(&ofn))
            return filePath;
        return "";
    }

    std::string PickFolder(const char* title, const std::string& initialDir)
    {
        const std::wstring wideTitle = Utf8ToWide(title ? title : "Choose folder");
        const std::wstring wideInitial = Utf8ToWide(initialDir);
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
        ::CoTaskMemFree(idList);
        return ok ? WideToUtf8(path) : std::string();
    }
} // namespace filedialog
