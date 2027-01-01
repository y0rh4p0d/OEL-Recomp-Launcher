#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#include "aci_menu.hpp"
#include "firewall.hpp"
#include "resource.h"
#include "settings.hpp"
#include "util.hpp"

using namespace Gdiplus;
using oel::IniFile;

namespace {

constexpr const wchar_t* MAIN_CLASS = L"OELRecompHomeWnd";
constexpr UINT_PTR TIMER_FW_PREFLIGHT = 10;
constexpr UINT_PTR TIMER_FRAME_CAP = 12;
constexpr double TARGET_FRAME_MS = 1000.0 / 30.0; // 30 FPS launcher UI cap

enum class HoverTarget { None, Play, Settings, Minimize, Close };

struct DibSurface {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HBITMAP old_bmp = nullptr;
    int w = 0;
    int h = 0;

    void destroy() {
        if (dc && old_bmp) SelectObject(dc, old_bmp);
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        dc = nullptr;
        bmp = nullptr;
        old_bmp = nullptr;
        w = 0;
        h = 0;
    }

    bool create(int width, int height) {
        if (dc && w == width && h == height) return true;
        destroy();
        HDC screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!dc) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height; // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) {
            destroy();
            return false;
        }
        old_bmp = (HBITMAP)SelectObject(dc, bmp);
        w = width;
        h = height;
        return true;
    }
};

struct AppState {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    ULONG_PTR gdiplus_token = 0;
    Bitmap* bg_img = nullptr;
    IStream* bg_stream = nullptr;
    GraphicsPath* logo_path = nullptr;
    float logo_vb_w = 1150.0f;
    float logo_vb_h = 269.0f;
    oel::LauncherSettings settings;

    // Pre-baked GDI surfaces (rebuilt ONLY on scale change -> instant WM_PAINT!)
    DibSurface surf_home_bg;
    DibSurface surf_hud_bg;
    DibSurface surf_back;
    bool bg_cache_dirty = true;

    // Cached Home fonts
    float home_font_scale = -1.0f;
    std::unique_ptr<FontFamily> home_ff;
    std::unique_ptr<Font> home_f_play;
    std::unique_ptr<Font> home_f_play_sm;

    // 30 FPS redraw limiter
    LARGE_INTEGER qpc_freq{};
    double last_paint_ms = -1000.0;
    bool redraw_pending = false;
    bool redraw_timer_active = false;

    int win_w = 1152;
    int win_h = 648;
    HoverTarget hover = HoverTarget::None;
    HoverTarget press = HoverTarget::None;
    bool tracking_mouse = false;

    RectF rc_play;
    RectF rc_settings;
    RectF rc_min;
    RectF rc_close;

    bool launching = false;
    bool game_running = false;
    std::wstring status_text;
    HANDLE game_proc = nullptr;

    bool has_offline_bak = false;
    std::string bak_rpcn_host;
    std::string bak_gs_url;
};

AppState g_app;

double now_ms() {
    if (g_app.qpc_freq.QuadPart == 0) QueryPerformanceFrequency(&g_app.qpc_freq);
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)g_app.qpc_freq.QuadPart;
}

void ensure_home_fonts(float s) {
    if (g_app.home_ff && std::abs(s - g_app.home_font_scale) < 0.002f) return;
    g_app.home_font_scale = s;
    if (!g_app.home_ff) g_app.home_ff = std::make_unique<FontFamily>(L"Microsoft YaHei UI");
    g_app.home_f_play    = std::make_unique<Font>(g_app.home_ff.get(), 22.0f * s, FontStyleBold, UnitPixel);
    g_app.home_f_play_sm = std::make_unique<Font>(g_app.home_ff.get(), 15.5f * s, FontStyleBold, UnitPixel);
}

