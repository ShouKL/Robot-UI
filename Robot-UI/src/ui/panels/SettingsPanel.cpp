// ============================================================================
// File   : Robot-UI/src/ui/panels/SettingsPanel.cpp
// Module : UI / Panels
// Brief  : 实现 OptionPanel 设置窗口渲染、快捷键重绑定与草稿编辑控制
// Details:
//   - DrawOptionPanel 渲染双栏设置，并用 BeginEdit/ApplyEdit 管理草稿
//   - DrawShortcutsPanel 与 DrawKeycaps 实现快捷键搜索、冲突检测与重绑定
//   - DrawGeneralPanel 渲染自动保存项，构造与析构注册/释放图标资源
// ============================================================================
#include "ui/panels/SettingsPanel.h"
#include "core/StringUtil.h"
#include "core/GpuResourceRegistry.h"
#include "Walnut/Image.h"
#include <imgui_internal.h>
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// 生命周期与资源管理
// ----------------------------------------------------------------------------
// 初始化选项面板图标并向 GpuResourceRegistry 注册资源释放回调
OptionPanel::OptionPanel()
{
    m_IconGeneral = Icons::CreateGear(16);
    GpuResourceRegistry::Register("option.icons", [this]() { ReleaseIcons(); });
}
OptionPanel::~OptionPanel()
{
    // 析构时必须注销回调，防止面板销毁后设备重建触发悬空 this 调用
    GpuResourceRegistry::Unregister("option.icons");
}
// 清空通用设置图标智能指针，释放底层 GPU 纹理资源
void OptionPanel::ReleaseIcons()
{
    m_IconGeneral.reset();
}
// 复位快捷键录制状态并解除 ShortcutManager 捕获锁
void OptionPanel::CancelShortcutCapture()
{
    m_RebindingAction = -1;
    m_RebindingWaitingRelease = true;
    if (m_ShortcutMgr)
        m_ShortcutMgr->SetCapturing(false);
}

// ----------------------------------------------------------------------------
// 主面板绘制与编辑事务
// ----------------------------------------------------------------------------
// 渲染选项主窗口布局，包含左侧分类导航、右侧分页内容及底部操作按钮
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
    {
        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        // 登记选项主窗口屏幕区域到 uitargets 供自动化与引导定位
        uitargets::Set("panel.option", wp, ImVec2(wp.x + ws.x, wp.y + ws.y));
    }
    m_WindowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    float footerHeight = ImGui::GetFrameHeightWithSpacing() + 5.0f;
    float availableHeight = ImGui::GetContentRegionAvail().y - footerHeight;
    if (ImGui::BeginTable("MainLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableSetupColumn("Sidebar", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Content", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const bool sideOpen = ImGui::BeginChild("SideBarChild", ImVec2(0, availableHeight), false);
        if (sideOpen)
        {
            // 侧栏内容首次展开时自动进入编辑草稿态，确保改动支持整体取消回滚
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
            const float y = ImGui::GetWindowHeight() - 28.0f;
            if (ImGui::GetCursorPosY() < y)
                ImGui::SetCursorPosY(y);
            ImGui::TextDisabled("Robot UI");
            ImGui::Unindent(10.0f);
        }
        ImGui::EndChild();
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
                // 切换至常规页前强制中止快捷键录制，避免离开后继续拦截全局按键
                CancelShortcutCapture();
                DrawGeneralPanel();
            }
            ImGui::Unindent(10.0f);
        }
        ImGui::EndChild();
        // 仅在快捷键分页激活时登记控件锚点，防止其他分页覆盖定位信息
        if (m_SelectedId == 0)
            uitargets::SetLastItem("panel.option.shortcuts");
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
// 启动设置编辑会话，委派基类进入草稿态并记录日志
void OptionPanel::BeginEdit()
{
    if (IsEditing()) return;
    EditDraftBase::BeginEdit();
    TakeSnapshots();
    WL_INFO_TAG("component", "Options editing started");
}
// 提交当前设置草稿并委派 EditDraftBase 应用改动
void OptionPanel::ApplyEdit()
{
    WL_INFO_TAG("component", "Applying configuration...");
    EditDraftBase::ApplyEdit();
}
// 放弃未提交设置改动并委派 EditDraftBase 回滚状态
void OptionPanel::CancelEdit()
{
    WL_INFO_TAG("component", "Reverting configuration...");
    EditDraftBase::CancelEdit();
}
void OptionPanel::TakeSnapshots()
{
}

// ----------------------------------------------------------------------------
// 快捷键辅助函数与键帽绘制
// ----------------------------------------------------------------------------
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
// 查找与指定动作快捷键冲突的其他有效动作索引，无冲突返回 -1
int ConflictAction(const ShortcutManager& mgr, int action)
{
    const ShortcutBinding& b = mgr.GetBinding(action);
    if (!b.IsValid()) return -1;
    for (int i = 0; i < mgr.GetActionCount(); ++i)
        if (i != action && b.IsValid() && SameBinding(b, mgr.GetBinding(i)))
            return i;
    return -1;
}
inline std::string LowerAscii(std::string s) { return rui::ToLower(std::move(s)); }
ImU32 AccentU32(float alpha)
{
    ImVec4 c = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    c.w = alpha;
    return ImGui::GetColorU32(c);
}
// 在行尾右对齐绘制快捷键键帽及冲突标记，录制中显示等待按键提示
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
    // 存在键位冲突时在键帽组左侧预留 16px 宽度绘制黄色感叹号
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
}

// ----------------------------------------------------------------------------
// 快捷键分页与按键录制
// ----------------------------------------------------------------------------
// 渲染快捷键配置分页，支持按键捕获录制、筛选搜索、冲突提示及重置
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

    if (m_RebindingAction >= 0)
    {
        auto& io = ImGui::GetIO();
        // 等待全部修饰键与命名键松开后再捕获，避免触发点击时的残留按键被误录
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
                    // 忽略单独的左右修饰键，修饰状态统一通过 io 标志与主键组合记录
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
    static int s_Filter = 0;
    ImGui::SetNextItemWidth(300.0f);
    ImGui::InputTextWithHint("##shortcutsearch", "搜索动作、分类或按键…", s_Search, sizeof(s_Search));
    // 激活搜索框时立即退出按键录制，防止搜索输入被误捕获为快捷键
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
        {
            ImVec2 a, b;
            // 仅记录首条可见快捷键行的屏幕区域，避免列表中后续行覆盖锚点
            if (!uitargets::Get("panel.option.first_shortcut", a, b))
                uitargets::SetLastItem("panel.option.first_shortcut");
        }
        const bool hovered = ImGui::IsItemHovered();
        const bool rebinding = (m_RebindingAction == action);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !rebinding)
        {
            // 清除 ImGui 活动控件焦点，防止按钮持续捕获输入影响按键录制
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

// ----------------------------------------------------------------------------
// 常规设置分页
// ----------------------------------------------------------------------------
// 渲染常规设置分页，提供编辑后自动保存开关及对应保存快捷键提示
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
        // ShortcutManager 不可用时兜底显示默认 Ctrl + S 提示
        const std::string saveHint = m_ShortcutMgr
            ? m_ShortcutMgr->GetShortcutHint(ShortcutManager::ACT_FILE_SAVE)
            : std::string("Ctrl + S");
        ImGui::TextColored(UI::Color::TextMutedV4(), "关闭后请使用 文件 > 保存（%s）",
            saveHint.empty() ? "未绑定" : saveHint.c_str());
    }
    ImGui::Spacing();
    ImGui::Spacing();
}
