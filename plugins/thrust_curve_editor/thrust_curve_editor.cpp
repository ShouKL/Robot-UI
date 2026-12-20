// ============================================================================
// File   : plugins/thrust_curve_editor/thrust_curve_editor.cpp
// Module : Plugin / Editor
// Brief  : 基于 ImPlot 实现推力-PWM 曲线交互编辑与分段最小二乘拟合插件
// Details:
//   - 定义 Curve、Pt 与 SideFit，以 GoldenMin、MinimiseCoarse 与 Fit 拟合分段曲线
//   - 通过 LoadFromFile、ImportLegacyFile 与 SaveToFile 读写 thrust_curve.yaml
//   - 定义 Handle 与 LeftMode 交互状态，注册 Thrust Curve Editor 窗口及参数校验
// ============================================================================
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <cstdlib>
#include <string>
#include <vector>

#include "rui_plugin.h"
#include "rui_util.h"
#include "../sdk/rui_ui.h"

namespace ui = rui::ui;

namespace {

// ----------------------------------------------------------------------------
// 推力曲线数据结构与全局状态
// ----------------------------------------------------------------------------
// 存储分段线性推力曲线的断点推力、PWM映射值与安全限幅参数
struct Curve
{
    double nt_end = -1.0;
    double nt_mid = -0.5;
    double pt_mid =  0.5;
    double pt_end =  1.0;

    double np_ini =  400.0;
    double np_mid =  300.0;
    double pp_ini =  600.0;
    double pp_mid =  700.0;

    float  pwm_min     = 0.0f;
    float  pwm_max     = 1000.0f;
    float  default_pwm = 500.0f;
};

// 表示单个采样点或拟合控制点的推力与PWM坐标
struct Pt
{
    float x = 0.0f;
    float y = 0.0f;
};

Curve           g_Curve;
std::vector<Pt> g_Raw;
std::vector<Pt> g_Fit;
std::string     g_File;
char            g_Status[256] = {};

double g_XMin = -1.2, g_XMax = 1.2;
double g_YMin = 0.0,  g_YMax = 1000.0;
bool   g_NeedFitView = true;

void BuildFitPoints();
void Fit();
void SetStatus(const char *fmt, ...);
bool SaveToFile();

// ----------------------------------------------------------------------------
// 存储路径与状态辅助工具
// ----------------------------------------------------------------------------
// 递归创建指定UTF-8目录并在失败时静默忽略错误码
void EnsureDir(const std::string &dir)
{
    if (dir.empty())
        return;

    std::error_code ec;
    std::filesystem::create_directories(rui::Utf8Path(dir), ec);
}

// 优先查询插件根目录下的data子目录并在失败时回退至宿主数据目录
std::string StorageDir()
{
    // 传入当前函数地址向PluginRoot反查插件根目录路径
    const std::string root = rui::PluginRoot(reinterpret_cast<const void*>(&StorageDir));
    if (!root.empty())
        return root + "\\data\\";

    const RuiHostApi *api = rui::Host();
    if (!api || !api->data_dir)
        return {};

    std::string dir = api->data_dir();
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/')
        dir += '\\';
    return dir;
}

std::string StorageDirNoSlash()
{
    std::string dir = StorageDir();
    while (!dir.empty() && (dir.back() == '\\' || dir.back() == '/'))
        dir.pop_back();
    return dir;
}

std::string CurveFilePath()
{
    const std::string dir = StorageDir();
    return dir.empty() ? std::string() : dir + "thrust_curve.yaml";
}

void SetStatus(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_Status, sizeof(g_Status), fmt, args);
    va_end(args);
}

void SortRaw()
{
    std::stable_sort(g_Raw.begin(), g_Raw.end(),
                     [](const Pt &a, const Pt &b) { return a.x < b.x; });
}

// 校验并重置异常的PWM上下限及越界的默认中位PWM值
void SanitizeLimits()
{
    if (!(g_Curve.pwm_max > g_Curve.pwm_min))
    {
        g_Curve.pwm_min = 0.0f;
        g_Curve.pwm_max = 1000.0f;
    }
    if (g_Curve.default_pwm < g_Curve.pwm_min || g_Curve.default_pwm > g_Curve.pwm_max)
        g_Curve.default_pwm = 0.5f * (g_Curve.pwm_min + g_Curve.pwm_max);
}

