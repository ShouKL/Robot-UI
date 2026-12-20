// ============================================================================
// File   : Robot-UI/src/ui/panels/OnboardingPanel.h
// Module : UI / Panels
// Brief  : 声明支持实时状态感知的新手引导面板类 OnboardingPanel
// Details:
//   - 定义 LiveState 与 Callbacks 结构，将引导步骤与宿主状态查询及跳转动作解耦
//   - 定义 Placement、MotionKind、SubTask 与 ChapterDef 描述章节布局与动效类型
//   - 声明 Start、Stop、IsActive、Draw 及基于 kCurrentVersion 的版本记录接口
// ============================================================================
#pragma once

#include <functional>
#include <imgui.h>
#include <string>

// 引导面板控制器，管理分步式交互教程进度、状态采样与 HUD 覆盖层绘制
class OnboardingPanel
{
public:
    static constexpr int kCurrentVersion = 5;

    // ----------------------------------------------------------------------------
    // 公开数据类型与回调接口
    // ----------------------------------------------------------------------------
    // 宿主实时状态快照，供引导流程判断当前子任务是否达成
    struct LiveState
    {
        std::string activeDocPath;
        bool        activeDocDirty = false;
        bool        isSimulating = false;
        bool        optionOpen = false;
        bool        optionOnShortcuts = false;
        bool        shortcutCapturing = false;
        bool        monitorWallOpen = false;
        bool        extDetailOpen = false;
        int         logicNodeCount = 0;
        int         logicLinkCount = 0;
        std::string protocolType;
        bool        inputIsKeyboard = false;
        int         streamPropCount = 0;
        int         videoNodeCount = 0;
        int         enabledPluginCount = 0;
    };

    // 引导流程与宿主窗口、工作区及版本持久化交互的回调集合
    struct Callbacks
    {
        std::function<void(int)> showSidebarView;
        std::function<bool()> openTutorialWorkspace;
        std::function<void()> restoreWorkspace;
        std::function<bool(const char* ext)> openWorkspaceFileByExt;
        std::function<void(int section)> openOptionSection;
        std::function<void()> closeOption;
        std::function<void()> openMonitorWall;
        std::function<void()> stopPreviewIfRunning;
        std::function<LiveState()> queryLiveState;
        std::function<void(int version)> onVersionChanged;
    };

    void SetCallbacks(Callbacks cb) { m_Callbacks = std::move(cb); }
    void SetPersistedVersion(int version) { m_Version = version; }

    // ----------------------------------------------------------------------------
    // 引导生命周期与渲染接口
    // ----------------------------------------------------------------------------
    // 启动引导流程，delayFrames 指定延迟激活的帧数
    void Start(int delayFrames = 0);
    // 停止当前引导流程，completed 表示是否已完成全部引导
    void Stop(bool completed);

    bool IsActive() const { return m_Active || m_PendingStart; }

    // 根据帧间隔 dt 更新引导状态并绘制教程卡片与指示覆盖层
    void Draw(float dt);

private:

    // ----------------------------------------------------------------------------
    // 引导步骤定义与内部枚举
    // ----------------------------------------------------------------------------
    // 引导卡片相对于目标高亮区域的停靠方位枚举
    enum class Placement { Right, Bottom, TopRight };

    // 操作演示动画类型，指示点击、拖拽、右键或按键等交互示范样式
    enum class MotionKind
    {
        FocusObserve,
        ClickSpot,
        HoverThenGear,
        DragNode,
        RightClickLogic,
        RightClickVideo,
        ClickToConnect,
        DragReorder,
        DoubleClickSpot,
        KeyPressPulse
    };

    // 单个子任务配置，定义目标控件定位标识、回退目标与动画提示参数
    struct SubTask
    {
        const char* label;
        const char* targetId;
        const char* fallbackTarget;
        const char* cursorHint;
        MotionKind  motion;
    };

    // 引导章节配置，包含阶段标签、标题、子任务列表及卡片布局方位
    struct ChapterDef
    {
        const char* pillLabel;
        const char* title;
        const char* chips[3];
        int         subCount;
        SubTask     subs[3];
        Placement   placement;
    };

    // ----------------------------------------------------------------------------
    // 内部状态推进与覆盖层绘制
    // ----------------------------------------------------------------------------
    // 根据从 1 开始的步骤索引获取对应静态章节配置
    static const ChapterDef& GetChapter(int step1Based);
    // 切换到目标引导步骤并更新步骤状态
    void EnterStep(int newStep);
    // 结合 dt 与 LiveState 快照检测并推进当前子任务进度
    void UpdateSubTasks(float dt, const LiveState& st);
    // 围绕镂空目标区域绘制 HUD 准星边框与脉冲完成状态
    void DrawHudReticle(ImDrawList* dl, ImVec2 holeMin, ImVec2 holeMax, float alpha, bool pulse, bool done);
    // 在目标区域内绘制指定类型的交互操作演示动画与光标提示
    void DrawMotionDemo(ImDrawList* dl, MotionKind kind, ImVec2 tgtMin, ImVec2 tgtMax,
        const char* cursorHint, float alpha);
    // 在引导卡片与目标区域之间绘制方向指示光束
    void DrawDirectionalBeam(ImDrawList* dl, ImVec2 cardMin, ImVec2 cardMax,
        ImVec2 targetMin, ImVec2 targetMax, float alpha, bool done);
    // 在视口区域内绘制引导欢迎卡片
    void DrawWelcomeCard(ImVec2 vpMin, ImVec2 vpSize, float alpha);
    // 在视口区域内绘制引导完成卡片
    void DrawDoneCard(ImVec2 vpMin, ImVec2 vpSize, float alpha);
    // 持久化当前引导版本号
    void PersistVersion();

    // ----------------------------------------------------------------------------
    // 引导运行时状态与基准快照
    // ----------------------------------------------------------------------------
    Callbacks m_Callbacks;
    int       m_Version = 0;

    bool   m_PendingStart = false;
    int    m_DelayFrames = 0;
    bool   m_Active = false;
    bool   m_Closing = false;
    bool   m_UsedSandbox = false;
    bool   m_StartedSimDuringTour = false;

    int    m_Step = 0;
    float  m_GlobalAlpha = 0.0f;
    float  m_StepTime = 0.0f;
    float  m_SubTime = 0.0f;
    float  m_AnimTime = 0.0f;

    int    m_ActiveSub = 0;
    bool   m_SubDone[3] = { false, false, false };
    // 保存当前步骤初始基准计数与协议类型，用于判定增量变化
    int    m_BaseLogicNodes = 0;
    int    m_BaseLogicLinks = 0;
    int    m_BaseVideoNodes = 0;
    int    m_BaseStreamProps = 0;
    int    m_BaseEnabledPlugins = -1;
    std::string m_BaseProtocolType;
    bool   m_CapturedBase = false;
    float  m_AutoAdvanceTimer = -1.0f;
    bool   m_StepNeedCardPos = true;

    bool   m_HasCurSpot = false;
    ImVec2 m_CurSpotMin{ 0.0f, 0.0f };
    ImVec2 m_CurSpotMax{ 0.0f, 0.0f };
};
