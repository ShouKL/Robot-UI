// ==========================================================================
// FilePanel.cpp — 文件面板契约里唯一需要 .cpp 的部分：系统保存对话框
// --------------------------------------------------------------------------
// 头文件里只留声明，FileManager（commdlg/fstream/Core.h）不再被 12 个编辑器
// 间接包含；需要弹框的编辑器直接调 filepanel::PickSavePath 即可。
// ==========================================================================
#include "FilePanel.h"

#include "..\io\FileDialog.h"

namespace filepanel
{
    std::string PickSavePath(const char* filter, const char* defaultExt)
    {
        return filedialog::Save(filter, defaultExt);
    }
} // namespace filepanel