// ----------------------------------------------------------------------------
// 曲线文件读写与旧版迁移
// ----------------------------------------------------------------------------
// 从旧版YAML文件迁移采样点与PWM限幅并要求至少两个有效点
bool ImportLegacyFile(const std::string &path)
{
    // 通过OpenUtf8File以二进制只读方式打开UTF-8路径文件
    FILE *f = rui::OpenUtf8File(path, L"rb");
    if (!f)
        return false;

    g_Raw.clear();
    g_Fit.clear();

    Curve curve = g_Curve;
    float pwmMin = g_Curve.pwm_min, pwmMax = g_Curve.pwm_max, defPwm = g_Curve.default_pwm;
    char  line[4096];

    while (fgets(line, sizeof(line), f))
    {
        const std::string s = rui::Trim(line);
        if (s.empty() || s[0] == '#')
            continue;

        if (s[0] == '-')
        {
            double x = 0.0, y = 0.0;
            if (sscanf_s(s.c_str(), "- [%lf, %lf]", &x, &y) == 2)
                g_Raw.push_back({ (float)x, (float)y });
            continue;
        }

        const size_t colon = s.find(':');
        if (colon == std::string::npos)
            continue;

        const std::string key = rui::Trim(s.substr(0, colon));
        const std::string val = rui::Trim(s.substr(colon + 1));

        if (key == "pwm_min")          pwmMin = (float)atof(val.c_str());
        else if (key == "pwm_max")     pwmMax = (float)atof(val.c_str());
        else if (key == "default_pwm") defPwm = (float)atof(val.c_str());
    }
    fclose(f);

    // 采样点不足两个时放弃迁移并保留原有曲线参数
    if (g_Raw.size() < 2)
        return false;

    g_Curve = curve;
    g_Curve.pwm_min = pwmMin;
    g_Curve.pwm_max = pwmMax;
    g_Curve.default_pwm = defPwm;

    SetStatus("migrated curve from %s", path.c_str());
    return true;
}
// 加载当前曲线YAML配置并在文件缺失时尝试迁移旧数据与重拟合
void LoadFromFile()
{
    g_Raw.clear();
    g_Fit.clear();
    g_NeedFitView = true;

    g_File = CurveFilePath();
    if (g_File.empty())
    {
        SetStatus("no storage path available");
        return;
    }

    FILE *f = rui::OpenUtf8File(g_File, L"rb");
    if (!f)
    {
        // 主配置文件不存在时回退读取宿主目录中的旧版配置并自动转存
        const RuiHostApi *host = rui::Host();
        if (host && host->data_dir && ImportLegacyFile(std::string(host->data_dir()) + "\\thrust_curve.yaml"))
        {
            SortRaw();
            Fit();
            SaveToFile();
            return;
        }

        SanitizeLimits();
        SetStatus("no curve file yet — double-click the plot to add points");
        BuildFitPoints();
        return;
    }

    char line[4096];
    int  loaded = 0;
    while (fgets(line, sizeof(line), f))
    {
        const std::string s = rui::Trim(line);
        if (s.empty() || s[0] == '#')
            continue;

        if (s[0] == '-')
        {
            const char *p = s.c_str();
            while (*p && *p != '[') ++p;
            double t = 0.0, pw = 0.0;
            if (*p && sscanf_s(p, "[%lf,%lf]", &t, &pw) == 2)
                g_Raw.push_back({ (float)t, (float)pw });
            continue;
        }

        const size_t colon = s.find(':');
        if (colon == std::string::npos)
            continue;

        const std::string key = rui::Trim(s.substr(0, colon));
        const std::string val = rui::Trim(s.substr(colon + 1));

        if      (key == "pwm_min")     { g_Curve.pwm_min     = (float)atof(val.c_str()); ++loaded; }
        else if (key == "pwm_max")     { g_Curve.pwm_max     = (float)atof(val.c_str()); ++loaded; }
        else if (key == "default_pwm") { g_Curve.default_pwm = (float)atof(val.c_str()); ++loaded; }
        else if (key == "np_ini")      { g_Curve.np_ini = atof(val.c_str()); ++loaded; }
        else if (key == "np_mid")      { g_Curve.np_mid = atof(val.c_str()); ++loaded; }
        else if (key == "pp_ini")      { g_Curve.pp_ini = atof(val.c_str()); ++loaded; }
        else if (key == "pp_mid")      { g_Curve.pp_mid = atof(val.c_str()); ++loaded; }
        else if (key == "nt_end")      { g_Curve.nt_end = atof(val.c_str()); ++loaded; }
        else if (key == "nt_mid")      { g_Curve.nt_mid = atof(val.c_str()); ++loaded; }
        else if (key == "pt_mid")      { g_Curve.pt_mid = atof(val.c_str()); ++loaded; }
        else if (key == "pt_end")      { g_Curve.pt_end = atof(val.c_str()); ++loaded; }
    }
    fclose(f);

    SortRaw();
    BuildFitPoints();
    SanitizeLimits();
    // 仅当原始采样点不少于两个时才触发曲线拟合否则保留已加载参数
    if (g_Raw.size() >= 2)
        Fit();

    SetStatus("loaded %d keys, %d points", loaded, (int)g_Raw.size());
}

// 将当前曲线参数与原始采样点以YAML格式持久化至存储文件
bool SaveToFile()
{
    if (g_File.empty())
        g_File = CurveFilePath();
    if (g_File.empty())
    {
        SetStatus("save failed: no storage path");
        return false;
    }

    EnsureDir(StorageDirNoSlash());

    FILE *f = rui::OpenUtf8File(g_File, L"wb");
    if (!f)
    {
        SetStatus("save failed: cannot open file");
        return false;
    }

    fprintf(f, "# thrust curve — written by Thrust Curve Editor plugin\n");
    fprintf(f, "pwm_min: %.3f\n",     g_Curve.pwm_min);
    fprintf(f, "pwm_max: %.3f\n",     g_Curve.pwm_max);
    fprintf(f, "default_pwm: %.3f\n", g_Curve.default_pwm);
    fprintf(f, "nt_end: %.6f\n",      g_Curve.nt_end);
    fprintf(f, "nt_mid: %.6f\n",      g_Curve.nt_mid);
    fprintf(f, "pt_mid: %.6f\n",      g_Curve.pt_mid);
    fprintf(f, "pt_end: %.6f\n",      g_Curve.pt_end);
    fprintf(f, "np_ini: %.6f\n",      g_Curve.np_ini);
    fprintf(f, "np_mid: %.6f\n",      g_Curve.np_mid);
    fprintf(f, "pp_ini: %.6f\n",      g_Curve.pp_ini);
    fprintf(f, "pp_mid: %.6f\n",      g_Curve.pp_mid);

    fprintf(f, "raw_points:\n");
    for (const auto &pt : g_Raw)
        fprintf(f, "  - [%.6f, %.3f]\n", pt.x, pt.y);

    fclose(f);

    SetStatus("saved %d points", (int)g_Raw.size());
    return true;
}

// ----------------------------------------------------------------------------
// 分段曲线生成与数值优化拟合
// ----------------------------------------------------------------------------
// 依据当前Curve参数生成六点分段折线顶点并按推力和PWM排序
void BuildFitPoints()
{
    g_Fit.clear();

    const double ne = g_Curve.nt_end, nm = g_Curve.nt_mid;
    const double pm = g_Curve.pt_mid, pe = g_Curve.pt_end;

    // 四个推力断点绝对值之和过小时视为无效曲线并清空拟合点
    if (std::fabs(ne) + std::fabs(nm) + std::fabs(pm) + std::fabs(pe) < 0.001)
        return;

    g_Fit.push_back({ (float)ne, g_Curve.pwm_min });
    g_Fit.push_back({ (float)nm, (float)g_Curve.np_mid });
    // 在零推力处同时插入正负起始PWM点以表达死区阶跃跳变
    g_Fit.push_back({ 0.0f,      (float)g_Curve.np_ini });
    g_Fit.push_back({ 0.0f,      (float)g_Curve.pp_ini });
    g_Fit.push_back({ (float)pm, (float)g_Curve.pp_mid });
    g_Fit.push_back({ (float)pe, g_Curve.pwm_max });

    std::sort(g_Fit.begin(), g_Fit.end(), [](const Pt &a, const Pt &b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    });
}

// 使用黄金分割法在单峰区间内迭代求取一维函数的最小值点
template <class F>
double GoldenMin(F f, double lo, double hi, int iters)
{
    const double g = 0.6180339887498949;
    double a = lo, b = hi;
    double c = b - g * (b - a), d = a + g * (b - a);
    double fc = f(c), fd = f(d);

    for (int i = 0; i < iters; ++i)
    {
        if (fc < fd) { b = d; d = c; fd = fc; c = b - g * (b - a); fc = f(c); }
        else         { a = c; c = d; fc = fd; d = a + g * (b - a); fd = f(d); }
    }
    return 0.5 * (a + b);
}

