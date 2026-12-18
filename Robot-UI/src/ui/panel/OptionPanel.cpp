// ==========================================================================
// OptionPanel.cpp — 选项面板
// ==========================================================================
#include "OptionPanel.h"
#include "Walnut/Image.h"
#include <imgui_internal.h>
#include "..\Style.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <shlobj.h>
OptionPanel::OptionPanel()
{
    m_IconGeneral = Icons::CreateGear(16);
}
OptionPanel::~OptionPanel() {}
void OptionPanel::ReleaseIcons()
{
    m_IconGeneral.reset();
}
void OptionPanel::CancelShortcutCapture()
{
    m_RebindingAction = -1;
    m_RebindingWaitingRelease = true;
    if (m_ShortcutMgr)
        m_ShortcutMgr->SetCapturing(false);
}
void OptionPanel::DrawOptionPanel(bool* p_open)
{
    ImVec2 displaySize = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(displaySize.x * 0.85f, displaySize.y * 0.8f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(400, 300),
        ImVec2(displaySize.x, displaySize.y));
    if (!ImGui::Begin(TR("Option"), p_open, ImGuiWindowFlags_AlwaysVerticalScrollbar))
    {
        m_WindowFocused = false;
        ImGui::End();
        return;
    }
    m_WindowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    float footerHeight = ImGui::GetFrameHeightWithSpacing() + 5.0f;
    float availableHeight = ImGui::GetContentRegionAvail().y - footerHeight;
    if (ImGui::BeginTable("MainLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableSetupColumn("Sidebar", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Content", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        // ---- 左侧大类别选择（VS Code Codicons） ----
        ImGui::TableSetColumnIndex(0);
        const bool sideOpen = ImGui::BeginChild("SideBarChild", ImVec2(0, availableHeight), false);
        if (sideOpen)
        {
            if (!IsEditing())
                BeginEdit();
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            ImGui::Indent(10.0f);
            ImGui::TextDisabled("设置");
            ImGui::Spacing();
            const char* items[] = { "快捷键", "常规" };
            if (m_SelectedId < 0 || m_SelectedId >= IM_ARRAYSIZE(items))
                m_SelectedId = 0;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImU32 navAccent = ImGui::GetColorU32(ImGuiCol_CheckMark);
            const ImU32 navFill = ImGui::GetColorU32(ImGuiCol_CheckMark, 0.16f);
            for (int i = 0; i < IM_ARRAYSIZE(items); i++)
            {
                ImGui::PushID(i);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x;
                const float h = 34.0f;
                ImGui::InvisibleButton("##nav", ImVec2(w, h));
                const bool hovered = ImGui::IsItemHovered();
                const bool selected = (m_SelectedId == i);
                if (hovered)
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (selected)
                {
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), navFill, 4.0f);
                    dl->AddRectFilled(p, ImVec2(p.x + 2.0f, p.y + h), navAccent, 1.0f);
                }
                else if (hovered)
                {
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h),
                        ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.30f), 4.0f);
                }
                Walnut::Image* icon = (i == 0) ? nullptr : m_IconGeneral.get();
                const ImU32 iconTint = selected ? ImGui::GetColorU32(ImGuiCol_Text)
                    : ImGui::GetColorU32(ImGuiCol_TextDisabled);
                if (i == 0)
                    Icons::DrawKeyboard(dl, ImVec2(p.x + 16.0f, p.y + h * 0.5f), 16.0f, iconTint);
                else if (icon)
                    Icons::Draw(dl, icon, ImVec2(p.x + 16.0f, p.y + h * 0.5f), 16.0f, iconTint);
                dl->AddText(ImVec2(p.x + 34.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                    selected ? ImGui::GetColorU32(ImGuiCol_Text)
                             : ImGui::GetColorU32(ImGuiCol_TextDisabled),
                    items[i]);
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
                    m_SelectedId = i;
                ImGui::PopID();
            }
            // 底部版本占位，避免侧栏下半部分完全空着
            const float y = ImGui::GetWindowHeight() - 28.0f;
            if (ImGui::GetCursorPosY() < y)
                ImGui::SetCursorPosY(y);
            ImGui::TextDisabled("Robot UI");
            ImGui::Unindent(10.0f);
        }
        ImGui::EndChild();
        // ---- 右侧内容区 ----
        ImGui::TableSetColumnIndex(1);
        const bool detailsOpen = ImGui::BeginChild("DetailsChild", ImVec2(0, availableHeight), false);
        if (detailsOpen)
        {
            ImGui::Indent(10.0f);
            ImGui::Spacing();
            if (m_SelectedId == 0) {
                DrawShortcutsPanel();
            }
            else if (m_SelectedId == 1) {
                CancelShortcutCapture();
                DrawGeneralPanel();
            }
            ImGui::Unindent(10.0f);
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
    float buttonWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button(TR("Apply"), ImVec2(buttonWidth, 0)))
        ApplyEdit();
    ImGui::SameLine();
    if (ImGui::Button(TR("Close"), ImVec2(buttonWidth, 0)))
    {
        if (p_open) *p_open = false;
        CancelEdit();
    }
    ImGui::End();
}
void OptionPanel::BeginEdit()
{
    if (IsEditing()) return;
    EditDraftBase::BeginEdit();
    TakeSnapshots();
    WL_INFO_TAG("component", "Options editing started");
}
void OptionPanel::ApplyEdit()
{
    WL_INFO_TAG("component", "Applying configuration...");
    EditDraftBase::ApplyEdit();
}
void OptionPanel::CancelEdit()
{
    WL_INFO_TAG("component", "Reverting configuration...");
    EditDraftBase::CancelEdit();
}
void OptionPanel::TakeSnapshots()
{
}
// ---- 快捷键面板（可搜索 / 分组 / 键帽 / 冲突检测） ----
namespace {
const char* ActionZh(int action)
{
    switch (action)
    {
    case ShortcutManager::ACT_FILE_NEW:           return "新建文件";
    case ShortcutManager::ACT_FILE_OPEN:          return "打开文件";
    case ShortcutManager::ACT_FILE_SAVE:          return "保存";
    case ShortcutManager::ACT_FILE_SAVEAS:        return "另存为";
    case ShortcutManager::ACT_UNDO:               return "撤销";
    case ShortcutManager::ACT_REDO:               return "重做";
    case ShortcutManager::ACT_TOGGLE_OPTION:      return "切换选项面板";
    case ShortcutManager::ACT_TOGGLE_STATUS:      return "切换状态面板";
    case ShortcutManager::ACT_TOGGLE_TERMINAL:    return "切换终端";
    case ShortcutManager::ACT_TOGGLE_MONITORWALL: return "切换监视墙";
    case ShortcutManager::ACT_TOGGLE_ABOUT:       return "关于";
    default:                                      return "";
    }
}
const char* CategoryZh(int action)
{
    switch (action)
    {
    case ShortcutManager::ACT_FILE_NEW:
    case ShortcutManager::ACT_FILE_OPEN:
    case ShortcutManager::ACT_FILE_SAVE:
    case ShortcutManager::ACT_FILE_SAVEAS:        return "文件";
    case ShortcutManager::ACT_UNDO:
    case ShortcutManager::ACT_REDO:               return "编辑";
    case ShortcutManager::ACT_TOGGLE_OPTION:
    case ShortcutManager::ACT_TOGGLE_STATUS:
    case ShortcutManager::ACT_TOGGLE_TERMINAL:
    case ShortcutManager::ACT_TOGGLE_MONITORWALL:
    case ShortcutManager::ACT_TOGGLE_ABOUT:       return "导航";
    default:                                      return "";
    }
}
bool SameBinding(const ShortcutBinding& a, const ShortcutBinding& b)
{
    return a.key == b.key && a.ctrl == b.ctrl && a.shift == b.shift && a.alt == b.alt;
}
bool BindingModified(const ShortcutManager& mgr, int action)
{
    return !SameBinding(mgr.GetBinding(action), ShortcutManager::GetDefaultBinding(action));
}
int ConflictAction(const ShortcutManager& mgr, int action)
{
    const ShortcutBinding& b = mgr.GetBinding(action);
    if (!b.IsValid()) return -1;
    for (int i = 0; i < mgr.GetActionCount(); ++i)
        if (i != action && b.IsValid() && SameBinding(b, mgr.GetBinding(i)))
            return i;
    return -1;
}
std::string LowerAscii(std::string s)
{
    for (char& c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}
ImU32 AccentU32(float alpha)
{
    ImVec4 c = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    c.w = alpha;
    return ImGui::GetColorU32(c);
}
void DrawKeycaps(ImDrawList* dl, const ImVec2& p, float w,
    const ShortcutBinding& b, bool rebinding, bool conflict)
{
    const float top = p.y + 7.0f;
    const float h = 22.0f;
    const float pad = 7.0f;
    const float gap = 4.0f;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 keyBg = ImGui::GetColorU32(ImGuiCol_FrameBg);
    const ImU32 keyBorder = conflict ? IM_COL32(230, 170, 70, 255)
        : ImGui::GetColorU32(ImGuiCol_Border);

    if (rebinding)
    {
        const char* s = "按下按键…";
        const ImVec2 ts = ImGui::CalcTextSize(s);
        const float bw = ts.x + pad * 2.0f;
        const float x = p.x + w - 12.0f - bw;
        dl->AddRectFilled(ImVec2(x, top), ImVec2(x + bw, top + h), AccentU32(0.18f), 4.0f);
        dl->AddRect(ImVec2(x, top), ImVec2(x + bw, top + h), ImGui::GetColorU32(ImGuiCol_CheckMark), 4.0f);
        dl->AddText(ImVec2(x + pad, top + (h - ts.y) * 0.5f), text, s);
        return;
    }

    std::vector<std::string> tokens;
    if (!b.IsValid())
    {
        tokens.push_back("未绑定");
    }
    else
    {
        if (b.ctrl)  tokens.push_back("Ctrl");
        if (b.shift) tokens.push_back("Shift");
        if (b.alt)   tokens.push_back("Alt");
        tokens.push_back(ShortcutManager::KeyName(b.key));
    }

    float total = 0.0f;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        total += ImGui::CalcTextSize(tokens[i].c_str()).x + pad * 2.0f;
        if (i) total += gap;
    }
    float x = p.x + w - 12.0f - total;
    if (conflict)
    {
        x -= 16.0f;
        dl->AddText(ImVec2(x + 3.0f, top + 3.0f), IM_COL32(230, 170, 70, 255), "!");
        x += 16.0f;
    }
    for (const std::string& token : tokens)
    {
        const ImVec2 ts = ImGui::CalcTextSize(token.c_str());
        const float bw = ts.x + pad * 2.0f;
        dl->AddRectFilled(ImVec2(x, top), ImVec2(x + bw, top + h), keyBg, 4.0f);
        dl->AddRect(ImVec2(x, top), ImVec2(x + bw, top + h), keyBorder, 4.0f);
        dl->AddText(ImVec2(x + pad, top + (h - ts.y) * 0.5f),
            b.IsValid() ? text : muted, token.c_str());
        x += bw + gap;
    }
}
} // namespace

