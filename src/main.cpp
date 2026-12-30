#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <thread>

#include "aci_menu.hpp"
#include "firewall.hpp"
#include "n2n.hpp"
#include "resource.h"
#include "settings.hpp"
#include "util.hpp"

using namespace Gdiplus;
using oel::IniFile;

namespace {

constexpr const wchar_t* MAIN_CLASS = L"OELRecompHomeWnd";

enum class HoverTarget { None, Play, Settings, Minimize, Close };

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
    bool n2n_started_by_us = false;
    std::wstring status_text;
    HANDLE game_proc = nullptr;

    bool has_offline_bak = false;
    std::string bak_rpcn_host;
    std::string bak_gs_url;
};

AppState g_app;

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

void compute_layout() {
    float s = std::clamp(g_app.win_h / 648.0f, 0.72f, 1.55f);

    float play_w = 236.0f * s;
    float play_h = 48.0f * s;
    float set_w = 136.0f * s;
    float set_h = 48.0f * s;
    float gap = 12.0f * s;
    float bx = 45.0f * s;
    float bottom_pad = 45.0f * s;

    float play_y = g_app.win_h - bottom_pad - play_h;
    float set_y = play_y - gap - set_h;

    g_app.rc_settings = RectF(bx, set_y, set_w, set_h);
    g_app.rc_play = RectF(bx, play_y, play_w, play_h);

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
    // Keep strictly within monitor work area (never covered by taskbar)
    if (w > wa_w) { w = wa_w; h = (int)std::round(w / aspect); }
    if (h > wa_h) { h = wa_h; w = (int)std::round(h * aspect); }
    g_app.win_w = std::max(640, w);
    g_app.win_h = std::max(360, h);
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

void draw_bullet_icon(Graphics& g, float x, float y, float sz, const Color& col) {
    Pen p(col, std::max(1.1f, sz * 0.12f));
    g.DrawRectangle(&p, x, y, sz, sz);
    PointF tri[3] = {
        PointF(x + sz * 0.30f, y + sz * 0.22f),
        PointF(x + sz * 0.78f, y + sz * 0.50f),
        PointF(x + sz * 0.30f, y + sz * 0.78f),
    };
    g.DrawPolygon(&p, tri, 3);
}

void draw_gear_icon(Graphics& g, float cx, float cy, float r, const Color& col) {
    Pen pen(col, std::max(1.5f, r * 0.22f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawEllipse(&pen, cx - r * 0.56f, cy - r * 0.56f, r * 1.12f, r * 1.12f);
    for (int i = 0; i < 8; i++) {
        double a = i * 3.14159265358979 / 4.0;
        g.DrawLine(&pen, cx + (float)std::cos(a) * r * 0.72f, cy + (float)std::sin(a) * r * 0.72f,
                   cx + (float)std::cos(a) * r * 1.0f, cy + (float)std::sin(a) * r * 1.0f);
    }
}

void paint_home(HDC hdc) {
    Bitmap back(g_app.win_w, g_app.win_h, PixelFormat32bppPARGB);
    Graphics g(&back);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

    // 1. Full-bleed PIC1.PNG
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

    float s = std::clamp(g_app.win_h / 648.0f, 0.72f, 1.55f);

    if (oel::hud::is_open()) {
        // Render full Ace Combat Infinity style Settings HUD overlay
        oel::hud::paint(g, g_app.win_w, g_app.win_h);
    } else {
        // Gentle bottom vignette
        float vig_h = g_app.win_h * 0.24f;
        LinearGradientBrush vig(
            PointF(0, g_app.win_h - vig_h), PointF(0, (float)g_app.win_h),
            Color(0, 4, 12, 24), Color(110, 4, 12, 24));
        g.FillRectangle(&vig, 0.0f, g_app.win_h - vig_h, (float)g_app.win_w, vig_h);

        // Top-left vector title logo (operation_eternal_liberation_logo.svg)
        if (g_app.logo_path) {
            float logo_w = g_app.win_w * 0.595f;
            float logo_scale = logo_w / g_app.logo_vb_w;
            float logo_x = g_app.win_w * 0.040f;
            float logo_y = g_app.win_h * 0.074f;

            GraphicsState st = g.Save();
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.TranslateTransform(logo_x, logo_y);
            g.ScaleTransform(logo_scale, logo_scale);
            SolidBrush logo_br(Color(255, 0, 0, 0));
            g.FillPath(&logo_br, g_app.logo_path);
            g.Restore(st);
        }

        FontFamily ff(L"Microsoft YaHei UI");
        StringFormat sf_c;
        sf_c.SetAlignment(StringAlignmentCenter);
        sf_c.SetLineAlignment(StringAlignmentCenter);

        // Floating ACI-style sharp HUD 「开始游戏」 button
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
            Pen pen(bd, 1.2f);
            g.DrawRectangle(&pen, r);

            float bsz = 12.5f * s;
            draw_bullet_icon(g, r.X + 26.0f * s, r.Y + (r.Height - bsz) * 0.5f, bsz, Color(245, 226, 242, 255));

            std::wstring label = g_app.game_running ? L"游戏运行中"
                               : (g_app.launching && !g_app.status_text.empty() ? g_app.status_text : L"开始游戏");
            float fsz = (g_app.launching && label.size() > 5 ? 13.0f : 16.5f) * s;
            Font font(&ff, fsz, FontStyleBold, UnitPixel);
            SolidBrush tb(Color(255, 240, 248, 255));
            g.DrawString(label.c_str(), -1, &font, RectF(r.X + 20.0f * s, r.Y, r.Width - 20.0f * s, r.Height), &sf_c, &tb);
        }

        // Floating ACI-style sharp HUD 「⚙ 设置」 button
        {
            RectF r = g_app.rc_settings;
            if (g_app.press == HoverTarget::Settings) r.Y += 1.0f;
            SolidBrush sh(Color(115, 0, 0, 0));
            g.FillRectangle(&sh, r.X + 3.0f, r.Y + 3.0f, r.Width, r.Height);

            bool hov = (g_app.hover == HoverTarget::Settings);
            SolidBrush bg(hov ? Color(238, 42, 118, 168) : Color(224, 14, 28, 46));
            g.FillRectangle(&bg, r);
            Pen pen(hov ? Color(240, 186, 224, 255) : Color(210, 74, 118, 162), 1.2f);
            g.DrawRectangle(&pen, r);

            float icon_r = 8.5f * s;
            draw_gear_icon(g, r.X + 36.0f * s, r.Y + r.Height * 0.5f, icon_r, Color(245, 220, 236, 252));

            Font font(&ff, 15.5f * s, FontStyleBold, UnitPixel);
            SolidBrush tb(Color(255, 232, 242, 252));
            g.DrawString(L"设置", -1, &font, RectF(r.X + 46.0f * s, r.Y, r.Width - 58.0f * s, r.Height), &sf_c, &tb);
        }
    }

    // Top-right minimal ACI-style Minimize & Close buttons (always visible)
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

    // Subtle 1px outer frame border
    Pen frame(Color(110, 74, 122, 168), 1.0f);
    g.DrawRectangle(&frame, 0.5f, 0.5f, g_app.win_w - 1.0f, g_app.win_h - 1.0f);

    Graphics out(hdc);
    out.DrawImage(&back, 0, 0);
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
    if (g_app.hwnd) InvalidateRect(g_app.hwnd, nullptr, FALSE);
}

void start_launch_flow() {
    if (g_app.launching || g_app.game_running) return;
    fs::path exe = g_app.settings.game_exe();
    if (!oel::util::safe_is_file(exe)) {
        std::wstring msg = L"未找到 game.exe：\n" + exe.wstring() + L"\n\n请点击“设置”修改游戏目录。";
        MessageBoxW(g_app.hwnd, msg.c_str(), L"无法启动游戏", MB_ICONWARNING);
        return;
    }

    g_app.launching = true;
    set_status(L"准备中...");

    auto st_copy = g_app.settings;
    HWND hwnd = g_app.hwnd;
    int mon_fps = oel::util::monitor_refresh_rate(hwnd);

    std::thread([st_copy, hwnd, mon_fps]() {
        auto post_status = [hwnd](const wchar_t* s) {
            PostMessageW(hwnd, WM_APP_LAUNCH_STATUS, 0, (LPARAM)new std::wstring(s));
        };
        auto post_fail = [hwnd](const std::wstring& s) {
            PostMessageW(hwnd, WM_APP_LAUNCH_FAILED, 0, (LPARAM)new std::wstring(s));
        };

        bool n2n_started = false;
        std::wstring n2n_ip;

        if (st_copy.n2n_enabled) {
            auto edge = st_copy.n2n_edge_exe();
            auto conf_dir = st_copy.n2n_conf_dir();
            auto conf = oel::n2n::resolve_conf(conf_dir, st_copy.n2n_conf);
            std::wstring hint = L"ACI-CN-N2N";
            for (const auto& p : oel::n2n::list_profiles(conf_dir)) {
                if (oel::util::iequals_w(p.path.wstring(), conf.wstring())) { hint = p.adapter_hint; break; }
            }

            if (oel::n2n::is_running()) {
                n2n_ip = oel::n2n::detect_ip(hint);
            } else {
                if (!oel::util::safe_is_file(edge)) {
                    post_fail(L"未找到 N2N 程序：\n" + edge.wstring() + L"\n\n请在“设置”中修改 N2N 目录。");
                    return;
                }
                if (!oel::util::safe_is_file(conf)) {
                    post_fail(L"未找到 N2N 配置文件：\n" + conf.wstring());
                    return;
                }
                post_status(L"启动 N2N...");
                auto r = oel::n2n::launch_elevated(edge, conf, st_copy.n2n_dir, st_copy.n2n_minimized);
                if (r == oel::n2n::LaunchResult::Cancelled) {
                    post_fail(L"已取消 N2N 管理员授权，启动已中止。");
                    return;
                }
                if (r != oel::n2n::LaunchResult::Granted) {
                    post_fail(L"启动 N2N 失败，请检查 N2N 目录权限。");
                    return;
                }
                n2n_started = true;
            }

            if (st_copy.n2n_wait_ready) {
                post_status(L"等待网卡...");
                n2n_ip = oel::n2n::wait_for_ready(hint, st_copy.n2n_wait_timeout);
            }
        }

        post_status(L"启动游戏中...");
        fs::path cfg_p = st_copy.config_ini();
        std::string bak_host, bak_url;
        bool offline_bak = false;
        if (oel::util::safe_is_dir(cfg_p.parent_path())) {
            IniFile cfg(cfg_p);
            bool dirty = false;
            if (st_copy.n2n_auto_bind && !n2n_ip.empty()) {
                cfg.set("RPCN", "BindAddress", oel::util::to_utf8(n2n_ip));
                dirty = true;
            }
            if (st_copy.fps_follow_monitor) {
                cfg.set("Video", "FrameRateLimit", std::to_string(std::clamp(mon_fps, 30, 240)));
                dirty = true;
            }
            if (st_copy.offline_mode) {
                bak_host = cfg.get("RPCN", "Host");
                bak_url = cfg.get("GameServer", "Url");
                offline_bak = true;
                cfg.set("RPCN", "Host", "");
                cfg.set("GameServer", "Url", "");
                dirty = true;
            }
            if (dirty) cfg.save();
        }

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
        PostMessageW(hwnd, WM_APP_LAUNCH_DONE, n2n_started ? 1 : 0, (LPARAM)pi.hProcess);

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
        SetTimer(hwnd, 10, 1800, nullptr); // one-shot firewall check
        SetTimer(hwnd, 11, 2000, nullptr); // status poll while HUD is open
        return 0;
    }
    case WM_TIMER:
        if (wp == 10) { KillTimer(hwnd, 10); check_firewall_once(); }
        else if (wp == 11) { oel::hud::on_timer(); }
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
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        oel::hud::on_mouse_move(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_app.tracking_mouse = false;
        g_app.hover = HoverTarget::None;
        g_app.press = HoverTarget::None;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        if (oel::hud::on_mouse_wheel(pt.x, pt.y, GET_WHEEL_DELTA_WPARAM(wp))) return 0;
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        HoverTarget ht = hit_test_chrome((float)x, (float)y);
        if (ht == HoverTarget::Minimize || ht == HoverTarget::Close) {
            g_app.press = ht;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (oel::hud::on_mouse_down(x, y)) return 0;
        g_app.press = ht;
        if (g_app.press != HoverTarget::None) {
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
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
        InvalidateRect(hwnd, nullptr, FALSE);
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
        g_app.n2n_started_by_us = (wp != 0);
        g_app.game_proc = (HANDLE)lp;
        set_status(L"");
        oel::hud::refresh_status();
        return 0;
    case WM_APP_GAME_EXITED:
        if (g_app.game_proc) { CloseHandle(g_app.game_proc); g_app.game_proc = nullptr; }
        g_app.game_running = false;
        restore_offline_config();
        if (g_app.settings.n2n_stop_on_exit && g_app.n2n_started_by_us) {
            g_app.n2n_started_by_us = false;
            oel::n2n::stop_n2n(false);
        }
        oel::hud::refresh_status();
        InvalidateRect(hwnd, nullptr, FALSE);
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
    case WM_APP_TSS_DL_DONE:
    case WM_APP_UPDATE_DONE:
        oel::hud::on_app_msg(msg, wp, lp);
        return 0;
    case WM_APP_SCALE_CHANGED:
        apply_window_scale(true);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 11);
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

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 2 && wcscmp(argv[1], L"--n2n-helper") == 0) {
        int rc = oel::n2n::run_helper_mode(argc, argv);
        LocalFree(argv);
        return rc;
    }
    if (argv) LocalFree(argv);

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

    if (g_app.logo_path) { delete g_app.logo_path; g_app.logo_path = nullptr; }
    if (g_app.bg_img) { delete g_app.bg_img; g_app.bg_img = nullptr; }
    if (g_app.bg_stream) { g_app.bg_stream->Release(); g_app.bg_stream = nullptr; }
    GdiplusShutdown(g_app.gdiplus_token);
    CoUninitialize();
    return 0;
}