// 先等距粗采样定位极小值邻域再调用GoldenMin局部精搜
template <class F>
double MinimiseCoarse(F f, double lo, double hi, int samples)
{
    if (!(hi > lo))
        return lo;

    const int n = std::max(3, samples);
    const double step = (hi - lo) / (n - 1);

    double best = lo, bestV = f(lo);
    for (int i = 1; i < n; ++i)
    {
        const double x = lo + step * i;
        const double v = f(x);
        if (v < bestV) { bestV = v; best = x; }
    }

    const double a = std::max(lo, best - step);
    const double b = std::min(hi, best + step);
    return GoldenMin(f, a, b, 24);
}
// 保存单侧推力曲线的端点、拐点、拐点PWM及残差平方和
struct SideFit
{
    double end = 0.0;
    double mid = 0.0;
    double val = 0.0;
    double sse = 1e300;
};

// 将指定符号侧采样点映射至正半轴并拟合两段线性曲线参数
SideFit FitSide(const std::vector<Pt> &raw, int sign, double edgeVal, double iniVal)
{
    SideFit r;

    std::vector<Pt> pts;
    for (const auto &p : raw)
    {
        // 通过sign将负侧或正侧坐标统一折算到非负区间u以便复用拟合逻辑
        const double u = sign * (double)p.x;
        if (u >= -1e-6)
            pts.push_back({ (float)u, p.y });
    }

    const double lo = std::min(edgeVal, iniVal);
    const double hi = std::max(edgeVal, iniVal);

    // 单侧有效点不足两个时直接构造默认端点与拐点并返回零残差
    if (pts.size() < 2)
    {
        double umax = 0.5;
        for (const auto &p : pts) umax = std::max(umax, (double)p.x);

        r.end = umax + 0.1;
        r.mid = std::max(0.05, umax * 0.5);
        r.val = pts.empty() ? iniVal : std::clamp((double)pts[0].y, lo, hi);
        r.sse = 0.0;
        return r;
    }

    double umax = 0.0;
    for (const auto &p : pts) umax = std::max(umax, (double)p.x);
    const double span = std::max(umax, 0.5);

    const double endLo = std::max(umax, 0.02);
    const double endHi = endLo + std::max(0.25 * span, 0.05);
    const double midLo = 0.005;

    auto clampMid = [](double e, double m) -> double {
        double mm = std::min(m, e - 0.02);
        if (mm <= 1e-4)
            mm = std::max(0.005, e * 0.5);
        return std::clamp(mm, 0.005, std::max(0.005, e - 0.005));
    };

    // 固定e与m后通过线性最小二乘法求解并限幅最优拐点PWM
    auto solveVal = [&](double e, double m, double &valOut) -> double {
        const double mm = clampMid(e, m);

        double num = 0.0, den = 0.0;
        for (const auto &p : pts)
        {
            const double u = p.x, y = p.y;
            double c = 0.0, d = 0.0;
            if (u <= mm)
            {
                const double a = u / mm;
                c = iniVal * (1.0 - a);
                d = a;
            }
            else
            {
                const double b = (u - mm) / (e - mm);
                c = edgeVal * b;
                d = 1.0 - b;
            }
            num += d * (y - c);
            den += d * d;
        }

        valOut = (den > 1e-12) ? (num / den) : iniVal;
        valOut = std::clamp(valOut, lo, hi);

        double sse = 0.0;
        for (const auto &p : pts)
        {
            const double u = p.x;
            const double pred = (u <= mm)
                ? iniVal + (u / mm) * (valOut - iniVal)
                : valOut + (u - mm) / (e - mm) * (edgeVal - valOut);
            const double d = pred - p.y;
            sse += d * d;
        }
        return sse;
    };

    // 外层优化拐点m内层联动优化端点e形成嵌套一维极小化搜索
    auto sseOfMid = [&](double m) -> double {
        double v = 0.0;
        auto sseOfEnd = [&](double e) { return solveVal(e, m, v); };
        const double e = MinimiseCoarse(sseOfEnd, endLo, endHi, 16);
        return solveVal(e, m, v);
    };

    const double mBest = MinimiseCoarse(sseOfMid, midLo, endHi, 24);
    double vBest = 0.0;
    auto sseOfEnd = [&](double e) { return solveVal(e, mBest, vBest); };
    const double eBest = MinimiseCoarse(sseOfEnd, endLo, endHi, 16);
    const double sseBest = solveVal(eBest, mBest, vBest);

    r.end = eBest;
    r.mid = clampMid(eBest, mBest);
    r.val = vBest;
    r.sse = sseBest;
    return r;
}

// 按零推力及中位PWM划分正负两侧采样点并准备死区拟合初始参数
void Fit()
{
    if (g_Raw.size() < 2)
        return;

    SanitizeLimits();
    SortRaw();

    const double mid = g_Curve.default_pwm;
    const double pmin = g_Curve.pwm_min;
    const double pmax = g_Curve.pwm_max;

    std::vector<Pt> neg, pos;
    for (const auto &pt : g_Raw)
    {
        // 零推力附近的点依据y与default_pwm的大小关系归入负侧或正侧
        if (std::fabs((double)pt.x) < 1e-6)
        {
            if ((double)pt.y <= mid) neg.push_back(pt);
            else                     pos.push_back(pt);
        }
        else if (pt.x < 0.0f) neg.push_back(pt);
        else                  pos.push_back(pt);
    }

    const double eps = 0.02;

    double np_ini = mid - 10.0;
    double pp_ini = mid + 10.0;

    bool hasNegNear = false, hasPosNear = false;
    for (const auto &pt : g_Raw)
    {
        const double x = pt.x, y = pt.y;

        if (x >= -eps && x <= eps)
        {
            if (y < mid) { np_ini = hasNegNear ? std::max(np_ini, y) : y; hasNegNear = true; }
            if (y > mid) { pp_ini = hasPosNear ? std::min(pp_ini, y) : y; hasPosNear = true; }
        }
    }

    // 零点附近无采样点时，回退选取正负两侧最接近零点的样本作为初值
    if (!hasNegNear || !hasPosNear)
    {
        double bestNeg = 1e30, bestPos = 1e30;
        double yNeg = np_ini, yPos = pp_ini;

        for (const auto &pt : g_Raw)
        {
            const double x = pt.x, y = pt.y;

            if (!hasNegNear && x <= 0.0 && -x < bestNeg)
            { bestNeg = -x; yNeg = y; }

            if (!hasPosNear && x >= 0.0 && x < bestPos)
            { bestPos = x; yPos = y; }
        }

        if (!hasNegNear && bestNeg < 1e29) np_ini = yNeg;
        if (!hasPosNear && bestPos < 1e29) pp_ini = yPos;
    }

    // 将正负死区初始阈值限制在 mid 两侧安全区间内，防止区间交叉
    const double negHi = std::max(pmin, mid - 1.0);
    const double posLo = std::min(pmax, mid + 1.0);
    np_ini = std::clamp(np_ini, pmin, negHi);
    pp_ini = std::clamp(pp_ini, posLo, pmax);

    // 对正负半轴分别执行单侧拟合，负半轴时间参数需取反还原符号
    const SideFit nf = FitSide(neg, -1, pmin, np_ini);
    const SideFit pf = FitSide(pos, +1, pmax, pp_ini);

    if (rui::HasEnv("ROBOTUI_FIT_DEBUG"))
        RUI_LOG_INFO("fit: np_ini=%.1f np_mid=%.1f nt_mid=%.3f | pp_ini=%.1f pp_mid=%.1f pt_mid=%.3f | sse=%.1f",
                     np_ini, nf.val, -nf.mid, pp_ini, pf.val, pf.mid, nf.sse + pf.sse);

    g_Curve.np_ini = (float)np_ini;
    g_Curve.pp_ini = (float)pp_ini;

    g_Curve.nt_end = -nf.end;
    g_Curve.nt_mid = -nf.mid;
    g_Curve.np_mid = (float)nf.val;

    g_Curve.pt_end = pf.end;
    g_Curve.pt_mid = pf.mid;
    g_Curve.pp_mid = (float)pf.val;

    BuildFitPoints();
}