void OptionPanel::DrawShortcutsPanel()
{
    ImGui::Spacing();
    ImGui::TextColored(UI::Color::InfoV4(), "键盘快捷键");
    ImGui::TextWrapped("点击一行重新绑定；Esc 取消；右键恢复默认或清除绑定。");
    ImGui::Spacing();
    if (!m_ShortcutMgr)
    {
        ImGui::TextDisabled("ShortcutManager 不可用。");
        return;
    }
    if (m_RebindingAction >= 0)
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.30f, 1.0f),
            "录制中：全局快捷键已暂停，按下新组合键或 Esc 取消。");

    // 重新绑定：等所有按键释放后捕获第一个非修饰键
    if (m_RebindingAction >= 0)
    {
        auto& io = ImGui::GetIO();
        if (m_RebindingWaitingRelease)
        {
            bool anyKeyDown = false;
            for (ImGuiKey k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END;
                k = (ImGuiKey)((int)k + 1))
                if (ImGui::IsKeyDown(k)) { anyKeyDown = true; break; }
            if (!io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !anyKeyDown)
                m_RebindingWaitingRelease = false;
        }
        else
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            {
                m_RebindingAction = -1;
                m_RebindingWaitingRelease = true;
                m_ShortcutMgr->SetCapturing(false);
            }
            else
            {
                for (ImGuiKey key : ShortcutManager::GetBindableKeys())
                {
                    if (key == ImGuiKey_LeftCtrl || key == ImGuiKey_RightCtrl ||
                        key == ImGuiKey_LeftShift || key == ImGuiKey_RightShift ||
                        key == ImGuiKey_LeftAlt || key == ImGuiKey_RightAlt)
                        continue;
                    if (ImGui::IsKeyPressed(key, false))
                    {
                        const int action = m_RebindingAction;
                        auto& b = m_ShortcutMgr->GetBinding(m_RebindingAction);
                        b.key = key;
                        b.ctrl = io.KeyCtrl;
                        b.shift = io.KeyShift;
                        b.alt = io.KeyAlt;
                        m_RebindingAction = -1;
                        m_RebindingWaitingRelease = true;
                        m_ShortcutMgr->SetCapturing(false);
                        WL_INFO_TAG("OPTION", "shortcut captured action={} key={}", action, (int)key);
                        break;
                    }
                }
            }
        }
    }

    static char s_Search[128] = {};
    static int s_Filter = 0;   // 0=全部，1=已修改，2=冲突
    ImGui::SetNextItemWidth(300.0f);
    ImGui::InputTextWithHint("##shortcutsearch", "搜索动作、分类或按键…", s_Search, sizeof(s_Search));
    if (ImGui::IsItemActivated())
    {
        m_RebindingAction = -1;
        m_ShortcutMgr->SetCapturing(false);
    }

    ImGui::SameLine();
    auto chip = [&](const char* label, int value) {
        const bool active = (s_Filter == value);
        if (active)
        {
            ImVec4 c = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
            c.w = 0.32f;
            ImGui::PushStyleColor(ImGuiCol_Button, c);
        }
        if (ImGui::SmallButton(label))
            s_Filter = value;
        if (active)
            ImGui::PopStyleColor();
        ImGui::SameLine();
        };
    chip("全部", 0);
    chip("已修改", 1);
    chip("冲突", 2);

    const float resetW = 88.0f;
    const float resetX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - resetW;
    if (resetX > ImGui::GetCursorPosX())
        ImGui::SetCursorPosX(resetX);
    if (ImGui::Button("恢复全部", ImVec2(resetW, 0)))
        ImGui::OpenPopup("##resetall");
    if (ImGui::BeginPopupModal("##resetall", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("恢复所有快捷键到默认？");
        ImGui::Spacing();
        if (ImGui::Button("恢复", ImVec2(90, 0)))
        {
            for (int i = 0; i < m_ShortcutMgr->GetActionCount(); ++i)
                m_ShortcutMgr->GetBinding(i) = ShortcutManager::GetDefaultBinding(i);
            m_RebindingAction = -1;
            m_ShortcutMgr->SetCapturing(false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(90, 0)))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const std::string query = LowerAscii(s_Search);
    auto matches = [&](int action) {
        if (s_Filter == 1 && !BindingModified(*m_ShortcutMgr, action))
            return false;
        if (s_Filter == 2 && ConflictAction(*m_ShortcutMgr, action) < 0)
            return false;
        if (!query.empty())
        {
            std::string hay = std::string(ActionZh(action)) + " " + CategoryZh(action) + " "
                + ShortcutManager::GetActionLabel(action) + " "
                + m_ShortcutMgr->GetBinding(action).ToString();
            if (LowerAscii(hay).find(query) == std::string::npos)
                return false;
        }
        return true;
        };

    auto drawRow = [&](int action) {
        ImGui::PushID(action);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        const float h = 34.0f;
        ImGui::InvisibleButton("##row", ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        const bool rebinding = (m_RebindingAction == action);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !rebinding)
        {
            // 结束搜索框等控件的输入焦点，避免下一帧 WantTextInput 取消录制
            ImGui::ClearActiveID();
            m_RebindingAction = action;
            m_RebindingWaitingRelease = true;
            m_ShortcutMgr->SetCapturing(true);
            WL_INFO_TAG("OPTION", "shortcut capture start action={}", action);
        }
        if (hovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (rebinding)
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), AccentU32(0.14f), 4.0f);
        else if (hovered)
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h),
                ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.35f), 4.0f);
        if (rebinding)
            dl->AddRectFilled(p, ImVec2(p.x + 2.0f, p.y + h), AccentU32(1.0f), 1.0f);

        const bool modified = BindingModified(*m_ShortcutMgr, action);
        const int conflict = ConflictAction(*m_ShortcutMgr, action);
        const ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
        const float ty = p.y + (h - ImGui::GetTextLineHeight()) * 0.5f;
        float tx = p.x + 10.0f;
        if (modified)
        {
            dl->AddCircleFilled(ImVec2(p.x + 6.0f, p.y + h * 0.5f), 2.5f, AccentU32(1.0f));
            tx += 8.0f;
        }
        dl->AddText(ImVec2(tx, ty), textCol, ActionZh(action));
        DrawKeycaps(dl, p, w, m_ShortcutMgr->GetBinding(action), rebinding, conflict >= 0);
        dl->AddLine(ImVec2(p.x, p.y + h - 0.5f), ImVec2(p.x + w, p.y + h - 0.5f),
            IM_COL32(255, 255, 255, 14));

        if (hovered)
        {
            if (conflict >= 0)
                ImGui::SetTooltip("与「%s」冲突；点击重新绑定", ActionZh(conflict));
            else
                ImGui::SetTooltip("点击重新绑定；右键更多");
        }

        if (ImGui::BeginPopupContextItem("##rowctx"))
        {
            if (ImGui::MenuItem("恢复默认", nullptr, false, modified))
            {
                m_ShortcutMgr->GetBinding(action) = ShortcutManager::GetDefaultBinding(action);
                m_RebindingAction = -1;
                m_ShortcutMgr->SetCapturing(false);
            }
            if (ImGui::MenuItem("清除绑定", nullptr, false,
                m_ShortcutMgr->GetBinding(action).IsValid()))
            {
                m_ShortcutMgr->GetBinding(action) = ShortcutBinding{};
                m_RebindingAction = -1;
                m_ShortcutMgr->SetCapturing(false);
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
        };

    const char* categories[] = { "文件", "编辑", "导航" };
    int shown = 0;
    for (const char* cat : categories)
    {
        int count = 0;
        for (int i = 0; i < m_ShortcutMgr->GetActionCount(); ++i)
            if (std::strcmp(CategoryZh(i), cat) == 0 && matches(i))
                ++count;
        if (count == 0)
            continue;
        shown += count;
        char title[96];
        std::snprintf(title, sizeof(title), "%s  %d", cat, count);
        if (ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (int i = 0; i < m_ShortcutMgr->GetActionCount(); ++i)
            {
                if (std::strcmp(CategoryZh(i), cat) != 0 || !matches(i))
                    continue;
                drawRow(i);
            }
            ImGui::Spacing();
        }
    }
    if (shown == 0)
        ImGui::TextDisabled("没有匹配的快捷键。");
}
// ---- General Panel ----
void OptionPanel::DrawGeneralPanel()
{
    ImGui::Spacing();
    ImGui::TextColored(UI::Color::InfoV4(), "编辑行为");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    if (m_Autosave)
    {
        ImGui::Checkbox(TR("Auto save after edit"), m_Autosave);
        const std::string saveHint = m_ShortcutMgr
            ? m_ShortcutMgr->GetShortcutHint(ShortcutManager::ACT_FILE_SAVE)
            : std::string("Ctrl + S");
        ImGui::TextColored(UI::Color::TextMutedV4(), "关闭后请使用 文件 > 保存（%s）",
            saveHint.empty() ? "未绑定" : saveHint.c_str());
    }
    ImGui::Spacing();
    ImGui::Spacing();
}