void load_embedded_bg() {
    HRSRC hr = FindResourceW(g_app.hInst, MAKEINTRESOURCEW(IDR_BG_PNG), RT_RCDATA);
    if (!hr) return;
    HGLOBAL hg = LoadResource(g_app.hInst, hr);
    DWORD sz = SizeofResource(g_app.hInst, hr);
    void* ptr = hg ? LockResource(hg) : nullptr;
    if (!ptr || !sz) return;

    HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (!copy) return;
    if (void* dst = GlobalLock(copy)) {
        memcpy(dst, ptr, sz);
        GlobalUnlock(copy);
        if (SUCCEEDED(CreateStreamOnHGlobal(copy, TRUE, &g_app.bg_stream))) {
            g_app.bg_img = new Bitmap(g_app.bg_stream);
            if (g_app.bg_img->GetLastStatus() != Ok) {
                delete g_app.bg_img;
                g_app.bg_img = nullptr;
            }
        } else {
            GlobalFree(copy);
        }
    } else {
        GlobalFree(copy);
    }
}

void load_embedded_logo() {
    HRSRC hr = FindResourceW(g_app.hInst, MAKEINTRESOURCEW(IDR_LOGO_SVG), RT_RCDATA);
    if (!hr) return;
    HGLOBAL hg = LoadResource(g_app.hInst, hr);
    DWORD sz = SizeofResource(g_app.hInst, hr);
    const char* ptr = hg ? static_cast<const char*>(LockResource(hg)) : nullptr;
    if (!ptr || !sz) return;

    std::string svg(ptr, sz);
    size_t dpos = svg.find("d=\"");
    if (dpos == std::string::npos) return;
    dpos += 3;
    size_t dend = svg.find('"', dpos);
    if (dend == std::string::npos) return;

    auto* path = new GraphicsPath(FillModeAlternate); // SVG fill-rule="evenodd"
    const char* p = svg.c_str() + dpos;
    const char* end = svg.c_str() + dend;

    auto skip_sep = [&]() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) ++p;
    };
    auto read_num = [&](float& out) -> bool {
        skip_sep();
        if (p >= end) return false;
        char* next = nullptr;
        out = std::strtof(p, &next);
        if (next == p) return false;
        p = next;
        return true;
    };

    char cmd = 0;
    float cx = 0.0f, cy = 0.0f;
    float sx = 0.0f, sy = 0.0f;

    while (p < end) {
        skip_sep();
        if (p >= end) break;
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
            cmd = *p++;
            if (cmd == 'Z' || cmd == 'z') {
                path->CloseFigure();
                cx = sx;
                cy = sy;
                cmd = 0;
                continue;
            }
        }
        if (cmd == 'M' || cmd == 'L') {
            float x = 0, y = 0;
            if (!read_num(x) || !read_num(y)) break;
            if (cmd == 'M') {
                path->StartFigure();
                cx = sx = x;
                cy = sy = y;
                cmd = 'L';
            } else {
                path->AddLine(cx, cy, x, y);
                cx = x;
                cy = y;
            }
        } else if (cmd == 'H') {
            float x = 0;
            if (!read_num(x)) break;
            path->AddLine(cx, cy, x, cy);
            cx = x;
        } else if (cmd == 'V') {
            float y = 0;
            if (!read_num(y)) break;
            path->AddLine(cx, cy, cx, y);
            cy = y;
        } else if (cmd == 'C') {
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
            if (!read_num(x1) || !read_num(y1) || !read_num(x2) || !read_num(y2) || !read_num(x) || !read_num(y)) break;
            path->AddBezier(cx, cy, x1, y1, x2, y2, x, y);
            cx = x;
            cy = y;
        } else {
            break;
        }
    }

    if (path->GetPointCount() > 0) {
        g_app.logo_path = path;
    } else {
        delete path;
    }
}