// 依据采样点与曲线边界自动计算留白并重置绘图区视野范围
void AutoFitView()
{
    if (g_Raw.empty())
    {
        g_XMin = -1.2; g_XMax = 1.2;
        g_YMin = g_Curve.pwm_min - 50.0;
        g_YMax = g_Curve.pwm_max + 50.0;
        return;
    }

    double xmin = g_Raw[0].x, xmax = g_Raw[0].x;
    double ymin = g_Raw[0].y, ymax = g_Raw[0].y;

    for (const auto &pt : g_Raw)
    {
        xmin = std::min(xmin, (double)pt.x); xmax = std::max(xmax, (double)pt.x);
        ymin = std::min(ymin, (double)pt.y); ymax = std::max(ymax, (double)pt.y);
    }

    xmin = std::min(xmin, (double)g_Curve.nt_end);
    xmax = std::max(xmax, (double)g_Curve.pt_end);
    ymin = std::min(ymin, (double)g_Curve.pwm_min);
    ymax = std::max(ymax, (double)g_Curve.pwm_max);

    const double padX = std::max((xmax - xmin) * 0.08, 0.05);
    const double padY = std::max((ymax - ymin) * 0.08, 20.0);

    g_XMin = xmin - padX; g_XMax = xmax + padX;
    g_YMin = ymin - padY; g_YMax = ymax + padY;
}

// ----------------------------------------------------------------------------
// 交互状态与编辑句柄定义
// ----------------------------------------------------------------------------
// 定义推力曲线图上可被选中或拖拽的交互句柄类型
enum class Handle { None, Point, Min, Max, Def };
// 定义鼠标左键在绘图区按下后的当前交互模式
enum class LeftMode { None, DragPoint, DragHandle, Pan };

LeftMode g_LeftMode  = LeftMode::None;
Handle   g_HoverH    = Handle::None;
Handle   g_SelectedH = Handle::None;
int      g_SelIndex  = -1;
bool     g_Dragging  = false;
bool     g_PanMoved  = false;

bool   g_EditOpen = false;
bool   g_OpenEditorNext = false;
bool   g_FocusEdit      = false;
bool   g_FocusSecond    = false;
bool   g_PendingCommit  = false;
ImVec2 g_EditPos;
double g_EditT = 0.0;
double g_EditP = 0.0;

constexpr float kHandleSize = 13.0f;

void RequestFitAndSave();
void RefitOnly();
void PushUndo();
void UndoLast();

// ----------------------------------------------------------------------------
// 绘图坐标换算与点位编辑
// ----------------------------------------------------------------------------
// 计算当前坐标窗口对应的屏幕像素矩形并校验最小有效尺寸
bool PlotRect(ImVec2 &outMin, ImVec2 &outMax)
{
    const ImVec2 bl = ImPlot::PlotToPixels(g_XMin, g_YMin);
    const ImVec2 tr = ImPlot::PlotToPixels(g_XMax, g_YMax);
    outMin = ImVec2(std::min(bl.x, tr.x), std::min(bl.y, tr.y));
    outMax = ImVec2(std::max(bl.x, tr.x), std::max(bl.y, tr.y));
    return (outMax.x - outMin.x) > 8.0f && (outMax.y - outMin.y) > 8.0f;
}

// 计算最小、最大或默认 PWM 水平线右侧手柄的像素坐标
ImVec2 HandlePos(Handle h, const ImVec2 &rectMax)
{
    const float x = rectMax.x - kHandleSize - 4.0f;
    double y = 0.0;

    if (h == Handle::Min)      y = g_Curve.pwm_min;
    else if (h == Handle::Max) y = g_Curve.pwm_max;
    else                        y = g_Curve.default_pwm;

    const ImVec2 p = ImPlot::PlotToPixels((double)g_XMax, y);
    return ImVec2(x, p.y);
}

