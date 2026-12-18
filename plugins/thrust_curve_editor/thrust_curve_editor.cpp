// thrust_curve_editor.cpp — 推力曲线编辑器（原生插件）
// ----------------------------------------------------------------------------
// 数据由插件自己拥有并保存：<插件目录>/data/thrust_curve.yaml`n// （插件按自身 DLL 位置定位，整个插件文件夹可整体搬移到别的主程序）
//
// 交互（全部在图上完成，没有点表）：
//   中键拖动  → 平移视图（网格跟着走）
//   滚轮      → 以光标为中心缩放
//   左键      → 选中点（空白处点一下取消选择）
//   长按拖动  → 移动选中的点（按住 >150ms 后拖动）
//   右键      → 删除光标下的点
//   双击空白  → 在该位置添加一个点
//   选中后可直接在顶部输入框里改 Thrust / PWM 数值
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
#include "../sdk/rui_ui.h"

namespace ui = rui::ui;

namespace {

// 曲线数据结构（本插件私有，宿主完全不知道）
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

struct Pt
{
    float x = 0.0f;   // thrust
    float y = 0.0f;   // pwm
};

Curve           g_Curve;
std::vector<Pt> g_Raw;
std::vector<Pt> g_Fit;            // 6 点拟合折线
bool            g_Dirty   = false;
std::string     g_File;
char            g_Status[256] = {};

// 视图（关掉 auto-fit 后由平移/缩放接管）
double g_XMin = -1.2, g_XMax = 1.2;
double g_YMin = 0.0,  g_YMax = 1000.0;
bool   g_NeedFitView = true;

// 选中与拖动状态

void BuildFitPoints();
void Fit();
void SetStatus(const char *fmt, ...);
bool SaveToFile();

// ---------------------------------------------------------------------------
// 文件路径与读写
// ---------------------------------------------------------------------------

// 插件自身所在目录（不含结尾分隔符）。返回空表示无法定位。
std::string ModuleDir()
{
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)&ModuleDir, &mod) || !mod)
        return {};

    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(mod, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return {};

    std::wstring ws(buf, n);
    const size_t slash = ws.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};

    ws.resize(slash);

    const int need = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(),
                                         nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};

    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(),
                        out.data(), need, nullptr, nullptr);
    return out;
}

// 读环境变量（避免 getenv 的 C4996 警告）
bool GetEnv(const char *name)
{
    char *buf  = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || !buf)
        return false;

    const bool on = (len > 1);
    free(buf);
    return on;
}

void EnsureDir(const std::string &dir)
{
    if (dir.empty())
        return;

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir), ec);
}