void ensure_render_cache() {
    if (!g_app.bg_cache_dirty &&
        g_app.surf_home_bg.w == g_app.win_w && g_app.surf_home_bg.h == g_app.win_h) {
        return;
    }
    g_app.surf_home_bg.create(g_app.win_w, g_app.win_h);
    g_app.surf_hud_bg.create(g_app.win_w, g_app.win_h);
    g_app.surf_back.create(g_app.win_w, g_app.win_h);

    // 1. Render scaled PIC1.PNG once into surf_hud_bg
    {
        Graphics g(g_app.surf_hud_bg.dc);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        if (g_app.bg_img) {
            float iw = (float)g_app.bg_img->GetWidth();
            float ih = (float)g_app.bg_img->GetHeight();
            float scale = std::max(g_app.win_w / iw, g_app.win_h / ih);
            float dw = iw * scale;
            float dh = ih * scale;
            float dx = (g_app.win_w - dw) * 0.5f;
            float dy = (g_app.win_h - dh) * 0.5f;
            g.DrawImage(g_app.bg_img, RectF(dx, dy, dw, dh), 0, 0, iw, ih, UnitPixel);
        } else {
            LinearGradientBrush bg(Point(0, 0), Point(g_app.win_w, g_app.win_h),
                                   Color(255, 16, 48, 96), Color(255, 8, 20, 44));
            g.FillRectangle(&bg, 0, 0, g_app.win_w, g_app.win_h);
        }
    }

    // 2. Copy scaled base background to surf_home_bg, then bake vignette + crisp vector SVG logo once
    BitBlt(g_app.surf_home_bg.dc, 0, 0, g_app.win_w, g_app.win_h, g_app.surf_hud_bg.dc, 0, 0, SRCCOPY);
    {
        Graphics g(g_app.surf_home_bg.dc);
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

        float vig_h = g_app.win_h * 0.24f;
        LinearGradientBrush vig(
            PointF(0, g_app.win_h - vig_h), PointF(0, (float)g_app.win_h),
            Color(0, 4, 12, 24), Color(110, 4, 12, 24));
        g.FillRectangle(&vig, 0.0f, g_app.win_h - vig_h, (float)g_app.win_w, vig_h);

        if (g_app.logo_path) {
            float logo_w = g_app.win_w * 0.595f;
            float logo_scale = logo_w / g_app.logo_vb_w;
            float logo_x = g_app.win_w * 0.040f;
            float logo_y = g_app.win_h * 0.074f;
            g.TranslateTransform(logo_x, logo_y);
            g.ScaleTransform(logo_scale, logo_scale);
            SolidBrush logo_br(Color(255, 0, 0, 0));
            g.FillPath(&logo_br, g_app.logo_path);
        }
    }

    // 3. Bake HUD dark scrim into surf_hud_bg once
    {
        Graphics g(g_app.surf_hud_bg.dc);
        SolidBrush scrim(Color(135, 4, 10, 20));
        g.FillRectangle(&scrim, 0, 0, g_app.win_w, g_app.win_h);
    }

    g_app.bg_cache_dirty = false;
}

void compute_layout() {
    float s = std::clamp(g_app.win_h / 648.0f, 0.72f, 1.55f);

    float btn_h = 67.5f * s;
    float play_w = 269.0f * s;
    float set_w = btn_h; // square gear-only settings button
    float gap = 22.5f * s;
    float bx = 45.0f * s;
    float bottom_pad = 45.0f * s;
    float by = g_app.win_h - bottom_pad - btn_h;

    g_app.rc_play = RectF(bx, by, play_w, btn_h);
    g_app.rc_settings = RectF(bx + play_w + gap, by, set_w, btn_h);

    float icon_sz = 30.0f * s;
    float pad = 14.0f * s;
    g_app.rc_close = RectF(g_app.win_w - pad - icon_sz, pad, icon_sz, icon_sz);
    g_app.rc_min = RectF(g_app.win_w - pad - icon_sz * 2 - 8.0f * s, pad, icon_sz, icon_sz);
}