// 在 8 像素半径内检索距离鼠标光标最近的原始采样点索引
int PickPoint(const ImVec2 &mouse)
{
    int   best = -1;
    float bestDist = 8.0f;

    for (int i = 0; i < (int)g_Raw.size(); ++i)
    {
        const ImVec2 p = ImPlot::PlotToPixels((double)g_Raw[(size_t)i].x,
                                              (double)g_Raw[(size_t)i].y);
        const float dx = p.x - mouse.x;
        const float dy = p.y - mouse.y;
        const float d  = std::sqrt(dx * dx + dy * dy);
        if (d < bestDist)
        {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

// 计算数值编辑弹窗的锚点位置并约束在绘图区边界以内
ImVec2 AnchorFor(Handle h, int index, const ImVec2 &rectMin, const ImVec2 &rectMax)
{
    ImVec2 p;
    if (h == Handle::Point && index >= 0 && index < (int)g_Raw.size())
        p = ImPlot::PlotToPixels((double)g_Raw[(size_t)index].x,
                                 (double)g_Raw[(size_t)index].y);
    else
        p = HandlePos(h, rectMax);

    const float w = 190.0f;
    ImVec2 a(p.x + 18.0f, p.y - 14.0f);

    if (h != Handle::Point)
        a.x = p.x - w - 30.0f;

    const float minX = rectMin.x + 4.0f;
    const float maxX = std::max(minX, rectMax.x - w);
    const float minY = rectMin.y + 4.0f;
    const float maxY = std::max(minY, rectMax.y - 46.0f);
    a.x = std::clamp(a.x, minX, maxX);
    a.y = std::clamp(a.y, minY, maxY);
    return a;
}

// 按鼠标像素位移与绘图区尺寸的比例平移当前坐标视野
void PanBy(const ImVec2 &delta, const ImVec2 &size)
{
    if (size.x < 1.0f || size.y < 1.0f)
        return;

    const double dx = (g_XMax - g_XMin) * delta.x / size.x;
    const double dy = (g_YMax - g_YMin) * delta.y / size.y;

    // 屏幕像素 Y 轴向下而绘图坐标向上，故 Y 轴偏移需反向叠加
    g_XMin -= dx; g_XMax -= dx;
    g_YMin += dy; g_YMax += dy;
}

// 选中目标句柄并初始化数值编辑弹窗的位置与待编辑字段
void PrepareEditor(Handle h, int index, const ImVec2 &mouse)
{
    g_SelectedH = h;
    g_SelIndex  = index;
    g_EditOpen  = true;
    g_EditPos   = mouse;

    if (h == Handle::Point && index >= 0 && index < (int)g_Raw.size())
    {
        g_EditT = g_Raw[(size_t)index].x;
        g_EditP = g_Raw[(size_t)index].y;
    }
    else if (h == Handle::Min)  { g_EditT = 0.0; g_EditP = g_Curve.pwm_min; }
    else if (h == Handle::Max)  { g_EditT = 0.0; g_EditP = g_Curve.pwm_max; }
    else if (h == Handle::Def)  { g_EditT = 0.0; g_EditP = g_Curve.default_pwm; }
}

// 记录撤销快照并将弹窗编辑值限幅应用到点位或 PWM 参数
void ApplyEdit()
{
    PushUndo();

    if (g_SelectedH == Handle::Point && g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
    {
        g_Raw[(size_t)g_SelIndex].x = (float)std::clamp(g_EditT, -20.0, 20.0);
        g_Raw[(size_t)g_SelIndex].y = (float)std::clamp(g_EditP, 0.0, 3000.0);

        const float nx = g_Raw[(size_t)g_SelIndex].x;
        const float ny = g_Raw[(size_t)g_SelIndex].y;

        // 重排采样点后原索引失效，需按坐标重新匹配选中点索引
        SortRaw();

        for (int i = 0; i < (int)g_Raw.size(); ++i)
            if (g_Raw[(size_t)i].x == nx && g_Raw[(size_t)i].y == ny)
            {
                g_SelIndex = i;
                break;
            }

        g_EditT = nx;
        g_EditP = ny;
    }
    else if (g_SelectedH == Handle::Min)
    {
        g_Curve.pwm_min = (float)std::clamp(g_EditP, 0.0, 3000.0);
        // 调整上下限时强制维持 pwm_max 严格大于 pwm_min 的约束
        if (g_Curve.pwm_max <= g_Curve.pwm_min) g_Curve.pwm_max = g_Curve.pwm_min + 1.0f;
    }
    else if (g_SelectedH == Handle::Max)
    {
        g_Curve.pwm_max = (float)std::clamp(g_EditP, 0.0, 3000.0);
        if (g_Curve.pwm_max <= g_Curve.pwm_min) g_Curve.pwm_min = g_Curve.pwm_max - 1.0f;
    }
    else if (g_SelectedH == Handle::Def)
    {
        g_Curve.default_pwm = (float)std::clamp(g_EditP, 0.0, 3000.0);
    }

    RequestFitAndSave();
}

// 采样点不少于两个时重算拟合参数并重建拟合曲线点集
void RefitOnly()
{
    if (g_Raw.size() >= 2)
        Fit();

    BuildFitPoints();
}

// 执行曲线重拟合、更新显示点集并将曲线配置保存至文件
void RequestFitAndSave()
{
    if (g_Raw.size() >= 2)
        Fit();

    BuildFitPoints();
    SaveToFile();
}

// ----------------------------------------------------------------------------
// 撤销栈与拟合持久化
// ----------------------------------------------------------------------------
// 封装原始采样点与曲线参数的完整状态快照以支持撤销
struct Snapshot
{
    std::vector<Pt> raw;
    Curve           curve;
};

std::vector<Snapshot> g_Undo;

// 保存当前编辑快照到撤销栈并限制历史记录上限为 64 步
void PushUndo()
{
    g_Undo.push_back({ g_Raw, g_Curve });
    if (g_Undo.size() > 64)
        g_Undo.erase(g_Undo.begin());
}

// 弹出最近快照恢复编辑状态、清除选中并触发拟合保存
void UndoLast()
{
    if (g_Undo.empty())
        return;

    g_Raw   = g_Undo.back().raw;
    g_Curve = g_Undo.back().curve;
    g_Undo.pop_back();

    g_SelectedH = Handle::None;
    g_SelIndex  = -1;
    RequestFitAndSave();
}

// ----------------------------------------------------------------------------
// 绘图区鼠标与键盘输入处理
// ----------------------------------------------------------------------------
// 处理绘图区的撤销删除微调快捷键、滚轮缩放及左键拖拽平移
void HandlePlotInput()
{
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 delta = ImGui::GetIO().MouseDelta;

    if (ImGui::IsKeyPressed(ImGuiKey_Z) &&
        (ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper))
        UndoLast();

    ImVec2 rectMin, rectMax;
    const bool hasRect = PlotRect(rectMin, rectMax);
    const bool inside  = hasRect &&
                         mouse.x >= rectMin.x && mouse.x <= rectMax.x &&
                         mouse.y >= rectMin.y && mouse.y <= rectMax.y;

    if (!inside)
    {
        g_HoverH = Handle::None;
        // 鼠标移出绘图区且左键已松开时提交未完成的拖拽并复位模式
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (g_Dragging) { RequestFitAndSave(); }
            g_Dragging = false;
            g_LeftMode = LeftMode::None;
        }
        return;
    }

    // 数值编辑弹窗打开时需屏蔽滚轮缩放与画布点击以防误操作
    const bool popupOpen = ImGui::IsPopupOpen("##edit");

    const int    hoverIdx = PickPoint(mouse);
    Handle       hovered  = Handle::None;

    if (hoverIdx >= 0)
    {
        hovered = Handle::Point;
    }
    else
    {
        const Handle marks[3] = { Handle::Min, Handle::Max, Handle::Def };
        for (Handle h : marks)
        {
            const ImVec2 hp = HandlePos(h, rectMax);
            if (std::fabs(mouse.x - hp.x) <= kHandleSize * 0.75f &&
                std::fabs(mouse.y - hp.y) <= kHandleSize * 0.75f)
            {
                hovered = h;
                break;
            }
        }
    }

    g_HoverH = hovered;

    const ImVec2 plotSize(rectMax.x - rectMin.x, rectMax.y - rectMin.y);

    if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
        PanBy(delta, plotSize);

    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0.0f && !popupOpen)
    {
        // 以鼠标所在绘图坐标为不动点对四条视野边界进行等比缩放
        const ImPlotPoint m = ImPlot::PixelsToPlot(mouse);
        const double k = (wheel > 0.0f) ? 0.85 : 1.0 / 0.85;

        g_XMin = m.x + (g_XMin - m.x) * k;
        g_XMax = m.x + (g_XMax - m.x) * k;
        g_YMin = m.y + (g_YMin - m.y) * k;
        g_YMax = m.y + (g_YMax - m.y) * k;
    }

    if (g_SelectedH == Handle::Point && g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
    {
        const float kx = ImGui::GetIO().KeyShift ? 0.10f : 0.01f;
        const float ky = ImGui::GetIO().KeyShift ? 10.0f : 1.0f;
        float dx = 0.0f, dy = 0.0f;

        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))  dx = -kx;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) dx =  kx;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))  dy = -ky;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))    dy =  ky;

        if (dx != 0.0f || dy != 0.0f)
        {
            PushUndo();
            Pt &pt = g_Raw[(size_t)g_SelIndex];
            pt.x = std::clamp(pt.x + dx, -20.0f, 20.0f);
            pt.y = std::clamp(pt.y + dy, 0.0f, 3000.0f);
            const float nx = pt.x;
            const float ny = pt.y;
            // 微调排序后重寻选中点索引并设置延迟提交，避免连续按键频繁写盘
            SortRaw();
            for (int i = 0; i < (int)g_Raw.size(); ++i)
                if (g_Raw[(size_t)i].x == nx && g_Raw[(size_t)i].y == ny)
                {
                    g_SelIndex = i;
                    break;
                }
            RefitOnly();
            g_PendingCommit = true;
        }
    }

    if (ImGui::IsKeyPressed(ImGuiKey_Delete) &&
        g_SelectedH == Handle::Point && g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
    {
        PushUndo();
        g_Raw.erase(g_Raw.begin() + g_SelIndex);
        g_SelectedH = Handle::None;
        g_SelIndex  = -1;
        RefitOnly();
        g_PendingCommit = true;
    }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !popupOpen)
    {
        g_PanMoved  = false;
        g_Dragging  = false;

        if (hovered == Handle::Point)
        {
            g_SelectedH = Handle::Point;
            g_SelIndex  = hoverIdx;
            g_LeftMode  = LeftMode::DragPoint;
        }
        else if (hovered != Handle::None)
        {
            g_SelectedH = hovered;
            g_LeftMode  = LeftMode::DragHandle;
        }
        else
        {
            g_LeftMode = LeftMode::Pan;
        }
    }

    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        const ImPlotPoint m = ImPlot::PixelsToPlot(mouse);

        if (g_LeftMode == LeftMode::DragPoint && g_SelIndex >= 0 &&
            g_SelIndex < (int)g_Raw.size())
        {
            // 超过 2 像素拖拽阈值才压入撤销快照，防止普通点击污染撤销栈
            if (!g_Dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f))
            {
                PushUndo();
                g_Dragging = true;
            }

            if (g_Dragging)
            {
                g_Raw[(size_t)g_SelIndex].x = (float)std::clamp(m.x, -20.0, 20.0);
                g_Raw[(size_t)g_SelIndex].y = (float)std::clamp(m.y, 0.0, 3000.0);
            }
        }
        else if (g_LeftMode == LeftMode::DragHandle)
        {
            if (!g_Dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f))
            {
                PushUndo();
                g_Dragging = true;
            }

            if (g_Dragging)
            {
                const float v = (float)std::clamp(m.y, 0.0, 3000.0);
                if (g_SelectedH == Handle::Min)      g_Curve.pwm_min = v;
                else if (g_SelectedH == Handle::Max) g_Curve.pwm_max = v;
                else if (g_SelectedH == Handle::Def) g_Curve.default_pwm = v;
            }
        }
        else if (g_LeftMode == LeftMode::Pan && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
        {
            PanBy(delta, plotSize);
            g_PanMoved = true;
        }
    }

    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (g_Dragging)
        {
            const bool trackPoint = (g_SelectedH == Handle::Point &&
                                     g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size());
            const float nx = trackPoint ? g_Raw[(size_t)g_SelIndex].x : 0.0f;
            const float ny = trackPoint ? g_Raw[(size_t)g_SelIndex].y : 0.0f;
            // 松开左键后重算拟合与选中点索引，并标记待提交状态延后保存
            RefitOnly();
            if (trackPoint)
            {
                for (int i = 0; i < (int)g_Raw.size(); ++i)
                    if (g_Raw[(size_t)i].x == nx && g_Raw[(size_t)i].y == ny)
                    {
                        g_SelIndex = i;
                        break;
                    }
            }
            g_PendingCommit = true;
        }
        else if (g_LeftMode == LeftMode::Pan && !g_PanMoved)
        {
            g_SelectedH = Handle::None;
            g_SelIndex  = -1;
        }

        g_Dragging = false;
        g_LeftMode = LeftMode::None;
    }

    if (!popupOpen && hovered == Handle::Point &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        PushUndo();
        g_Raw.erase(g_Raw.begin() + hoverIdx);
        g_SelectedH = Handle::None;
        g_SelIndex  = -1;
        RefitOnly();
        g_PendingCommit = true;
    }

    if (!popupOpen && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        int editIdx = -1;

        if (hovered == Handle::Point)
        {
            editIdx = hoverIdx;
        }
        else if (hovered == Handle::None)
        {
            const ImPlotPoint m = ImPlot::PixelsToPlot(mouse);
            const float nx = (float)std::clamp(m.x, -20.0, 20.0);
            const float ny = (float)std::clamp(m.y, 0.0, 3000.0);
            PushUndo();
            g_Raw.push_back({ nx, ny });
            SortRaw();

            // SortRaw 重排后点索引会变化，按坐标回查新插入点以绑定弹窗编辑
            for (int i = 0; i < (int)g_Raw.size(); ++i)
                if (g_Raw[(size_t)i].x == nx && g_Raw[(size_t)i].y == ny) { editIdx = i; break; }
        }

        if (editIdx >= 0)
        {
            g_SelectedH = Handle::Point;
            g_SelIndex  = editIdx;
            g_EditPos   = AnchorFor(Handle::Point, editIdx, rectMin, rectMax);
            PrepareEditor(Handle::Point, editIdx, g_EditPos);
            g_OpenEditorNext = true;
            g_FocusEdit      = true;
        }
        else if (hovered != Handle::None)
        {
            g_EditPos = AnchorFor(hovered, -1, rectMin, rectMax);
            PrepareEditor(hovered, -1, g_EditPos);
            g_OpenEditorNext = true;
            g_FocusEdit      = true;
        }
    }
}