// 数据目录：<插件目录>/data
// 这样 .ruiplug + data/ + README 构成一个自包含的插件文件夹，
// 直接拷到别的主程序的 plugins 目录下即可使用。
// 插件在 plugins/<name>/<cfg>/ 下，数据统一放 plugins/<name>/data（配置之间共享）
std::string StorageDir()
{
    std::string self = ModuleDir();
    if (!self.empty())
    {
        const size_t slash = self.find_last_of("\\/");
        if (slash != std::string::npos)
        {
            const std::string leaf = self.substr(slash + 1);
            if (leaf == "Debug" || leaf == "Release" || leaf == "Dist")
                self = self.substr(0, slash);
        }
        return self + "\\data\\";     // 目录在首次保存时才创建
    }

    // 定位失败时退回宿主提供的共享数据目录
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

std::string Trim(const std::string &s)
{
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

void SortRaw()
{
    std::stable_sort(g_Raw.begin(), g_Raw.end(),
                     [](const Pt &a, const Pt &b) { return a.x < b.x; });
}

// PWM 限值缺失/异常时给一组能用的默认值（否则 Y 轴会缩成一条线）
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

// 读取指定路径的曲线文件（用于从旧的共享目录迁移）
bool ImportLegacyFile(const std::string &path)
{
    FILE *f = nullptr;
    if (path.empty() || fopen_s(&f, path.c_str(), "rb") != 0 || !f)
        return false;

    g_Raw.clear();
    g_Fit.clear();

    Curve curve = g_Curve;
    float pwmMin = g_Curve.pwm_min, pwmMax = g_Curve.pwm_max, defPwm = g_Curve.default_pwm;
    char  line[4096];

    while (fgets(line, sizeof(line), f))
    {
        const std::string s = Trim(line);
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

        const std::string key = Trim(s.substr(0, colon));
        const std::string val = Trim(s.substr(colon + 1));

        if (key == "pwm_min")          pwmMin = (float)atof(val.c_str());
        else if (key == "pwm_max")     pwmMax = (float)atof(val.c_str());
        else if (key == "default_pwm") defPwm = (float)atof(val.c_str());
    }
    fclose(f);

    if (g_Raw.size() < 2)
        return false;

    g_Curve = curve;
    g_Curve.pwm_min = pwmMin;
    g_Curve.pwm_max = pwmMax;
    g_Curve.default_pwm = defPwm;

    SetStatus("migrated curve from %s", path.c_str());
    return true;
}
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

    FILE *f = nullptr;
    if (fopen_s(&f, g_File.c_str(), "rb") != 0 || !f)
    {
        // 旧版本把数据放在宿主共享的 <plugins>/data 下：一次性迁移到插件目录
        const RuiHostApi *host = rui::Host();
        if (host && host->data_dir && ImportLegacyFile(std::string(host->data_dir()) + "\\thrust_curve.yaml"))
        {
            SortRaw();
            Fit();
            SaveToFile();      // 立刻落到插件自己的目录，完成迁移
            return;
        }


        SanitizeLimits();
        SetStatus("no curve file yet — double-click the plot to add points");
        g_Dirty = false;
        BuildFitPoints();
        return;
    }

    char line[4096];
    int  loaded = 0;
    while (fgets(line, sizeof(line), f))
    {
        const std::string s = Trim(line);
        if (s.empty() || s[0] == '#')
            continue;

        if (s[0] == '-')                        // raw_points: - [x, y]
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

        const std::string key = Trim(s.substr(0, colon));
        const std::string val = Trim(s.substr(colon + 1));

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
    if (g_Raw.size() >= 2)
        Fit();

    g_Dirty = false;
    SetStatus("loaded %d keys, %d points", loaded, (int)g_Raw.size());
}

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

    FILE *f = nullptr;
    if (fopen_s(&f, g_File.c_str(), "wb") != 0 || !f)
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

    g_Dirty = false;
    SetStatus("saved %d points", (int)g_Raw.size());
    return true;
}

// ---------------------------------------------------------------------------
// 拟合
// ---------------------------------------------------------------------------

// 拟合折线：两端点固定在 pwm_min / pwm_max 上，x 由拟合决定
void BuildFitPoints()
{
    g_Fit.clear();

    const double ne = g_Curve.nt_end, nm = g_Curve.nt_mid;
    const double pm = g_Curve.pt_mid, pe = g_Curve.pt_end;

    if (std::fabs(ne) + std::fabs(nm) + std::fabs(pm) + std::fabs(pe) < 0.001)
        return;

    g_Fit.push_back({ (float)ne, g_Curve.pwm_min });   // 与下限的交点
    g_Fit.push_back({ (float)nm, (float)g_Curve.np_mid });
    g_Fit.push_back({ 0.0f,      (float)g_Curve.np_ini });
    g_Fit.push_back({ 0.0f,      (float)g_Curve.pp_ini });
    g_Fit.push_back({ (float)pm, (float)g_Curve.pp_mid });
    g_Fit.push_back({ (float)pe, g_Curve.pwm_max });   // 与上限的交点

    std::sort(g_Fit.begin(), g_Fit.end(), [](const Pt &a, const Pt &b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    });
}

// 黄金分割一维极小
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

// 先等距粗扫，再在最优点附近细化：SSE 多峰时不会落进坏谷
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
// 单侧拟合结果（u 为镜像后的坐标：u = sign * x ≥ 0）
struct SideFit
{
    double end = 0.0;    // 端点 u（对应 pwm_min / pwm_max）
    double mid = 0.0;    // 拐点 u
    double val = 0.0;    // 拐点 PWM
    double sse = 1e300;
};

// 一侧 = 两段折线：(end, edgeVal) → (mid, val) → (0, iniVal)
// 固定 (end, mid) 时 val 有闭式最小二乘解
SideFit FitSide(const std::vector<Pt> &raw, int sign, double edgeVal, double iniVal)
{
    SideFit r;

    std::vector<Pt> pts;
    for (const auto &p : raw)
    {
        const double u = sign * (double)p.x;
        if (u >= -1e-6)
            pts.push_back({ (float)u, p.y });
    }

    const double lo = std::min(edgeVal, iniVal);
    const double hi = std::max(edgeVal, iniVal);

    if (pts.size() < 2)
    {
        // 数据太少：给一条直线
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

    const double endLo = umax;                                   // 端点不内缩
    const double endHi = umax + std::max(0.25 * span, 0.05);     // 外推上限：跨度 1/4
    const double midLo = 0.005;
    const double midHi = std::max(midLo + 0.01, endHi - 0.02);

    // 给定 (end, mid) → val 的闭式解 + SSE
    auto solveVal = [&](double e, double m, double &valOut) -> double {
        // 节点顺序要求：0 < mid < end（u 空间）
        double mm = std::min(m, e - 0.02);
        if (mm <= 1e-4)
            mm = std::max(0.005, e * 0.5);

        // 段 1：[0, mid] 从零点侧的 iniVal 到拐点 val（靠近零点的陡段）
        // 段 2：[mid, end] 从拐点 val 到端点 edgeVal（远离零点的缓段）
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
        valOut = std::clamp(valOut, lo, hi);       // 单调性约束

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
    r.mid = std::min(mBest, eBest - 0.02);
    r.val = vBest;
    r.sse = sseBest;
    return r;
}

void Fit()
{
    if (g_Raw.size() < 2)
        return;

    SortRaw();

    const double mid = g_Curve.default_pwm;
    const double pmin = g_Curve.pwm_min;
    const double pmax = g_Curve.pwm_max;

    // x = 0 处可能有两个测量值（磁滞：反向残余 / 正向启动），
    // 按中位分到各自半轴，否则会成为对方的离群点
    std::vector<Pt> neg, pos;
    for (const auto &pt : g_Raw)
    {
        if (std::fabs((double)pt.x) < 1e-6)
        {
            if ((double)pt.y <= mid) neg.push_back(pt);
            else                     pos.push_back(pt);
        }
        else if (pt.x < 0.0f) neg.push_back(pt);
        else                  pos.push_back(pt);
    }

    // ---- 死区上下沿：由零点附近的实测输出决定 ----
    // 同一推力下重复测量（磁滞）会给出两个值：反向残余与正向启动。
    // 因此按中位分侧：低于中位的归反向组取最大，高于中位的归正向组取最小。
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

    // 附近没有样本时，退回该侧最近的一个点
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

    np_ini = std::clamp(np_ini, pmin, mid - 1.0);
    pp_ini = std::clamp(pp_ini, mid + 1.0, pmax);

    const SideFit nf = FitSide(neg, -1, pmin, np_ini);
    const SideFit pf = FitSide(pos, +1, pmax, pp_ini);

    if (GetEnv("ROBOTUI_FIT_DEBUG"))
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
    g_Dirty = true;
}
// ---------------------------------------------------------------------------
// 视图
// ---------------------------------------------------------------------------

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

// ---------------------------------------------------------------------------
// 交互
// ---------------------------------------------------------------------------

constexpr float kHitRadius = 8.0f;

int HitTestPoint(const ImVec2 &mouse)
{
    int   best = -1;
    float bestDist = kHitRadius;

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

// ---------------------------------------------------------------------------
// 图上的坐标标记（min / max / default）与交互
// ---------------------------------------------------------------------------

enum class Handle { None, Point, Min, Max, Def };
enum class LeftMode { None, DragPoint, DragHandle, Pan };

LeftMode g_LeftMode  = LeftMode::None;
Handle   g_HoverH    = Handle::None;   // 光标下的东西
Handle   g_SelectedH = Handle::None;   // 正在编辑/选中的东西
int      g_SelIndex  = -1;             // Point 时的下标
float    g_PressTime = 0.0f;
bool     g_Dragging  = false;
bool     g_PanMoved  = false;

// 输入框状态
bool   g_EditOpen = false;
bool   g_OpenEditorNext = false;   // 请求在父窗口里打开输入框
bool   g_FocusEdit      = false;   // 打开后自动聚焦到第一个输入框
bool   g_FocusSecond    = false;   // Tab 切到第二个输入框
bool   g_PendingCommit  = false;   // 有改动等待 Enter 提交（Fit + Save）
ImVec2 g_EditPos;
double g_EditT = 0.0;
double g_EditP = 0.0;

// 标记（min/max/def）的手柄位置：绘图区右侧
constexpr float kHandleSize = 13.0f;

void RequestFitAndSave();
void RefitOnly();
void PushUndo();
void UndoLast();

bool PlotRect(ImVec2 &outMin, ImVec2 &outMax)
{
    const ImVec2 bl = ImPlot::PlotToPixels(g_XMin, g_YMin);
    const ImVec2 tr = ImPlot::PlotToPixels(g_XMax, g_YMax);
    outMin = ImVec2(std::min(bl.x, tr.x), std::min(bl.y, tr.y));
    outMax = ImVec2(std::max(bl.x, tr.x), std::max(bl.y, tr.y));
    return (outMax.x - outMin.x) > 8.0f && (outMax.y - outMin.y) > 8.0f;
}

ImVec2 HandlePos(Handle h, const ImVec2 &rectMin, const ImVec2 &rectMax)
{
    const float x = rectMax.x - kHandleSize - 4.0f;
    double y = 0.0;

    if (h == Handle::Min)      y = g_Curve.pwm_min;
    else if (h == Handle::Max) y = g_Curve.pwm_max;
    else                        y = g_Curve.default_pwm;

    const ImVec2 p = ImPlot::PlotToPixels((double)g_XMax, y);
    return ImVec2(x, p.y);
}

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

// 输入框的锚点：贴着点/手柄，避免盖住它
ImVec2 AnchorFor(Handle h, int index, const ImVec2 &rectMin, const ImVec2 &rectMax)
{
    ImVec2 p;
    if (h == Handle::Point && index >= 0 && index < (int)g_Raw.size())
        p = ImPlot::PlotToPixels((double)g_Raw[(size_t)index].x,
                                 (double)g_Raw[(size_t)index].y);
    else
        p = HandlePos(h, rectMin, rectMax);

    const float w = 190.0f;      // 输入框大致宽度
    ImVec2 a(p.x + 18.0f, p.y - 14.0f);

    if (h != Handle::Point)       // 手柄在右边，输入框放左边免得超出窗口
        a.x = p.x - w - 30.0f;

    a.x = std::clamp(a.x, rectMin.x + 4.0f, rectMax.x - w);
    a.y = std::clamp(a.y, rectMin.y + 4.0f, rectMax.y - 46.0f);
    return a;
}

void PanBy(const ImVec2 &delta, const ImVec2 &size)
{
    if (size.x < 1.0f || size.y < 1.0f)
        return;

    const double dx = (g_XMax - g_XMin) * delta.x / size.x;
    const double dy = (g_YMax - g_YMin) * delta.y / size.y;

    g_XMin -= dx; g_XMax -= dx;
    g_YMin += dy; g_YMax += dy;
}

// 只准备数据；真正 OpenPopup 必须在父窗口里调用
// （BeginPlot 内部是子窗口，ID 域不同，否则弹窗永远不出现）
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

// 把编辑框里的值写回
void ApplyEdit()
{
    PushUndo();

    if (g_SelectedH == Handle::Point && g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
    {
        g_Raw[(size_t)g_SelIndex].x = (float)std::clamp(g_EditT, -20.0, 20.0);
        g_Raw[(size_t)g_SelIndex].y = (float)std::clamp(g_EditP, 0.0, 3000.0);

        const float nx = g_Raw[(size_t)g_SelIndex].x;
        const float ny = g_Raw[(size_t)g_SelIndex].y;

        SortRaw();

        // 排序后下标可能变了，按刚写入的坐标重新定位，保证继续编辑的是同一个点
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

    g_Dirty = true;
    RequestFitAndSave();
}

// 只重算拟合曲线（让线上的变化立刻可见），不落盘
void RefitOnly()
{
    if (g_Raw.size() >= 2)
        Fit();

    BuildFitPoints();
    g_Dirty = true;
}

void RequestFitAndSave()
{
    if (g_Raw.size() >= 2)
        Fit();

    BuildFitPoints();
    SaveToFile();
}

// ---------------------------------------------------------------------------
// 交互
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// 撤销
// ---------------------------------------------------------------------------

struct Snapshot
{
    std::vector<Pt> raw;
    Curve           curve;
};

std::vector<Snapshot> g_Undo;

void PushUndo()
{
    g_Undo.push_back({ g_Raw, g_Curve });
    if (g_Undo.size() > 64)
        g_Undo.erase(g_Undo.begin());
}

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

// ---------------------------------------------------------------------------
// 交互（Blender / Unity / Photoshop 曲线编辑器的通行操作）
//   单击点      选中
//   拖动点      直接移动
//   双击点      数值编辑
//   单击空白    取消选择
//   双击空白    加点并数值编辑
//   右键点      删除
//   Delete      删除选中
//   方向键      微调（Shift ×10）
//   空白拖动 / 中键拖动   平移
//   滚轮        缩放
//   Ctrl+Z      撤销
// ---------------------------------------------------------------------------

void HandlePlotInput()
{
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 delta = ImGui::GetIO().MouseDelta;

    // ---- 撤销 / 取消 ----
    if (ImGui::IsKeyPressed(ImGuiKey_Z) &&
        (ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper))
        UndoLast();

    // ---- 命中测试 ----
    ImVec2 rectMin, rectMax;
    const bool hasRect = PlotRect(rectMin, rectMax);
    const bool inside  = hasRect &&
                         mouse.x >= rectMin.x && mouse.x <= rectMax.x &&
                         mouse.y >= rectMin.y && mouse.y <= rectMax.y;

    if (!inside)
    {
        g_HoverH = Handle::None;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (g_Dragging) { RequestFitAndSave(); }
            g_Dragging = false;
            g_LeftMode = LeftMode::None;
        }
        return;
    }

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
            const ImVec2 hp = HandlePos(h, rectMin, rectMax);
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

    // ---- 中键平移 ----
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
        PanBy(delta, plotSize);

    // ---- 滚轮缩放 ----
    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0.0f && !popupOpen)
    {
        const ImPlotPoint m = ImPlot::PixelsToPlot(mouse);
        const double k = (wheel > 0.0f) ? 0.85 : 1.0 / 0.85;

        g_XMin = m.x + (g_XMin - m.x) * k;
        g_XMax = m.x + (g_XMax - m.x) * k;
        g_YMin = m.y + (g_YMin - m.y) * k;
        g_YMax = m.y + (g_YMax - m.y) * k;
    }

    // ---- 方向键微调选中点 ----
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
            SortRaw();
            RefitOnly();
            g_PendingCommit = true;
        }
    }

    // ---- Delete 删除选中 ----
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

    // ---- 左键按下 ----
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !popupOpen)
    {
        g_PressTime = (float)ImGui::GetTime();
        g_PanMoved  = false;
        g_Dragging  = false;

        if (hovered == Handle::Point)
        {
            g_SelectedH = Handle::Point;
            g_SelIndex  = hoverIdx;
            g_LeftMode  = LeftMode::DragPoint;   // 直接拖，不用等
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

    // ---- 拖动 ----
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        const ImPlotPoint m = ImPlot::PixelsToPlot(mouse);

        if (g_LeftMode == LeftMode::DragPoint && g_SelIndex >= 0 &&
            g_SelIndex < (int)g_Raw.size())
        {
            if (!g_Dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f))
            {
                PushUndo();
                g_Dragging = true;
            }

            if (g_Dragging)
            {
                g_Raw[(size_t)g_SelIndex].x = (float)std::clamp(m.x, -20.0, 20.0);
                g_Raw[(size_t)g_SelIndex].y = (float)std::clamp(m.y, 0.0, 3000.0);
                g_Dirty = true;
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
                g_Dirty = true;
            }
        }
        else if (g_LeftMode == LeftMode::Pan && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
        {
            PanBy(delta, plotSize);
            g_PanMoved = true;
        }
    }

    // ---- 松开 ----
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (g_Dragging)
        {
            RefitOnly();                 // 松手立刻重算拟合线
            g_PendingCommit = true;      // 落盘仍等 Enter
        }
        else if (g_LeftMode == LeftMode::Pan && !g_PanMoved)
        {
            g_SelectedH = Handle::None;    // 单击空白 = 取消选择
            g_SelIndex  = -1;
        }

        g_Dragging = false;
        g_LeftMode = LeftMode::None;
    }

    // ---- 右键删除 ----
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

    // ---- 双击：点 → 数值编辑；空白 → 加点 + 数值编辑 ----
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
            PushUndo();
            g_Raw.push_back({ (float)std::clamp(m.x, -20.0, 20.0),
                              (float)std::clamp(m.y, 0.0, 3000.0) });
            SortRaw();

            const float nx = (float)std::clamp(m.x, -20.0, 20.0);
            for (int i = 0; i < (int)g_Raw.size(); ++i)
                if (g_Raw[(size_t)i].x == nx) { editIdx = i; }

            g_Dirty = true;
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


// ---------------------------------------------------------------------------
// 绘图
// ---------------------------------------------------------------------------

void DrawPlot()
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->implot_context)
    {
        ImGui::TextDisabled("ImPlot context unavailable (host ABI mismatch?)");
        return;
    }

    ImPlot::SetCurrentContext((ImPlotContext *)api->implot_context);

    // 高对比样式（宿主不用 ImPlot，直接改共享上下文；退出时还原）。
    // 颜色每帧从当前主题重新取，主题切换（含浅色）立刻生效。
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

    // ---- 拟合折线 ----
    if (g_Fit.size() >= 2)
    {
        static std::vector<float> fx, fy;
        fx.clear(); fy.clear();
        for (const auto &pt : g_Fit) { fx.push_back(pt.x); fy.push_back(pt.y); }

        ImPlot::SetNextLineStyle(ImVec4(1.00f, 0.55f, 0.10f, 1.0f), 2.5f);
        ImPlot::PlotLine("fit", fx.data(), fy.data(), (int)fx.size());
    }

    // ---- 采样点 ----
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

    // ---- 拟合线上的节点坐标（实时刷新） ----
    {
        const float fs = ImGui::GetFontSize();

        for (const auto &pt : g_Fit)
        {
            const ImVec2 sp = ImPlot::PlotToPixels((double)pt.x, (double)pt.y);

            char buf[64];
            snprintf(buf, sizeof(buf), "(%.2f, %.0f)", pt.x, pt.y);

            const ImVec2 ts = ImGui::CalcTextSize(buf);
            ImVec2 tp(sp.x + 8.0f, sp.y - fs - 4.0f);

            // 贴边时挪进来，避免被裁掉
            tp.x = std::min(tp.x, rectMax.x - ts.x - 4.0f);
            tp.y = std::max(tp.y, rectMin.y + 2.0f);

            draw->AddRectFilled(ImVec2(tp.x - 2.0f, tp.y - 1.0f),
                                ImVec2(tp.x + ts.x + 2.0f, tp.y + ts.y + 1.0f),
                                ui::Color::Backdrop(0.82f), 2.0f);
            draw->AddText(tp, ui::Color::Warning(), buf);
        }
    }

    // ---- min / max / default 标记线 + 手柄 ----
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

            const ImVec2 hp = HandlePos(mk.h, rectMin, rectMax);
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

    // ---- 点的高亮 ----
    if (g_SelIndex >= 0 && g_SelIndex < (int)g_Raw.size())
    {
        const ImVec2 p = ImPlot::PlotToPixels((double)g_Raw[(size_t)g_SelIndex].x,
                                              (double)g_Raw[(size_t)g_SelIndex].y);
        draw->AddCircle(p, 9.0f, ui::Color::Accent(), 0, 2.0f);
    }

    // ---- 空图提示 ----
    if (g_Raw.empty())
    {
        const ImVec2 c = ImPlot::PlotToPixels(0.0, (g_YMin + g_YMax) * 0.5);
        const char *hint = "double-click to add a point  ·  drag to move  ·  right-click to delete";
        const ImVec2 sz = ImGui::CalcTextSize(hint);
        draw->AddText(ImVec2(c.x - sz.x * 0.5f, c.y - sz.y * 0.5f),
                      ui::Color::TextMuted(), hint);
    }

    // ---- 左下角：待提交提示 / 保存状态 ----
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

    HandlePlotInput();

    ImPlot::EndPlot();

    // ---- 鼠标旁的数值输入框 ----
    const bool isPoint = (g_SelectedH == Handle::Point);

    if (g_OpenEditorNext)
    {
        g_OpenEditorNext = false;
        ImGui::OpenPopup("##edit");
    }

    ImGui::SetNextWindowPos(g_EditPos, ImGuiCond_Appearing);

    if (ImGui::BeginPopup("##edit"))
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3.0f, 3.0f));

        // 输入框绑定临时变量：打字期间图上的点不动，Enter 才生效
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

        // Enter：写数据 + Fit + Save
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
        {
            ApplyEdit();
            RequestFitAndSave();
            g_PendingCommit = false;
            ImGui::CloseCurrentPopup();
            g_EditOpen = false;
        }
        // Esc：丢弃输入（数据未变）
        else if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            ImGui::CloseCurrentPopup();
            g_EditOpen = false;
        }
        ImGui::EndPopup();
    }
    else if (g_EditOpen)
    {
        // 点到别处关闭：丢弃这次输入（数据本来就没变）
        g_EditOpen  = false;
        g_SelectedH = Handle::None;
    }

    // 没有弹窗时按 Enter：把拖动/删除/微调的改动统一 Fit + Save
    if (g_PendingCommit && !ImGui::IsPopupOpen("##edit") &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
    {
        g_PendingCommit = false;
        RequestFitAndSave();
    }

    ImPlot::GetStyle() = s_HostStyle;
}