void apply_window_scale(bool center = true) {
    HMONITOR mon = g_app.hwnd ? MonitorFromWindow(g_app.hwnd, MONITOR_DEFAULTTONEAREST)
                              : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int mon_w = mi.rcMonitor.right - mi.rcMonitor.left;
    int mon_h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    int wa_w = mi.rcWork.right - mi.rcWork.left;
    int wa_h = mi.rcWork.bottom - mi.rcWork.top;

    double aspect = 16.0 / 9.0;
    if (g_app.bg_img && g_app.bg_img->GetHeight() > 0) {
        aspect = (double)g_app.bg_img->GetWidth() / (double)g_app.bg_img->GetHeight();
    }

    double pct = std::clamp(g_app.settings.window_scale_pct, 40, 90) / 100.0;
    int w = (int)std::round(mon_w * pct);
    int h = (int)std::round(w / aspect);
    int max_h = (int)std::round(mon_h * pct);
    if (h > max_h) {
        h = max_h;
        w = (int)std::round(h * aspect);
    }
    if (w > wa_w) { w = wa_w; h = (int)std::round(w / aspect); }
    if (h > wa_h) { h = wa_h; w = (int)std::round(h * aspect); }
    g_app.win_w = std::max(640, w);
    g_app.win_h = std::max(360, h);
    g_app.bg_cache_dirty = true;
    compute_layout();

    if (g_app.hwnd) {
        if (center) {
            int x = mi.rcWork.left + (wa_w - g_app.win_w) / 2;
            int y = mi.rcWork.top + (wa_h - g_app.win_h) / 2;
            SetWindowPos(g_app.hwnd, nullptr, x, y, g_app.win_w, g_app.win_h, SWP_NOZORDER);
        } else {
            SetWindowPos(g_app.hwnd, nullptr, 0, 0, g_app.win_w, g_app.win_h, SWP_NOMOVE | SWP_NOZORDER);
        }
        InvalidateRect(g_app.hwnd, nullptr, FALSE);
    }
}

void draw_gear_icon(Graphics& g, float cx, float cy, float r, const Color& col) {
    // Solid mechanical cog silhouette with 8 trapezoidal teeth + punched circular axle bore
    constexpr int TEETH = 8;
    constexpr double PI = 3.14159265358979323846;
    const float r_tip  = r * 1.00f;
    const float r_base = r * 0.74f;
    const float r_hole = r * 0.35f;

    const double step = 2.0 * PI / TEETH;
    const double half_base = step * 0.27;
    const double half_tip  = step * 0.17;

    std::vector<PointF> pts;
    pts.reserve(TEETH * 7);
    for (int i = 0; i < TEETH; i++) {
        double a = -PI * 0.5 + i * step;
        // Tooth left base -> left tip -> right tip -> right base
        pts.push_back(PointF(cx + (float)(std::cos(a - half_base) * r_base), cy + (float)(std::sin(a - half_base) * r_base)));
        pts.push_back(PointF(cx + (float)(std::cos(a - half_tip)  * r_tip),  cy + (float)(std::sin(a - half_tip)  * r_tip)));
        pts.push_back(PointF(cx + (float)(std::cos(a + half_tip)  * r_tip),  cy + (float)(std::sin(a + half_tip)  * r_tip)));
        pts.push_back(PointF(cx + (float)(std::cos(a + half_base) * r_base), cy + (float)(std::sin(a + half_base) * r_base)));
        // Smooth circular valley to next tooth
        double v0 = a + half_base;
        double v1 = a + step - half_base;
        for (int k = 1; k <= 3; k++) {
            double va = v0 + (v1 - v0) * (k / 4.0);
            pts.push_back(PointF(cx + (float)(std::cos(va) * r_base), cy + (float)(std::sin(va) * r_base)));
        }
    }

    GraphicsPath path(FillModeAlternate);
    path.AddPolygon(pts.data(), (INT)pts.size());
    path.StartFigure();
    path.AddEllipse(cx - r_hole, cy - r_hole, r_hole * 2.0f, r_hole * 2.0f);

    SolidBrush br(col);
    g.FillPath(&br, &path);
}