// ----------------------------------------------------------------------------
// 曲线绘图与交互渲染
// ----------------------------------------------------------------------------
// 绑定宿主 ImPlot 上下文并绘制推力曲线、控制柄、状态提示及坐标弹窗
void DrawPlot()
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->implot_context)
    {
        ImGui::TextDisabled("ImPlot context unavailable (host ABI mismatch?)");
        return;
    }

    // 绑定宿主 ImPlot 上下文并缓存默认样式，退出前还原以避免样式污染宿主
    ImPlot::SetCurrentContext((ImPlotContext *)api->implot_context);

    static ImPlotStyle s_HostStyle;
    static bool        s_HostCaptured = false;
    if (!s_HostCaptured)
    {
        s_HostStyle    = ImPlot::GetStyle();
        s_HostCaptured = true;
    }
    ImPlot::GetStyle() = s_HostStyle;

    {
        ImPlotStyle &st = ImPlot::GetStyle();
        st.LineWeight     = 2.0f;
        st.MarkerSize     = 5.0f;
        st.PlotBorderSize = 1.0f;

        const ImVec4 border = ui::Color::BorderV4();
        st.Colors[ImPlotCol_FrameBg]    = ui::Color::ChildBgV4();
        st.Colors[ImPlotCol_PlotBg]     = ui::Color::WindowBgV4();
        st.Colors[ImPlotCol_PlotBorder] = border;
        st.Colors[ImPlotCol_AxisGrid]   = ImVec4(border.x, border.y, border.z, 0.55f);
        st.Colors[ImPlotCol_AxisTick]   = ui::Color::TextMutedV4();
        st.Colors[ImPlotCol_AxisText]   = ui::Color::TextMutedV4();
        st.Colors[ImPlotCol_InlayText]  = ui::Color::TextV4();
    }

    if (g_NeedFitView)
    {
        AutoFitView();
        g_NeedFitView = false;
    }

    const ImPlotFlags flags = ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect |
                              ImPlotFlags_NoMouseText;

    if (!ImPlot::BeginPlot("##curve", ImVec2(-1.0f, -1.0f), flags))
    {
        ImPlot::GetStyle() = s_HostStyle;
        return;
    }

    ImPlot::SetupAxes("Thrust (norm.)", "PWM", ImPlotAxisFlags_Lock, ImPlotAxisFlags_Lock);
    ImPlot::SetupAxesLimits(g_XMin, g_XMax, g_YMin, g_YMax, ImPlotCond_Always);

    if (g_Fit.size() >= 2)
    {
        // 复用静态缓冲区转换拟合点集，避免每帧渲染重复触发堆内存分配
        static std::vector<float> fx, fy;
        fx.clear(); fy.clear();
        for (const auto &pt : g_Fit) { fx.push_back(pt.x); fy.push_back(pt.y); }

        ImPlot::SetNextLineStyle(ImVec4(1.00f, 0.55f, 0.10f, 1.0f), 2.5f);
        ImPlot::PlotLine("fit", fx.data(), fy.data(), (int)fx.size());
    }

    if (!g_Raw.empty())
    {
        static std::vector<float> rx, ry;
        rx.clear(); ry.clear();
        for (const auto &pt : g_Raw) { rx.push_back(pt.x); ry.push_back(pt.y); }

        ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 4.5f,
                                   ImVec4(0.47f, 0.78f, 1.0f, 1.0f));
        ImPlot::PlotScatter("raw", rx.data(), ry.data(), (int)rx.size());
    }

    ImVec2 rectMin, rectMax;
    const bool hasRect = PlotRect(rectMin, rectMax);

    ImDrawList *draw = ImGui::GetWindowDrawList();
    ImPlot::PushPlotClipRect();

    {
        const float fs = ImGui::GetFontSize();

        for (const auto &pt : g_Fit)
        {
            const ImVec2 sp = ImPlot::PlotToPixels((double)pt.x, (double)pt.y);

            char buf[64];
            snprintf(buf, sizeof(buf), "(%.2f, %.0f)", pt.x, pt.y);

            const ImVec2 ts = ImGui::CalcTextSize(buf);
            ImVec2 tp(sp.x + 8.0f, sp.y - fs - 4.0f);

            tp.x = std::min(tp.x, rectMax.x - ts.x - 4.0f);
            tp.y = std::max(tp.y, rectMin.y + 2.0f);

            draw->AddRectFilled(ImVec2(tp.x - 2.0f, tp.y - 1.0f),
                                ImVec2(tp.x + ts.x + 2.0f, tp.y + ts.y + 1.0f),
                                ui::Color::Backdrop(0.82f), 2.0f);
            draw->AddText(tp, ui::Color::Warning(), buf);
        }
    }

    if (hasRect)
    {
        struct Mark { Handle h; ImU32 color; const char *label; float value; };
        const Mark marks[3] = {
            { Handle::Min, ui::Color::Info(), "min", g_Curve.pwm_min },
            { Handle::Max, ui::Color::Info(), "max", g_Curve.pwm_max },
            { Handle::Def, ui::Color::Accent(), "def", g_Curve.default_pwm },
        };

        for (const auto &mk : marks)
        {
            const ImVec2 left  = ImPlot::PlotToPixels(g_XMin, (double)mk.value);
            const ImVec2 right = ImPlot::PlotToPixels(g_XMax, (double)mk.value);

            draw->AddLine(ImVec2(rectMin.x, left.y), ImVec2(rectMax.x, right.y), mk.color, 1.0f);

            const ImVec2 hp = HandlePos(mk.h, rectMax);
            const bool   hot = (g_HoverH == mk.h) || (g_SelectedH == mk.h);

            const ImU32 fill = hot ? ui::Color::Text() : mk.color;
            draw->AddRectFilled(ImVec2(hp.x - kHandleSize * 0.5f, hp.y - kHandleSize * 0.5f),
                                ImVec2(hp.x + kHandleSize * 0.5f, hp.y + kHandleSize * 0.5f),
                                fill, 2.0f);

            char text[64];
            snprintf(text, sizeof(text), "%s %.0f", mk.label, mk.value);
            draw->AddText(ImVec2(hp.x - kHandleSize - 6.0f - ImGui::CalcTextSize(text).x,
                                 hp.y - ImGui::GetFontSize() * 0.5f),
                          ui::Color::TextMuted(), text);
        }
    }

    if (g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
    {
        const ImVec2 p = ImPlot::PlotToPixels((double)g_Raw[(size_t)g_SelIndex].x,
                                              (double)g_Raw[(size_t)g_SelIndex].y);
        draw->AddCircle(p, 9.0f, ui::Color::Accent(), 0, 2.0f);
    }

    if (g_Raw.empty())
    {
        const ImVec2 c = ImPlot::PlotToPixels(0.0, (g_YMin + g_YMax) * 0.5);
        const char *hint = "double-click to add a point  ·  drag to move  ·  right-click to delete";
        const ImVec2 sz = ImGui::CalcTextSize(hint);
        draw->AddText(ImVec2(c.x - sz.x * 0.5f, c.y - sz.y * 0.5f),
                      ui::Color::TextMuted(), hint);
    }

    {
        const char *text;
        ImU32 color;

        if (g_PendingCommit)
        {
            text  = "unsaved changes — press Enter to fit & save";
            color = ui::Color::Warning();
        }
        else if (g_Status[0])
        {
            text  = g_Status;
            color = ui::Color::TextMuted();
        }
        else
        {
            text  = "double-click add · drag move · right-click delete · Enter save · Ctrl+Z undo";
            color = ui::Color::TextMuted();
        }

        draw->AddText(ImVec2(rectMin.x + 8.0f, rectMax.y - ImGui::GetFontSize() - 6.0f), color, text);
    }

    ImPlot::PopPlotClipRect();

    // 在 EndPlot 之前处理绘图区输入，确保 ImPlot 坐标映射与悬停状态有效
    HandlePlotInput();

    ImPlot::EndPlot();

    const bool isPoint = (g_SelectedH == Handle::Point);

    // 在 EndPlot 之后延迟调用 OpenPopup，使弹窗与外层 ImGui ID 栈保持一致
    if (g_OpenEditorNext)
    {
        g_OpenEditorNext = false;
        ImGui::OpenPopup("##edit");
    }

    ImGui::SetNextWindowPos(g_EditPos, ImGuiCond_Appearing);

    if (ImGui::BeginPopup("##edit"))
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3.0f, 3.0f));

        if (isPoint && g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("(");
            ImGui::SameLine(0.0f, 2.0f);

            if (g_FocusEdit)
            {
                g_FocusEdit = false;
                ImGui::SetKeyboardFocusHere();
            }

            ImGui::SetNextItemWidth(72.0f);
            ImGui::InputDouble("##t", &g_EditT, 0.0, 0.0, "%.3f");

            if (ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Tab))
                g_FocusSecond = true;

            ImGui::SameLine(0.0f, 2.0f);
            ImGui::TextUnformatted(",");
            ImGui::SameLine(0.0f, 2.0f);

            if (g_FocusSecond)
            {
                g_FocusSecond = false;
                ImGui::SetKeyboardFocusHere();
            }

            ImGui::SetNextItemWidth(72.0f);
            ImGui::InputDouble("##p", &g_EditP, 0.0, 0.0, "%.1f");

            ImGui::SameLine(0.0f, 2.0f);
            ImGui::TextUnformatted(")");
        }
        else if (g_SelectedH != Handle::None)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", g_SelectedH == Handle::Min ? "min"
                                    : g_SelectedH == Handle::Max ? "max" : "def");

            if (g_FocusEdit)
            {
                g_FocusEdit = false;
                ImGui::SetKeyboardFocusHere();
            }

            ImGui::SameLine(0.0f, 4.0f);
            ImGui::SetNextItemWidth(80.0f);
            ImGui::InputDouble("##pwm", &g_EditP, 0.0, 0.0, "%.1f");
        }

        ImGui::PopStyleVar();

        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
        {
            ApplyEdit();
            g_PendingCommit = false;
            ImGui::CloseCurrentPopup();
            g_EditOpen = false;
        }
        else if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            ImGui::CloseCurrentPopup();
            g_EditOpen = false;
        }
        ImGui::EndPopup();
    }
    // 点击弹窗外部关闭时同步复位 g_EditOpen 与当前选中状态
    else if (g_EditOpen)
    {
        g_EditOpen  = false;
        g_SelectedH = Handle::None;
        g_SelIndex  = -1;
    }

    if (g_PendingCommit && !ImGui::IsPopupOpen("##edit") &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
    {
        g_PendingCommit = false;
        RequestFitAndSave();
    }

    ImPlot::GetStyle() = s_HostStyle;
}