// ---------------------------------------------------------------------------
// 窗口主体：只有图，没有其他控件
// ---------------------------------------------------------------------------

void DrawEditor(void * /*user*/, int * /*open*/)
{
    if (g_File.empty())
    {
        LoadFromFile();
        RUI_LOG_INFO("curve storage: %s", g_File.empty() ? "(none)" : g_File.c_str());
    }

    DrawPlot();
}

} // namespace

RUI_PLUGIN_SETUP("Thrust Curve Editor",
                 "Robot-UI",
                 "推力曲线编辑器：在图上直接编辑推力→PWM 曲线，数据由插件自己保存到 plugins/data/thrust_curve.yaml。\n"
                 "\n"
                 "操作：\n"
                 "  双击空白   加点，并弹出 (thrust, pwm) 输入框\n"
                 "  双击点     编辑该点坐标（Tab 切换输入框）\n"
                 "  拖动点     移动；方向键微调（Shift ×10）\n"
                 "  右键 / Del 删除点\n"
                 "  min/max/def 右侧方块手柄  拖动改值，双击输入数值\n"
                 "  Enter      拟合并保存（拖动后的改动也在此提交）\n"
                 "  Ctrl+Z     撤销\n"
                 "  滚轮       缩放；空白拖动或中键拖动平移\n"
                 "\n"
                 "模型：一个死区 + 正负半轴各两段折线，端点固定在 pwm_min / pwm_max，"
                 "拐点与死区边界由最小二乘拟合得到，正反两侧互不对称约束。",
                 ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();
    if (!api)
        return;

    if (api->window_add)
        api->window_add("Thrust Curve Editor", &DrawEditor, nullptr);

}

RUI_PLUGIN_IMGUI_SUPPORT()

// 声明可安全卸载：宿主停用时会真正 FreeLibrary 并归还内存
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