void paint_home(HDC hdc) {
    g_app.last_paint_ms = now_ms();
    ensure_render_cache();
    bool hud_open = oel::hud::is_open();

    // Instant memory-to-memory blit of pre-baked background (PIC1 + logo / HUD scrim)
    BitBlt(g_app.surf_back.dc, 0, 0, g_app.win_w, g_app.win_h,
           hud_open ? g_app.surf_hud_bg.dc : g_app.surf_home_bg.dc, 0, 0, SRCCOPY);

    Graphics g(g_app.surf_back.dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    float s = std::clamp(g_app.win_h / 648.0f, 0.72f, 1.55f);

    if (hud_open) {
        oel::hud::paint(g, g_app.win_w, g_app.win_h);
    } else {
        ensure_home_fonts(s);
        StringFormat sf_c;
        sf_c.SetAlignment(StringAlignmentCenter);
        sf_c.SetLineAlignment(StringAlignmentCenter);

        // Floating ACI-style sharp HUD 「开始游戏」 button (text only, no icon)
        {
            RectF r = g_app.rc_play;
            if (g_app.press == HoverTarget::Play) r.Y += 1.0f;
            SolidBrush sh(Color(115, 0, 0, 0));
            g.FillRectangle(&sh, r.X + 3.0f, r.Y + 3.0f, r.Width, r.Height);

            Color c1, c2, bd;
            if (g_app.game_running) {
                c1 = Color(235, 28, 126, 78); c2 = Color(235, 18, 92, 56); bd = Color(220, 106, 214, 148);
            } else if (g_app.launching) {
                c1 = Color(225, 38, 86, 128); c2 = Color(225, 24, 60, 96); bd = Color(200, 120, 168, 210);
            } else if (g_app.hover == HoverTarget::Play) {
                c1 = Color(245, 48, 142, 198); c2 = Color(245, 30, 106, 158); bd = Color(240, 186, 224, 255);
            } else {
                c1 = Color(230, 32, 102, 152); c2 = Color(230, 18, 66, 106); bd = Color(220, 102, 154, 200);
            }
            LinearGradientBrush br(PointF(r.X, r.Y), PointF(r.X, r.Y + r.Height), c1, c2);
            g.FillRectangle(&br, r);
            Pen pen(bd, 1.3f);
            g.DrawRectangle(&pen, r);

            std::wstring label = g_app.game_running ? L"游戏运行中"
                               : (g_app.launching && !g_app.status_text.empty() ? g_app.status_text : L"开始游戏");
            Font* f = (g_app.launching && label.size() > 5) ? g_app.home_f_play_sm.get() : g_app.home_f_play.get();
            SolidBrush tb(Color(255, 240, 248, 255));
            g.DrawString(label.c_str(), -1, f, r, &sf_c, &tb);
        }

        // Floating ACI-style square gear-icon-only Settings button
        {
            RectF r = g_app.rc_settings;
            if (g_app.press == HoverTarget::Settings) r.Y += 1.0f;
            SolidBrush sh(Color(115, 0, 0, 0));
            g.FillRectangle(&sh, r.X + 3.0f, r.Y + 3.0f, r.Width, r.Height);

            bool hov = (g_app.hover == HoverTarget::Settings);
            SolidBrush bg(hov ? Color(238, 42, 118, 168) : Color(224, 14, 28, 46));
            g.FillRectangle(&bg, r);
            Pen pen(hov ? Color(240, 186, 224, 255) : Color(210, 74, 118, 162), 1.3f);
            g.DrawRectangle(&pen, r);

            float icon_r = r.Height * 0.27f;
            draw_gear_icon(g, r.X + r.Width * 0.5f, r.Y + r.Height * 0.5f, icon_r, Color(245, 224, 238, 252));
        }
    }

    // Top-right minimal ACI-style Minimize & Close buttons
    auto draw_win_btn = [&](const RectF& r, HoverTarget t, bool is_close) {
        bool hov = (g_app.hover == t);
        SolidBrush bg(is_close && hov ? Color(230, 200, 52, 56)
                                      : Color(hov ? 225 : 175, 12, 24, 42));
        g.FillRectangle(&bg, r);
        Pen ring(Color(hov ? 230 : 140, 96, 142, 188), 1.0f);
        g.DrawRectangle(&ring, r);

        Pen p(Color(245, 230, 242, 255), std::max(1.5f, 1.7f * s));
        float cx = r.X + r.Width * 0.5f;
        float cy = r.Y + r.Height * 0.5f;
        float d = r.Width * 0.18f;
        if (is_close) {
            g.DrawLine(&p, cx - d, cy - d, cx + d, cy + d);
            g.DrawLine(&p, cx + d, cy - d, cx - d, cy + d);
        } else {
            g.DrawLine(&p, cx - d, cy, cx + d, cy);
        }
    };
    draw_win_btn(g_app.rc_min, HoverTarget::Minimize, false);
    draw_win_btn(g_app.rc_close, HoverTarget::Close, true);

    Pen frame(Color(110, 74, 122, 168), 1.0f);
    g.DrawRectangle(&frame, 0.5f, 0.5f, g_app.win_w - 1.0f, g_app.win_h - 1.0f);

    // Fast native GDI present
    BitBlt(hdc, 0, 0, g_app.win_w, g_app.win_h, g_app.surf_back.dc, 0, 0, SRCCOPY);
}

HoverTarget hit_test_chrome(float x, float y) {
    if (g_app.rc_min.Contains(x, y)) return HoverTarget::Minimize;
    if (g_app.rc_close.Contains(x, y)) return HoverTarget::Close;
    if (!oel::hud::is_open()) {
        if (g_app.rc_play.Contains(x, y)) return HoverTarget::Play;
        if (g_app.rc_settings.Contains(x, y)) return HoverTarget::Settings;
    }
    return HoverTarget::None;
}

void restore_offline_config() {
    if (!g_app.has_offline_bak) return;
    g_app.has_offline_bak = false;
    fs::path cfg_p = g_app.settings.config_ini();
    if (!oel::util::safe_is_file(cfg_p)) return;
    IniFile cfg(cfg_p);
    cfg.set("RPCN", "Host", g_app.bak_rpcn_host);
    cfg.set("GameServer", "Url", g_app.bak_gs_url);
    cfg.save();
}

void set_status(const std::wstring& s) {
    g_app.status_text = s;
    oel::request_redraw();
}

void start_launch_flow() {
    if (g_app.launching || g_app.game_running) return;
    fs::path exe = g_app.settings.game_exe();
    if (!oel::util::safe_is_file(exe)) {
        std::wstring msg = L"未找到 game.exe：\n" + exe.wstring() + L"\n\n请点击“设置” → “启动器与工具”修改游戏目录。";
        MessageBoxW(g_app.hwnd, msg.c_str(), L"无法启动游戏", MB_ICONWARNING);
        return;
    }

    g_app.launching = true;
    set_status(L"启动游戏中...");

    auto st_copy = g_app.settings;
    HWND hwnd = g_app.hwnd;

    std::thread([st_copy, hwnd]() {
        auto post_fail = [hwnd](const std::wstring& s) {
            PostMessageW(hwnd, WM_APP_LAUNCH_FAILED, 0, (LPARAM)new std::wstring(s));
        };

        fs::path cfg_p = st_copy.config_ini();
        std::string bak_host, bak_url;
        bool offline_bak = false;
        if (st_copy.offline_mode && oel::util::safe_is_dir(cfg_p.parent_path())) {
            IniFile cfg(cfg_p);
            bak_host = cfg.get("RPCN", "Host");
            bak_url = cfg.get("GameServer", "Url");
            offline_bak = true;
            cfg.set("RPCN", "Host", "");
            cfg.set("GameServer", "Url", "");
            cfg.save();
        }

        // Launch game directly — recomp uses its bundled game\tss directly, no TSS copy on launch
        fs::path gexe = st_copy.game_exe();
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + gexe.wstring() + L"\"";
        if (!CreateProcessW(gexe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, st_copy.game_dir.c_str(), &si, &pi)) {
            if (offline_bak && oel::util::safe_is_file(cfg_p)) {
                IniFile cfg(cfg_p);
                cfg.set("RPCN", "Host", bak_host);
                cfg.set("GameServer", "Url", bak_url);
                cfg.save();
            }
            post_fail(L"启动 game.exe 失败：\n" + gexe.wstring());
            return;
        }
        CloseHandle(pi.hThread);

        if (offline_bak) {
            g_app.has_offline_bak = true;
            g_app.bak_rpcn_host = bak_host;
            g_app.bak_gs_url = bak_url;
        }
        PostMessageW(hwnd, WM_APP_LAUNCH_DONE, 0, (LPARAM)pi.hProcess);

        WaitForSingleObject(pi.hProcess, INFINITE);
        PostMessageW(hwnd, WM_APP_GAME_EXITED, 0, 0);
    }).detach();
}

void check_firewall_once() {
    fs::path exe = g_app.settings.game_exe();
    if (!oel::util::safe_is_file(exe)) return;
    HWND hwnd = g_app.hwnd;
    std::thread([exe, hwnd]() {
        auto st = oel::firewall::check(exe);
        if (st.is_problem()) {
            PostMessageW(hwnd, WM_APP_FW_DONE, 0, (LPARAM)new std::wstring(st.summary));
        }
    }).detach();
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_app.hwnd = hwnd;
        DWORD pref = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref));
        oel::hud::init(hwnd, g_app.hInst, &g_app.settings);
        SetTimer(hwnd, TIMER_FW_PREFLIGHT, 1800, nullptr); // one-shot background firewall preflight
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_FW_PREFLIGHT) {
            KillTimer(hwnd, TIMER_FW_PREFLIGHT);
            check_firewall_once();
        } else if (wp == TIMER_FRAME_CAP) {
            KillTimer(hwnd, TIMER_FRAME_CAP);
            g_app.redraw_timer_active = false;
            if (g_app.redraw_pending) {
                g_app.redraw_pending = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint_home(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        if (oel::hud::is_open()) return HTCLIENT;
        if (hit_test_chrome((float)pt.x, (float)pt.y) != HoverTarget::None) return HTCLIENT;
        return HTCAPTION;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT && !oel::hud::is_open()) {
            POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
            if (hit_test_chrome((float)pt.x, (float)pt.y) != HoverTarget::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_MOUSEMOVE: {
        if (!g_app.tracking_mouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            g_app.tracking_mouse = true;
        }
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        HoverTarget ht = hit_test_chrome((float)x, (float)y);
        if (ht != g_app.hover) {
            g_app.hover = ht;
            oel::request_redraw();
        }
        oel::hud::on_mouse_move(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_app.tracking_mouse = false;
        g_app.hover = HoverTarget::None;
        g_app.press = HoverTarget::None;
        oel::request_redraw();
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        oel::hud::on_mouse_wheel(pt.x, pt.y, GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        HoverTarget ht = hit_test_chrome((float)x, (float)y);
        if (ht == HoverTarget::Minimize || ht == HoverTarget::Close) {
            g_app.press = ht;
            SetCapture(hwnd);
            oel::request_redraw();
            return 0;
        }
        if (oel::hud::on_mouse_down(x, y)) return 0;
        g_app.press = ht;
        if (g_app.press != HoverTarget::None) {
            SetCapture(hwnd);
            oel::request_redraw();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        HoverTarget released = hit_test_chrome((float)x, (float)y);
        HoverTarget pressed = g_app.press;
        g_app.press = HoverTarget::None;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (pressed == HoverTarget::Minimize && released == HoverTarget::Minimize) {
            ShowWindow(hwnd, SW_MINIMIZE);
            return 0;
        }
        if (pressed == HoverTarget::Close && released == HoverTarget::Close) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (oel::hud::on_mouse_up(x, y)) return 0;
        oel::request_redraw();
        if (released != HoverTarget::None && released == pressed) {
            if (released == HoverTarget::Play) start_launch_flow();
            else if (released == HoverTarget::Settings) oel::hud::open(0);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (oel::hud::on_key_down(wp)) return 0;
        return 0;
    case WM_CHAR:
        if (oel::hud::on_char((wchar_t)wp)) return 0;
        return 0;
    case WM_CTLCOLOREDIT: {
        LRESULT br = 0;
        if (oel::hud::on_ctlcolor_edit((HDC)wp, (HWND)lp, br)) return br;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_APP_LAUNCH_STATUS: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        set_status(*s);
        delete s;
        return 0;
    }
    case WM_APP_LAUNCH_FAILED: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        g_app.launching = false;
        set_status(L"");
        MessageBoxW(hwnd, s->c_str(), L"启动失败", MB_ICONERROR);
        delete s;
        return 0;
    }
    case WM_APP_LAUNCH_DONE:
        g_app.launching = false;
        g_app.game_running = true;
        g_app.game_proc = (HANDLE)lp;
        set_status(L"");
        return 0;
    case WM_APP_GAME_EXITED:
        if (g_app.game_proc) { CloseHandle(g_app.game_proc); g_app.game_proc = nullptr; }
        g_app.game_running = false;
        restore_offline_config();
        oel::hud::refresh_status();
        oel::request_redraw();
        return 0;
    case WM_APP_FW_DONE:
        if (oel::hud::on_app_msg(msg, wp, lp)) return 0;
        {
            auto* sum = reinterpret_cast<std::wstring*>(lp);
            std::wstring msg_s = *sum + L"\n\n是否现在自动放行 game.exe 的入站连接？（需要一次管理员授权）";
            if (MessageBoxW(hwnd, msg_s.c_str(), L"防火墙检查", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                oel::firewall::repair(g_app.settings.game_exe());
            }
            delete sum;
        }
        return 0;
    case WM_APP_VERIFY_PROGRESS:
    case WM_APP_VERIFY_DONE:
    case WM_APP_UPDATE_DONE:
    case WM_APP_RPCN_DONE:
        oel::hud::on_app_msg(msg, wp, lp);
        return 0;
    case WM_APP_SCALE_CHANGED:
        apply_window_scale(true);
        return 0;
    case WM_DESTROY:
        if (g_app.redraw_timer_active) {
            KillTimer(hwnd, TIMER_FRAME_CAP);
            g_app.redraw_timer_active = false;
        }
        oel::hud::shutdown();
        restore_offline_config();
        if (g_app.game_proc) { CloseHandle(g_app.game_proc); g_app.game_proc = nullptr; }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

namespace oel {

void request_redraw() {
    if (!g_app.hwnd) return;
    double elapsed = now_ms() - g_app.last_paint_ms;
    if (elapsed >= TARGET_FRAME_MS) {
        if (g_app.redraw_timer_active) {
            KillTimer(g_app.hwnd, TIMER_FRAME_CAP);
            g_app.redraw_timer_active = false;
        }
        g_app.redraw_pending = false;
        InvalidateRect(g_app.hwnd, nullptr, FALSE);
    } else {
        g_app.redraw_pending = true;
        if (!g_app.redraw_timer_active) {
            UINT wait_ms = std::max<UINT>(1, (UINT)std::ceil(TARGET_FRAME_MS - elapsed));
            SetTimer(g_app.hwnd, TIMER_FRAME_CAP, wait_ms, nullptr);
            g_app.redraw_timer_active = true;
        }
    }
}

} // namespace oel

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    GdiplusStartupInput gsi;
    GdiplusStartup(&g_app.gdiplus_token, &gsi, nullptr);

    g_app.hInst = hInst;
    g_app.settings.load();
    load_embedded_bg();
    load_embedded_logo();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = MAIN_CLASS;
    RegisterClassExW(&wc);

    apply_window_scale(false);
    ensure_render_cache();

    HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - g_app.win_w) / 2;
    int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - g_app.win_h) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, MAIN_CLASS, L"OPERATION ETERNAL LIBERATION Recomp",
        WS_POPUP | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX,
        x, y, g_app.win_w, g_app.win_h, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
            if (oel::hud::on_key_down(msg.wParam)) continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.home_f_play.reset();
    g_app.home_f_play_sm.reset();
    g_app.home_ff.reset();
    g_app.surf_back.destroy();
    g_app.surf_hud_bg.destroy();
    g_app.surf_home_bg.destroy();
    if (g_app.logo_path) { delete g_app.logo_path; g_app.logo_path = nullptr; }
    if (g_app.bg_img) { delete g_app.bg_img; g_app.bg_img = nullptr; }
    if (g_app.bg_stream) { g_app.bg_stream->Release(); g_app.bg_stream = nullptr; }
    GdiplusShutdown(g_app.gdiplus_token);
    CoUninitialize();
    return 0;
}