// 插件窗口绘制回调，首次渲染时触发配置加载并驱动曲线绘图区更新
void DrawEditor(void *  , int *  )
{
    if (g_File.empty())
    {
        LoadFromFile();
        RUI_LOG_INFO("curve storage: %s", g_File.empty() ? "(none)" : g_File.c_str());
    }

    DrawPlot();
}

}

// ----------------------------------------------------------------------------
// 插件注册与宿主声明
// ----------------------------------------------------------------------------
// 向宿主注册 Thrust Curve Editor 插件信息、操作说明及窗口入口回调
RUI_PLUGIN_SETUP("Thrust Curve Editor",
                 "Robot-UI",
                 "Thrust Curve Editor: interactively edit thrust-to-PWM curves on the plot. Data is saved by the plugin to plugins/data/thrust_curve.yaml.\n"
                 "\n"
                 "Controls:\n"
                 "  Double-click blank   Add a point and open the (thrust, pwm) input popup\n"
                 "  Double-click point   Edit point coordinates (Tab switches fields)\n"
                 "  Drag point           Move point; arrow keys nudge (Shift x10)\n"
                 "  Right-click / Del    Delete point\n"
                 "  min/max/def handles  Drag to adjust, double-click to type a value\n"
                 "  Enter                Fit curve and save (also commits drag edits)\n"
                 "  Ctrl+Z               Undo\n"
                 "  Scroll / Drag blank  Zoom / pan (or middle-mouse drag)\n"
                 "\n"
                 "Model: one deadband + two piecewise-linear segments on each half-axis, with endpoints fixed at pwm_min / pwm_max. "
                 "Knee points and deadband boundaries are fitted by least squares without forcing symmetry.",
                 ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();
    if (!api)
        return;

    if (api->window_add)
        api->window_add("Thrust Curve Editor", &DrawEditor, nullptr);

}

RUI_PLUGIN_IMGUI_SUPPORT()

RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
