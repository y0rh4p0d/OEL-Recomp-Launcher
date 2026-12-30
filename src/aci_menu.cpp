#include "aci_menu.hpp"
#include "firewall.hpp"
#include "n2n.hpp"
#include "net_info.hpp"
#include "resource.h"
#include "saves.hpp"
#include "tss.hpp"
#include "updater.hpp"
#include "verify.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <sstream>
#include <thread>
#include <vector>

using namespace Gdiplus;
using oel::IniFile;

namespace {

// Exact color palette inspired by Ace Combat Infinity & recomp rsx/menu.c
const Color COL_TITLE_FILL (238,  12,  24,  42);
const Color COL_LIST_FILL  (228,  16,  30,  48);
const Color COL_HELP_FILL  (232,   8,  16,  28);
const Color COL_BORDER     (220,  68, 112, 156);
const Color COL_BORDER_DIM (130,  48,  76, 108);
const Color COL_HIGHLIGHT  (242,  42, 128, 182);
const Color COL_HIGHLIGHT2 (242,  28,  98, 148);
const Color COL_TEXT       (255, 178, 206, 234);
const Color COL_TEXT_SEL   (255, 240, 248, 255);
const Color COL_TEXT_DIM   (145, 141, 173, 209);
const Color COL_TEXT_HDR   (255, 198, 222, 246);
const Color COL_AMBER      (255, 224, 172,  82);
const Color COL_GREEN      (255, 106, 214, 148);
const Color COL_RED        (255, 236, 108, 108);
const Color COL_KEY_BG     (235,  56,  66,  80);
const Color COL_KEY_BORDER (200, 130, 148, 168);
const Color COL_DIM_SCRIM  (135,   4,  10,  20);
const Color COL_SHADOW     (120,   0,   0,   0);

struct Preset { int val; const char* cfg; const wchar_t* label; };

constexpr Preset RES_PRESETS[] = {
    { 500, "0.5",  L"640 x 360"},
    { 750, "0.75", L"960 x 540"},
    {1000, "1.0",  L"1280 x 720"},
    {1250, "1.25", L"1600 x 900"},
    {1500, "1.5",  L"1920 x 1080"},
    {1750, "1.75", L"2240 x 1260"},
    {2000, "2.0",  L"2560 x 1440"},
    {2250, "2.25", L"2880 x 1620"},
    {2500, "2.5",  L"3200 x 1800"},
    {2750, "2.75", L"3520 x 1980"},
    {3000, "3.0",  L"3840 x 2160"},
};
constexpr int RES_COUNT = (int)(sizeof(RES_PRESETS) / sizeof(RES_PRESETS[0]));

constexpr int FPS_PRESETS[] = {30, 40, 45, 50, 60, 72, 75, 80, 90, 100, 120, 144, 165, 180, 240};
constexpr int FPS_COUNT = (int)(sizeof(FPS_PRESETS) / sizeof(FPS_PRESETS[0]));

constexpr int AF_PRESETS[] = {1, 2, 4, 8, 16};
constexpr int AF_COUNT = 5;

constexpr double VR_SCALE_PRESETS[] = {0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 4.0};
constexpr int VR_SCALE_COUNT = 7;
constexpr double VR_DIST_PRESETS[] = {1.5, 2.5, 5.0, 10.0, 20.0, 50.0};
constexpr int VR_DIST_COUNT = 6;
constexpr double VR_SIZE_PRESETS[] = {0.5, 0.6, 0.7, 0.8, 0.9, 1.0, 1.25, 1.5, 1.75, 2.0};
constexpr int VR_SIZE_COUNT = 10;

constexpr int SCALE_PCT_PRESETS[] = {40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90};
constexpr int SCALE_PCT_COUNT = 11;

struct LangTag { const char* tag; const wchar_t* label; };
constexpr LangTag LANGS[] = {
    {"ja-JP", L"ja-JP (日语)"}, {"en-US", L"en-US (英语-美)"}, {"fr-FR", L"fr-FR (法语)"},
    {"es-ES", L"es-ES (西班牙语)"}, {"de-DE", L"de-DE (德语)"}, {"it-IT", L"it-IT (意大利语)"},
    {"nl-NL", L"nl-NL (荷兰语)"}, {"pt-PT", L"pt-PT (葡萄牙语)"}, {"ru-RU", L"ru-RU (俄语)"},
    {"ko-KR", L"ko-KR (韩语)"}, {"zh-TW", L"zh-TW (繁体中文)"}, {"zh-CN", L"zh-CN (简体中文)"},
    {"fi-FI", L"fi-FI (芬兰语)"}, {"sv-SE", L"sv-SE (瑞典语)"}, {"da-DK", L"da-DK (丹麦语)"},
    {"no-NO", L"no-NO (挪威语)"}, {"pl-PL", L"pl-PL (波兰语)"}, {"pt-BR", L"pt-BR (葡语-巴西)"},
    {"en-GB", L"en-GB (英语-英)"}, {"tr-TR", L"tr-TR (土耳其语)"},
};
constexpr int LANG_COUNT = (int)(sizeof(LANGS) / sizeof(LANGS[0]));

enum class RowKind { Cycle, Text, Password, Action, Header };

struct MenuRow {
    std::wstring label;
    std::wstring help;
    RowKind kind = RowKind::Cycle;
    std::function<std::wstring()> get_value;
    std::function<void(int dir)> step; // dir = -1 or +1 (Cycle)
    std::function<void()> activate;    // Action / Enter
    std::function<bool(const std::wstring& txt, std::wstring& err)> commit_text;
    std::function<std::wstring()> get_edit_raw; // optional raw string for inline edit
};

enum class SubView { None, TssList, VerifyReport, SaveFields, SaveBackups };

struct PageDef {
    std::wstring title;
    std::vector<MenuRow> rows;
};

constexpr int IDC_INLINE_EDIT = 9001;

struct HudState {
    HWND hwnd = nullptr;
    HINSTANCE hInst = nullptr;
    oel::LauncherSettings* settings = nullptr;
    bool open = false;
    int page = 0;
    int sel = 0;
    int scroll = 0;
    int win_w = 1152;
    int win_h = 648;
    float s = 1.0f;

    // Inline editor overlay
    HWND edit_ctrl = nullptr;
    HBRUSH edit_bg = nullptr;
    HFONT edit_font = nullptr;
    int edit_row_abs = -1; // index into page.rows or subview list

    // Transient alert/toast displayed in [ 说明 ] panel
    std::wstring toast;
    bool toast_is_err = false;
    DWORD toast_until = 0;

    // Cached status readout
    bool n2n_running = false;
    std::wstring n2n_ip;
    std::wstring fw_state_txt = L"检测中";
    bool fw_ok = true;
    int tss_base = 0;
    bool tss_overlay = false;

    // Background workers
    bool verifying = false;
    bool downloading = false;
    bool checking_upd = false;
    oel::verify::Report verify_report;
    bool has_verify_report = false;
    std::wstring verify_progress_txt;

    // Saves state
    std::wstring save_dir;
    bool has_s2 = false, has_s3 = false, has_s4 = false;
    oel::saves::SaveSlot s2, s3, s4;
    std::vector<oel::saves::FieldDef> save_fields;
    std::vector<uint32_t> save_vals;
    std::vector<bool> save_loaded;
    std::vector<int> filtered_field_indices;
    std::wstring field_filter;
    std::vector<oel::saves::BackupEntry> backups;

    // Subview modal table on right side / full center
    SubView sub = SubView::None;
    int sub_sel = 0;
    int sub_scroll = 0;

    // Layout rects (recomputed on paint)
    RectF rc_close_badge;
    RectF rc_hdr_bar;
    RectF rc_prev_page, rc_next_page;
    RectF rc_list_panel;
    RectF rc_help_panel;
    RectF rc_status_panel;
    RectF rc_sub_panel;
    std::vector<RectF> row_rects;
    std::vector<RectF> row_left_arrows;
    std::vector<RectF> row_right_arrows;
    std::vector<int> visible_row_indices;
    int max_visible_rows = 10;

    // Subview hit rects
    RectF rc_sub_close;
    RectF rc_sub_search;
    std::vector<RectF> sub_row_rects;
    std::vector<int> sub_visible_indices;

    // Pages
    std::vector<PageDef> pages;
};

HudState g;

void show_toast(const std::wstring& msg, bool err = false, DWORD ms = 3800) {
    g.toast = msg;
    g.toast_is_err = err;
    g.toast_until = GetTickCount() + ms;
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void cancel_inline_edit() {
    if (g.edit_ctrl) {
        DestroyWindow(g.edit_ctrl);
        g.edit_ctrl = nullptr;
    }
    if (g.edit_font) {
        DeleteObject(g.edit_font);
        g.edit_font = nullptr;
    }
    g.edit_row_abs = -1;
}

bool parse_strict_int(const std::wstring& s, int min_v, int max_v, int& out) {
    std::wstring t = oel::util::trim_w(s);
    if (t.empty()) return false;
    wchar_t* end = nullptr;
    long v = wcstol(t.c_str(), &end, 10);
    if (end == t.c_str() || *end != L'\0' || v < min_v || v > max_v) return false;
    out = (int)v;
    return true;
}

bool is_valid_sha256_hex(const std::wstring& s) {
    if (s.empty()) return true;
    if (s.size() != 64) return false;
    for (wchar_t c : s) {
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F')))
            return false;
    }
    return true;
}

std::string cfg_get(const char* sec, const char* key, const char* def = "") {
    IniFile cfg(g.settings->config_ini());
    return cfg.get(sec, key, def);
}

bool cfg_set(const char* sec, const char* key, const std::string& val) {
    fs::path p = g.settings->config_ini();
    if (!oel::util::safe_is_dir(p.parent_path())) {
        show_toast(L"游戏目录不存在，无法写入 config.ini", true);
        return false;
    }
    IniFile cfg(p);
    cfg.set(sec, key, val);
    if (!cfg.save()) {
        show_toast(L"写入 config.ini 失败", true);
        return false;
    }
    return true;
}

double cur_render_scale() {
    std::string raw = cfg_get("Video", "RenderScale", "1.0");
    try { return std::clamp(std::stod(raw), 0.5, 3.0); } catch (...) { return 1.0; }
}

std::wstring cur_res_label() {
    double val = cur_render_scale();
    for (const auto& r : RES_PRESETS) {
        if (std::abs(val - r.val / 1000.0) < 0.015) return r.label;
    }
    int rw = (int)std::round(1280.0 * val);
    int rh = (int)std::round(720.0 * val);
    return std::to_wstring(rw) + L" x " + std::to_wstring(rh);
}

void refresh_cached_status() {
    g.n2n_running = oel::n2n::is_running();
    g.n2n_ip = g.n2n_running ? oel::n2n::detect_ip() : L"";
    IniFile cfg(g.settings->config_ini());
    fs::path tss_dir = g.settings->resolve_tss_dir(cfg);
    auto items = oel::tss::list_status(tss_dir);
    g.tss_base = 0;
    g.tss_overlay = false;
    for (const auto& it : items) {
        if (it.is_overlay) g.tss_overlay = it.present;
        else if (it.present) g.tss_base++;
    }
}

void refresh_fw_async() {
    fs::path exe = g.settings->game_exe();
    HWND hw = g.hwnd;
    std::thread([exe, hw]() {
        auto st = oel::firewall::check(exe);
        int code = (st.state == oel::firewall::State::Ok) ? 1 : (st.is_problem() ? 0 : 2);
        PostMessageW(hw, WM_APP_FW_DONE, 99 /*internal HUD silent update*/, (LPARAM)code);
    }).detach();
}

void detect_save_dir() {
    if (!g.settings->save_editor_folder.empty() && oel::util::safe_is_dir(g.settings->save_editor_folder)) {
        g.save_dir = g.settings->save_editor_folder;
    } else {
        fs::path comm = g.settings->tus_root() / L"NPWR04428_00";
        g.save_dir.clear();
        if (oel::util::safe_is_dir(comm)) {
            std::error_code ec;
            for (const auto& e : fs::directory_iterator(comm, ec)) {
                if (e.is_directory(ec)) { g.save_dir = e.path().wstring(); break; }
            }
        }
    }
}

void rebuild_field_filter() {
    g.filtered_field_indices.clear();
    std::wstring kw = oel::util::to_lower_w(oel::util::trim_w(g.field_filter));
    for (size_t i = 0; i < g.save_fields.size(); i++) {
        if (kw.empty() ||
            oel::util::to_lower_w(g.save_fields[i].label).find(kw) != std::wstring::npos ||
            oel::util::to_lower_w(oel::util::to_wide(g.save_fields[i].key)).find(kw) != std::wstring::npos) {
            g.filtered_field_indices.push_back((int)i);
        }
    }
}

void load_saves_data() {
    detect_save_dir();
    g.save_fields = oel::saves::load_fields(true);
    g.save_vals.assign(g.save_fields.size(), 0);
    g.save_loaded.assign(g.save_fields.size(), false);
    g.has_s2 = g.has_s3 = g.has_s4 = false;
    if (!g.save_dir.empty()) {
        std::wstring err;
        auto p2 = oel::saves::latest_slot_path(g.save_dir, L"00000000000000000002");
        auto p3 = oel::saves::latest_slot_path(g.save_dir, L"00000000000000000003");
        auto p4 = oel::saves::latest_slot_path(g.save_dir, L"00000000000000000004");
        if (!p2.empty()) g.has_s2 = g.s2.load(2, p2, err);
        if (!p3.empty()) g.has_s3 = g.s3.load(3, p3, err);
        if (!p4.empty()) g.has_s4 = g.s4.load(4, p4, err);
    }
    for (size_t i = 0; i < g.save_fields.size(); i++) {
        const auto& f = g.save_fields[i];
        bool has = (f.slot == 2 && g.has_s2) || (f.slot == 3 && g.has_s3) || (f.slot == 4 && g.has_s4);
        if (has) {
            const auto& sl = (f.slot == 2) ? g.s2 : (f.slot == 3 ? g.s3 : g.s4);
            g.save_vals[i] = sl.get_field(f);
            g.save_loaded[i] = true;
        }
    }
    rebuild_field_filter();
    g.backups = oel::saves::list_backups(g.settings->tus_root());
}

void run_unlock(int kind) {
    if (g.save_dir.empty()) { show_toast(L"未找到存档目录，请先选择玩家存档目录", true); return; }
    auto p3 = oel::saves::latest_slot_path(g.save_dir, L"00000000000000000003");
    if (p3.empty()) { show_toast(L"未找到 Slot 3 存档备份", true); return; }
    oel::saves::SaveSlot s3; std::wstring err;
    if (!s3.load(3, p3, err)) { show_toast(err, true); return; }
    auto run_set = [&](bool apply) {
        oel::saves::UnlockResult tot;
        auto add = [&](const oel::saves::UnlockResult& r) { tot.granted += r.granted; tot.skipped += r.skipped; };
        if (kind == 0) add(oel::saves::apply_aircraft(s3.data, apply));
        if (kind == 1 || kind == 5) add(oel::saves::apply_list(s3.data, oel::unlock_data::SKIN_BUF_OFFSET, oel::unlock_data::SKIN_BUF_SLOTS, oel::unlock_data::SKIN_IDS, oel::unlock_data::SKIN_IDS_COUNT, apply));
        if (kind == 2 || kind == 5) add(oel::saves::apply_list(s3.data, oel::unlock_data::EMBLEM_BUF_OFFSET, oel::unlock_data::EMBLEM_BUF_SLOTS, oel::unlock_data::EMBLEM_IDS, oel::unlock_data::EMBLEM_IDS_COUNT, apply));
        if (kind == 3 || kind == 5) add(oel::saves::apply_list(s3.data, oel::unlock_data::NICKNAME_BUF_OFFSET, oel::unlock_data::NICKNAME_BUF_SLOTS, oel::unlock_data::NICKNAME_IDS, oel::unlock_data::NICKNAME_IDS_COUNT, apply));
        if (kind == 4 || kind == 5) add(oel::saves::apply_list(s3.data, oel::unlock_data::RADIO_BUF_OFFSET, oel::unlock_data::RADIO_BUF_SLOTS, oel::unlock_data::RADIO_IDS, oel::unlock_data::RADIO_IDS_COUNT, apply));
        return tot;
    };
    auto prev = run_set(false);
    if (prev.granted == 0) { show_toast(L"该组内容已全部拥有"); return; }
    std::wstring q = L"将解锁 " + std::to_wstring(prev.granted) + L" 项（跳过已拥有 " + std::to_wstring(prev.skipped) + L" 项），是否继续？";
    if (MessageBoxW(g.hwnd, q.c_str(), L"确认解锁", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    oel::saves::ensure_unlock_snapshot(g.save_dir, p3, "hud-launcher");
    run_set(true);
    if (!s3.save_and_stage(err)) { show_toast(err, true); return; }
    load_saves_data();
    show_toast(L"解锁完成，已暂存恢复哨兵");
}

void build_pages() {
    g.pages.clear();

    // ==================== 0. Graphics (画面设置) ====================
    {
        PageDef p{L"画面设置", {}};
        p.rows.push_back({
            L"显示模式 (Display)",
            L"选择窗口模式 (Window) 或无边框全屏 (Full Screen)。\n对应 [Video] WindowMode。",
            RowKind::Cycle,
            []() -> std::wstring {
                return oel::util::iequals(cfg_get("Video", "WindowMode", "borderless"), "windowed") ? L"Window" : L"Full Screen";
            },
            [](int) {
                bool is_win = oel::util::iequals(cfg_get("Video", "WindowMode", "borderless"), "windowed");
                cfg_set("Video", "WindowMode", is_win ? "borderless" : "windowed");
            }
        });
        p.rows.push_back({
            L"垂直同步 (Vertical Sync)",
            L"等待显示器刷新以消除撕裂；关闭可降低输入延迟。\nmailbox = Off / fifo = On / immediate = Off (Tearing)。",
            RowKind::Cycle,
            []() -> std::wstring {
                auto v = oel::util::to_lower(cfg_get("Video", "Present", "mailbox"));
                if (v == "fifo") return L"On (fifo)";
                if (v == "immediate") return L"Off (Tearing)";
                return L"Off (mailbox)";
            },
            [](int dir) {
                static const char* vals[] = {"mailbox", "fifo", "immediate"};
                auto v = oel::util::to_lower(cfg_get("Video", "Present", "mailbox"));
                int i = (v == "fifo") ? 1 : (v == "immediate" ? 2 : 0);
                i = (i + dir + 3) % 3;
                cfg_set("Video", "Present", vals[i]);
            }
        });
        p.rows.push_back({
            L"分辨率 (Resolution)",
            L"设置游戏内部渲染分辨率（基于 1280 x 720 缩放，0.5x–3.0x）。\n低于 1280 x 720 仅降低 3D 场景，文字与 HUD 保持锐利。",
            RowKind::Cycle,
            []() -> std::wstring { return cur_res_label(); },
            [](int dir) {
                double val = cur_render_scale();
                int idx = 2;
                double best = 99.0;
                for (int i = 0; i < RES_COUNT; i++) {
                    double d = std::abs(val - RES_PRESETS[i].val / 1000.0);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, RES_COUNT - 1);
                cfg_set("Video", "RenderScale", RES_PRESETS[idx].cfg);
            }
        });
        p.rows.push_back({
            L"帧率上限 (Frame Rate Limit)",
            L"整数范围 30–240 FPS；30 为原生帧步调。\n从 30 切换至更高帧率或切回 30 需要重启游戏。",
            RowKind::Cycle,
            []() -> std::wstring {
                if (g.settings->fps_follow_monitor) return L"跟随显示器";
                return oel::util::to_wide(cfg_get("Video", "FrameRateLimit", "60"));
            },
            [](int dir) {
                g.settings->fps_follow_monitor = false;
                g.settings->save();
                int cur = 60;
                try { cur = std::stoi(cfg_get("Video", "FrameRateLimit", "60")); } catch (...) {}
                int idx = 0;
                int best = 9999;
                for (int i = 0; i < FPS_COUNT; i++) {
                    int d = std::abs(cur - FPS_PRESETS[i]);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, FPS_COUNT - 1);
                cfg_set("Video", "FrameRateLimit", std::to_string(FPS_PRESETS[idx]));
            }
        });
        p.rows.push_back({
            L"帧率跟随显示器",
            L"开启后，启动游戏时自动将 FrameRateLimit 设为当前显示器刷新率（限 30–240）。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->fps_follow_monitor ? L"On" : L"Off"; },
            [](int) { g.settings->fps_follow_monitor = !g.settings->fps_follow_monitor; g.settings->save(); }
        });
        p.rows.push_back({
            L"各向异性过滤 (AF)",
            L"范围 1（关闭）–16；数值越高，低角度观看地面纹理越清晰。\n对应 [Video] AnisotropicFiltering。",
            RowKind::Cycle,
            []() -> std::wstring {
                int af = 1;
                try { af = std::stoi(cfg_get("Video", "AnisotropicFiltering", "1")); } catch (...) {}
                return af <= 1 ? L"Off" : (std::to_wstring(af) + L"x");
            },
            [](int dir) {
                int af = 1;
                try { af = std::stoi(cfg_get("Video", "AnisotropicFiltering", "1")); } catch (...) {}
                int idx = 0;
                for (int i = 0; i < AF_COUNT; i++) if (AF_PRESETS[i] == af) idx = i;
                idx = std::clamp(idx + dir, 0, AF_COUNT - 1);
                cfg_set("Video", "AnisotropicFiltering", std::to_string(AF_PRESETS[idx]));
            }
        });
        p.rows.push_back({
            L"显示帧率 (Show Frame Rate)",
            L"在游戏窗口右上角显示实时 FPS。\n对应 [Video] ShowFps。",
            RowKind::Cycle,
            []() -> std::wstring { return cfg_get("Video", "ShowFps", "0") == "1" ? L"On" : L"Off"; },
            [](int) { cfg_set("Video", "ShowFps", cfg_get("Video", "ShowFps", "0") == "1" ? "0" : "1"); }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 1. VR 设置 ====================
    {
        PageDef p{L"VR 设置", {}};
        p.rows.push_back({
            L"VR 模式 (VR Mode)",
            L"通过 OpenXR 在 VR 头显中游玩；修改后需重启游戏。\n内部渲染目标跟随 [画面设置] 分辨率，头显每眼尺寸由 OpenXR 决定。",
            RowKind::Cycle,
            []() -> std::wstring { return cfg_get("VR", "Enabled", "0") == "1" ? L"On" : L"Off"; },
            [](int) { cfg_set("VR", "Enabled", cfg_get("VR", "Enabled", "0") == "1" ? "0" : "1"); }
        });
        p.rows.push_back({
            L"视角模式 (View)",
            L"Immersive：身处座舱场景中随头部自由转动。\nScreen：在眼前大型 3D 巨幕上游戏。",
            RowKind::Cycle,
            []() -> std::wstring {
                return oel::util::iequals(cfg_get("VR", "View", "immersive"), "screen") ? L"Screen" : L"Immersive";
            },
            [](int) {
                bool is_scr = oel::util::iequals(cfg_get("VR", "View", "immersive"), "screen");
                cfg_set("VR", "View", is_scr ? "immersive" : "screen");
            }
        });
        p.rows.push_back({
            L"世界比例 (World Scale)",
            L"范围 0.25–4.0（25%–400%）。\n数值越低，世界看起来越小、立体纵深感越强。",
            RowKind::Cycle,
            []() -> std::wstring {
                double v = 1.0;
                try { v = std::stod(cfg_get("VR", "WorldScale", "1.0")); } catch (...) {}
                return std::to_wstring((int)std::round(v * 100.0)) + L"%";
            },
            [](int dir) {
                double v = 1.0;
                try { v = std::stod(cfg_get("VR", "WorldScale", "1.0")); } catch (...) {}
                int idx = 3; double best = 99;
                for (int i = 0; i < VR_SCALE_COUNT; i++) {
                    double d = std::abs(v - VR_SCALE_PRESETS[i]);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, VR_SCALE_COUNT - 1);
                cfg_set("VR", "WorldScale", oel::util::fmt_float(VR_SCALE_PRESETS[idx]));
            }
        });
        p.rows.push_back({
            L"HUD 距离 (HUD Distance)",
            L"HUD、菜单与巨幕距离（米），范围 1–50 m，默认 10 m。",
            RowKind::Cycle,
            []() -> std::wstring {
                double v = 10.0;
                try { v = std::stod(cfg_get("VR", "HudDistance", "10")); } catch (...) {}
                return oel::util::to_wide(oel::util::fmt_float(v)) + L" m";
            },
            [](int dir) {
                double v = 10.0;
                try { v = std::stod(cfg_get("VR", "HudDistance", "10")); } catch (...) {}
                int idx = 3; double best = 999;
                for (int i = 0; i < VR_DIST_COUNT; i++) {
                    double d = std::abs(v - VR_DIST_PRESETS[i]);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, VR_DIST_COUNT - 1);
                cfg_set("VR", "HudDistance", oel::util::fmt_float(VR_DIST_PRESETS[idx]));
            }
        });
        p.rows.push_back({
            L"HUD 大小 (HUD Size)",
            L"HUD、菜单与巨幕缩放比例，范围 0.5–2.0（50%–200%）。\n任何大小下目标锁定框都会准确贴合目标。",
            RowKind::Cycle,
            []() -> std::wstring {
                double v = 1.0;
                try { v = std::stod(cfg_get("VR", "HudSize", "1.0")); } catch (...) {}
                return std::to_wstring((int)std::round(v * 100.0)) + L"%";
            },
            [](int dir) {
                double v = 1.0;
                try { v = std::stod(cfg_get("VR", "HudSize", "1.0")); } catch (...) {}
                int idx = 5; double best = 99;
                for (int i = 0; i < VR_SIZE_COUNT; i++) {
                    double d = std::abs(v - VR_SIZE_PRESETS[i]);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, VR_SIZE_COUNT - 1);
                cfg_set("VR", "HudSize", oel::util::fmt_float(VR_SIZE_PRESETS[idx]));
            }
        });
        p.rows.push_back({
            L"内部渲染分辨率",
            L"VR 渲染目标直接跟随 [画面设置] 分辨率。\n点击按 [←/→] 或 [Enter] 切换分辨率。",
            RowKind::Cycle,
            []() -> std::wstring { return cur_res_label(); },
            [](int dir) {
                double val = cur_render_scale();
                int idx = 2; double best = 99;
                for (int i = 0; i < RES_COUNT; i++) {
                    double d = std::abs(val - RES_PRESETS[i].val / 1000.0);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, RES_COUNT - 1);
                cfg_set("Video", "RenderScale", RES_PRESETS[idx].cfg);
            }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 2. 路径与 N2N ====================
    {
        PageDef p{L"路径与 N2N", {}};
        p.rows.push_back({
            L"游戏目录 (game.exe)",
            L"点击或按 Enter 选择包含 game.exe 的目录；移动文件夹后可随时修改。",
            RowKind::Action,
            []() -> std::wstring { return fs::path(g.settings->game_dir).filename().wstring(); },
            nullptr,
            []() {
                auto d = oel::util::browse_folder(g.hwnd, L"选择游戏目录（包含 game.exe）", g.settings->game_dir);
                if (!d.empty()) {
                    g.settings->game_dir = d;
                    g.settings->save();
                    refresh_cached_status();
                    refresh_fw_async();
                    show_toast(L"已更新游戏目录");
                }
            }
        });
        p.rows.push_back({
            L"N2N 目录 (edge.exe)",
            L"点击或按 Enter 选择 N2N 客户端根目录（包含 Client\\edge.exe）。",
            RowKind::Action,
            []() -> std::wstring { return fs::path(g.settings->n2n_dir).filename().wstring(); },
            nullptr,
            []() {
                auto d = oel::util::browse_folder(g.hwnd, L"选择 N2N 目录", g.settings->n2n_dir);
                if (!d.empty()) {
                    g.settings->n2n_dir = d;
                    g.settings->save();
                    refresh_cached_status();
                    show_toast(L"已更新 N2N 目录");
                }
            }
        });
        p.rows.push_back({
            L"启动前自动启动 N2N",
            L"开启后点击主页「开始游戏」会先以单次 UAC 托管启动 N2N edge.exe。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->n2n_enabled ? L"On" : L"Off"; },
            [](int) { g.settings->n2n_enabled = !g.settings->n2n_enabled; g.settings->save(); }
        });
        p.rows.push_back({
            L"N2N 配置文件",
            L"自动扫描 N2N 目录下 Client\\*.conf。\n使用 ←/→ 切换 KCP/TCP/本地等连接方式。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->n2n_conf; },
            [](int dir) {
                auto profs = oel::n2n::list_profiles(g.settings->n2n_conf_dir());
                if (profs.empty()) return;
                int idx = 0;
                for (size_t i = 0; i < profs.size(); i++)
                    if (oel::util::iequals_w(profs[i].name, g.settings->n2n_conf)) idx = (int)i;
                idx = (idx + dir + (int)profs.size()) % (int)profs.size();
                g.settings->n2n_conf = profs[(size_t)idx].name;
                g.settings->save();
            }
        });
        p.rows.push_back({
            L"等待虚拟网卡就绪",
            L"启动 N2N 后等待 ACI-CN-N2N 虚拟网卡分配 IPv4 再启动游戏。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->n2n_wait_ready ? L"On" : L"Off"; },
            [](int) { g.settings->n2n_wait_ready = !g.settings->n2n_wait_ready; g.settings->save(); }
        });
        p.rows.push_back({
            L"等待超时时间",
            L"等待 N2N 虚拟网卡就绪的最长秒数（范围 2–60 秒）。",
            RowKind::Cycle,
            []() -> std::wstring { return std::to_wstring(g.settings->n2n_wait_timeout) + L" s"; },
            [](int dir) {
                g.settings->n2n_wait_timeout = std::clamp(g.settings->n2n_wait_timeout + dir * 2, 2, 60);
                g.settings->save();
            }
        });
        p.rows.push_back({
            L"自动绑定 N2N IP",
            L"就绪后自动将 [RPCN] BindAddress 写入为 N2N 虚拟网卡 IPv4。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->n2n_auto_bind ? L"On" : L"Off"; },
            [](int) { g.settings->n2n_auto_bind = !g.settings->n2n_auto_bind; g.settings->save(); }
        });
        p.rows.push_back({
            L"最小化 N2N 控制台",
            L"启动 edge.exe 时将其控制台窗口最小化到任务栏。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->n2n_minimized ? L"On" : L"Off"; },
            [](int) { g.settings->n2n_minimized = !g.settings->n2n_minimized; g.settings->save(); }
        });
        p.rows.push_back({
            L"退出游戏时停止 N2N",
            L"通过同一管理员会话的令牌文件通知助手退出，零二次 UAC。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->n2n_stop_on_exit ? L"On" : L"Off"; },
            [](int) { g.settings->n2n_stop_on_exit = !g.settings->n2n_stop_on_exit; g.settings->save(); }
        });
        p.rows.push_back({
            L"手动启动 / 停止 N2N",
            L"立即启动 N2N edge.exe（未运行时）或安全停止（运行中，零二次 UAC）。",
            RowKind::Action,
            []() -> std::wstring { return g.n2n_running ? L"停止 N2N" : L"启动 N2N"; },
            nullptr,
            []() {
                if (oel::n2n::is_running()) {
                    auto r = oel::n2n::stop_n2n(false);
                    if (r == oel::n2n::StopResult::NeedElevation) {
                        if (MessageBoxW(g.hwnd, L"该 edge.exe 非本启动器托管，强制结束会弹 taskkill UAC。\n是否继续？",
                                        L"停止 N2N", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                            oel::n2n::stop_n2n(true);
                        }
                    } else show_toast(L"已停止 N2N");
                } else {
                    auto edge = g.settings->n2n_edge_exe();
                    auto conf = oel::n2n::resolve_conf(g.settings->n2n_conf_dir(), g.settings->n2n_conf);
                    auto r = oel::n2n::launch_elevated(edge, conf, g.settings->n2n_dir, g.settings->n2n_minimized);
                    if (r == oel::n2n::LaunchResult::Granted) show_toast(L"已启动 N2N");
                    else if (r == oel::n2n::LaunchResult::Failed) show_toast(L"启动 N2N 失败，请检查路径", true);
                }
                refresh_cached_status();
            }
        });
        p.rows.push_back({
            L"主页窗口缩放比例",
            L"启动器主页相对屏幕分辨率的缩放百分比（40%–90%，默认 60%，保持 16:9）。\n支持滚轮或 ←/→ 实时调整。",
            RowKind::Cycle,
            []() -> std::wstring {
                int p = g.settings->window_scale_pct;
                return std::to_wstring(p) + (p == 60 ? L"% (默认)" : L"%");
            },
            [](int dir) {
                int idx = 4; int best = 99;
                for (int i = 0; i < SCALE_PCT_COUNT; i++) {
                    int d = std::abs(g.settings->window_scale_pct - SCALE_PCT_PRESETS[i]);
                    if (d < best) { best = d; idx = i; }
                }
                idx = std::clamp(idx + dir, 0, SCALE_PCT_COUNT - 1);
                g.settings->window_scale_pct = SCALE_PCT_PRESETS[idx];
                g.settings->save();
                PostMessageW(g.hwnd, WM_APP_SCALE_CHANGED, 0, 0);
            }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 3. 联机与系统 ====================
    {
        PageDef p{L"联机与系统", {}};
        p.rows.push_back({
            L"临时离线模式",
            L"开启后仅在启动游戏期间置空 Host/Url，游戏退出后自动恢复原配置。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->offline_mode ? L"On" : L"Off"; },
            [](int) { g.settings->offline_mode = !g.settings->offline_mode; g.settings->save(); }
        });
        p.rows.push_back({
            L"RPCN Host",
            L"RPCN 服务器域名或 IP；留空则为离线模式。点击/Enter 可编辑。",
            RowKind::Text,
            []() -> std::wstring { auto v = cfg_get("RPCN", "Host"); return v.empty() ? L"（空/离线）" : oel::util::to_wide(v); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "Host", oel::util::to_utf8(oel::util::trim_w(s))); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Host")); }
        });
        p.rows.push_back({
            L"RPCN Port",
            L"RPCN TCP 端口（1–65535，默认 31313）。点击/Enter 可编辑。",
            RowKind::Text,
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Port", "31313")); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring& err) {
                int port = 31313;
                if (!parse_strict_int(s, 1, 65535, port)) { err = L"Port 须为 1–65535 的整数"; return false; }
                return cfg_set("RPCN", "Port", std::to_string(port));
            }
        });
        p.rows.push_back({
            L"UDP 3658 绑定网卡",
            L"[RPCN] BindAddress；留空自动跟随 RPCN 连接。使用 ←/→ 在本机网卡间切换。",
            RowKind::Cycle,
            []() -> std::wstring { auto v = cfg_get("RPCN", "BindAddress"); return v.empty() ? L"Auto" : oel::util::to_wide(v); },
            [](int dir) {
                auto ads = oel::net::list_adapters();
                std::vector<std::string> opts = {""};
                for (const auto& a : ads) opts.push_back(oel::util::to_utf8(a.ip));
                auto cur = cfg_get("RPCN", "BindAddress");
                int idx = 0;
                for (size_t i = 0; i < opts.size(); i++) if (opts[i] == cur) idx = (int)i;
                idx = (idx + dir + (int)opts.size()) % (int)opts.size();
                cfg_set("RPCN", "BindAddress", opts[(size_t)idx]);
            }
        });
        p.rows.push_back({
            L"RPCN 账号 (NpId)",
            L"你的 RPCN 登录用户名。点击/Enter 可编辑。",
            RowKind::Text,
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "NpId")); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "NpId", oel::util::to_utf8(oel::util::trim_w(s))); }
        });
        p.rows.push_back({
            L"RPCN 密码 (Password)",
            L"RPCN 原始明文密码（config.ini 明文保存）。点击/Enter 可重新输入。",
            RowKind::Password,
            []() -> std::wstring { return cfg_get("RPCN", "Password").empty() ? L"（未设置）" : L"••••••••"; },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "Password", oel::util::to_utf8(s)); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Password")); }
        });
        p.rows.push_back({
            L"RPCN Token",
            L"服务器要求的 RPCN 令牌。点击/Enter 可编辑。",
            RowKind::Text,
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Token")); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "Token", oel::util::to_utf8(oel::util::trim_w(s))); }
        });
        p.rows.push_back({
            L"证书指纹 (CertSha256)",
            L"可选。须留空（自动信任）或恰好 64 位十六进制字符。",
            RowKind::Text,
            []() -> std::wstring {
                auto v = cfg_get("RPCN", "CertSha256");
                return v.empty() ? L"（自动）" : oel::util::to_wide(v.substr(0, std::min<size_t>(16, v.size())) + (v.size() > 16 ? "..." : ""));
            },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring& err) {
                auto t = oel::util::trim_w(s);
                if (!is_valid_sha256_hex(t)) { err = L"CertSha256 须留空或为 64 位十六进制字符"; return false; }
                return cfg_set("RPCN", "CertSha256", oel::util::to_utf8(t));
            },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "CertSha256")); }
        });
        p.rows.push_back({
            L"GameServer Url",
            L"游戏后端 HTTP/HTTPS 地址（留空使用内置离线响应）。",
            RowKind::Text,
            []() -> std::wstring { auto v = cfg_get("GameServer", "Url"); return v.empty() ? L"（空/离线）" : oel::util::to_wide(v); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("GameServer", "Url", oel::util::to_utf8(oel::util::trim_w(s))); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("GameServer", "Url")); }
        });
        p.rows.push_back({
            L"使用系统代理",
            L"对应 [GameServer] UseSystemProxy；开启后使用 Windows 代理（重启生效）。",
            RowKind::Cycle,
            []() -> std::wstring { return cfg_get("GameServer", "UseSystemProxy", "0") == "1" ? L"On" : L"Off"; },
            [](int) { cfg_set("GameServer", "UseSystemProxy", cfg_get("GameServer", "UseSystemProxy", "0") == "1" ? "0" : "1"); }
        });
        p.rows.push_back({
            L"系统语言 (Language)",
            L"PS3 系统语言（仅支持 config.ini 中列出的 20 种语言标签，未知回退 en-US）。",
            RowKind::Cycle,
            []() -> std::wstring {
                auto cur = cfg_get("System", "Language", "en-US");
                for (const auto& l : LANGS) if (oel::util::iequals(cur, l.tag)) return l.label;
                return L"en-US (英语-美)";
            },
            [](int dir) {
                auto cur = cfg_get("System", "Language", "en-US");
                int idx = 1;
                for (int i = 0; i < LANG_COUNT; i++) if (oel::util::iequals(cur, LANGS[i].tag)) idx = i;
                idx = (idx + dir + LANG_COUNT) % LANG_COUNT;
                cfg_set("System", "Language", LANGS[idx].tag);
            }
        });
        p.rows.push_back({
            L"主音量 (Volume)",
            L"音频输出音量，范围 0.0–2.0（默认 1.0）。",
            RowKind::Cycle,
            []() -> std::wstring {
                double v = 1.0;
                try { v = std::stod(cfg_get("Audio", "Volume", "1.0")); } catch (...) {}
                return std::to_wstring((int)std::round(v * 100.0)) + L"%";
            },
            [](int dir) {
                double v = 1.0;
                try { v = std::stod(cfg_get("Audio", "Volume", "1.0")); } catch (...) {}
                v = std::clamp(std::round((v + dir * 0.1) * 10.0) / 10.0, 0.0, 2.0);
                cfg_set("Audio", "Volume", oel::util::fmt_float(v));
            }
        });
        p.rows.push_back({
            L"仅前台响应手柄",
            L"对应 [Input] GamepadForegroundOnly；1 = 需窗口聚焦，0 = 允许后台手柄输入。",
            RowKind::Cycle,
            []() -> std::wstring { return cfg_get("Input", "GamepadForegroundOnly", "1") != "0" ? L"On" : L"Off"; },
            [](int) { cfg_set("Input", "GamepadForegroundOnly", cfg_get("Input", "GamepadForegroundOnly", "1") != "0" ? "0" : "1"); }
        });
        p.rows.push_back({
            L"燃油补丁 (Fuel)",
            L"离线每次补给的出击燃料数（≥ 0，设为 0 关闭离线燃油补丁）。\n支持滚轮/←→ 增减，或点击/Enter 直接输入。",
            RowKind::Text,
            []() -> std::wstring { return oel::util::to_wide(cfg_get("Game", "Fuel", "6")); },
            [](int dir) {
                int cur = 6;
                try { cur = std::stoi(cfg_get("Game", "Fuel", "6")); } catch (...) {}
                cur = std::clamp(cur + dir, 0, 9999);
                cfg_set("Game", "Fuel", std::to_string(cur));
            },
            nullptr,
            [](const std::wstring& s, std::wstring& err) {
                int f = 6;
                if (!parse_strict_int(s, 0, 9999, f)) { err = L"Fuel 须为 ≥ 0 的整数"; return false; }
                return cfg_set("Game", "Fuel", std::to_string(f));
            }
        });
        p.rows.push_back({
            L"自定义 UsrDir / Eboot / TssDir",
            L"留空则使用默认 game\\USRDIR、game\\EBOOT.ELF、game\\tss。\n点击打开 config.ini 可直接修改这三个路径。",
            RowKind::Action,
            []() -> std::wstring { return L"打开 config.ini"; },
            nullptr,
            []() { oel::util::shell_open(g.settings->config_ini().wstring()); }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 4. TSS 与校验 ====================
    {
        PageDef p{L"TSS 与校验", {}};
        p.rows.push_back({
            L"查看 TSS 文件状态",
            L"展开 16 个 TSS 文件列表（0..14 基础文件 + 可选 Slot 15 覆盖层）。",
            RowKind::Action,
            []() -> std::wstring {
                return std::to_wstring(g.tss_base) + L"/15" + (g.tss_overlay ? L" (+15)" : L"");
            },
            nullptr,
            []() { refresh_cached_status(); g.sub = SubView::TssList; g.sub_sel = 0; g.sub_scroll = 0; }
        });
        p.rows.push_back({
            L"从文件夹导入 TSS...",
            L"复制指定目录中的所有 NPWR04428_00-*.tss 到当前游戏 TSS 目录。",
            RowKind::Action,
            []() -> std::wstring { return L"浏览..."; },
            nullptr,
            []() {
                auto src = oel::util::browse_folder(g.hwnd, L"选择包含 NPWR04428_00-*.tss 的文件夹");
                if (!src.empty()) {
                    IniFile cfg(g.settings->config_ini());
                    int n = oel::tss::copy_from_folder(src, g.settings->resolve_tss_dir(cfg));
                    refresh_cached_status();
                    show_toast(L"已导入 " + std::to_wstring(n) + L" 个 TSS 文件");
                }
            }
        });
        p.rows.push_back({
            L"下载缺失的 TSS",
            L"使用 [杂项与更新] 中配置的 TSS 下载 URL 通过 WinHTTP 下载缺失基础文件。",
            RowKind::Action,
            []() -> std::wstring { return g.downloading ? L"下载中..." : L"开始下载"; },
            nullptr,
            []() {
                if (g.downloading) return;
                if (g.settings->tss_download_url.empty()) { show_toast(L"请先在 [杂项与更新] 填写 TSS 下载 URL", true); return; }
                g.downloading = true;
                IniFile cfg(g.settings->config_ini());
                fs::path dst = g.settings->resolve_tss_dir(cfg);
                std::wstring url = g.settings->tss_download_url;
                HWND hw = g.hwnd;
                std::thread([hw, url, dst]() {
                    auto errs = oel::tss::download_missing(url, dst);
                    auto* msg = new std::wstring(errs.empty() ? L"缺失 TSS 已全部下载" : (L"部分失败：" + errs[0]));
                    PostMessageW(hw, WM_APP_TSS_DL_DONE, errs.empty() ? 1 : 0, (LPARAM)msg);
                }).detach();
                show_toast(L"正在后台下载缺失 TSS...");
            }
        });
        p.rows.push_back({
            L"校验游戏文件 (SHA-256)",
            L"基于 OEL NPUB31347 2.11 清单校验 EBOOT.ELF 与 USRDIR 全部 16 个文件。",
            RowKind::Action,
            []() -> std::wstring {
                if (g.verifying) return g.verify_progress_txt.empty() ? L"校验中..." : g.verify_progress_txt;
                if (g.has_verify_report) return g.verify_report.all_ok ? L"全部通过" : L"存在异常";
                return L"开始校验";
            },
            nullptr,
            []() {
                if (g.verifying) return;
                g.verifying = true;
                g.verify_progress_txt = L"准备中...";
                IniFile cfg(g.settings->config_ini());
                fs::path usr = g.settings->resolve_usrdir(cfg);
                fs::path ebt = g.settings->resolve_eboot(cfg);
                HWND hw = g.hwnd;
                std::thread([hw, usr, ebt]() {
                    auto* rep = new oel::verify::Report(oel::verify::run_verify(usr, ebt, [hw](int c, int t) {
                        PostMessageW(hw, WM_APP_VERIFY_PROGRESS, c, t);
                    }));
                    PostMessageW(hw, WM_APP_VERIFY_DONE, 0, (LPARAM)rep);
                }).detach();
                show_toast(L"正在进行 BCrypt SHA-256 校验...");
            }
        });
        p.rows.push_back({
            L"查看校验报告",
            L"查看最近一次 SHA-256 文件校验的详细结果列表。",
            RowKind::Action,
            []() -> std::wstring { return g.has_verify_report ? L"展开报告" : L"（暂无）"; },
            nullptr,
            []() {
                if (!g.has_verify_report) { show_toast(L"请先执行一次校验"); return; }
                g.sub = SubView::VerifyReport; g.sub_sel = 0; g.sub_scroll = 0;
            }
        });
        p.rows.push_back({
            L"Windows 防火墙预检",
            L"检测 game.exe 是否被 Windows 防火墙拦截入站联机（UDP 3658）。\n若未放行，点击下方按钮可一键提权修复。",
            RowKind::Action,
            []() -> std::wstring { return g.fw_state_txt; },
            nullptr,
            []() { refresh_fw_async(); show_toast(L"已刷新防火墙检测状态"); }
        });
        p.rows.push_back({
            L"一键放行 game.exe",
            L"清除针对 game.exe 的 Block 规则并添加入站 Allow（需要一次 UAC）。",
            RowKind::Action,
            []() -> std::wstring { return g.fw_ok ? L"已放行" : L"立即修复"; },
            nullptr,
            []() {
                if (oel::firewall::repair(g.settings->game_exe())) show_toast(L"防火墙规则已添加");
                else show_toast(L"未完成防火墙修改", true);
                refresh_fw_async();
            }
        });
        p.rows.push_back({
            L"打开 TSS 目录",
            L"在资源管理器中打开当前游戏使用的 TSS 文件夹。",
            RowKind::Action,
            []() -> std::wstring { return L"打开"; },
            nullptr,
            []() {
                IniFile cfg(g.settings->config_ini());
                oel::util::shell_open(g.settings->resolve_tss_dir(cfg).wstring());
            }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 5. 存档工具 ====================
    {
        PageDef p{L"存档工具", {}};
        p.rows.push_back({
            L"TUS 根目录",
            L"Recomp 本身使用 RPCN 云端存档；此处可指向 RPCS3\\portable\\tus 或本地 .tdt 目录。",
            RowKind::Action,
            []() -> std::wstring { return g.settings->save_tus_root.empty() ? L"（默认游戏\\tus）" : fs::path(g.settings->save_tus_root).filename().wstring(); },
            nullptr,
            []() {
                auto d = oel::util::browse_folder(g.hwnd, L"选择 TUS 根目录", g.settings->tus_root().wstring());
                if (!d.empty()) { g.settings->save_tus_root = d; g.settings->save(); load_saves_data(); show_toast(L"已更新 TUS 目录"); }
            }
        });
        p.rows.push_back({
            L"选择玩家存档目录...",
            L"选择包含 backups\\ 的玩家目录，读取 Slot 2 / 3 / 4 本地备份。",
            RowKind::Action,
            []() -> std::wstring { return g.save_dir.empty() ? L"未找到" : fs::path(g.save_dir).filename().wstring(); },
            nullptr,
            []() {
                auto d = oel::util::browse_folder(g.hwnd, L"选择包含 backups\\ 的玩家存档目录", g.save_dir);
                if (!d.empty()) { g.save_dir = d; g.settings->save_editor_folder = d; g.settings->save(); load_saves_data(); show_toast(L"已加载存档目录"); }
            }
        });
        p.rows.push_back({
            L"可扩展字段表 (save_fields.ini)",
            L"展开全部可编辑字段（已支持搜索与 479+ 项大表滚动）；\n编辑 save_fields.ini 即可免编译新增字段。",
            RowKind::Action,
            []() -> std::wstring { return std::to_wstring(g.save_fields.size()) + L" 项"; },
            nullptr,
            []() { load_saves_data(); g.sub = SubView::SaveFields; g.sub_sel = 0; g.sub_scroll = 0; }
        });
        p.rows.push_back({
            L"编辑 / 重载 save_fields.ini",
            L"使用默认编辑器打开同目录下的 save_fields.ini。",
            RowKind::Action,
            []() -> std::wstring { return L"打开文件"; },
            nullptr,
            []() {
                fs::path fp = oel::saves::fields_config_path();
                if (!oel::util::safe_is_file(fp)) oel::saves::write_default_fields_ini(fp);
                oel::util::shell_open(fp.wstring());
            }
        });
        p.rows.push_back({
            L"重置 Penalty Rank → 0",
            L"将 Slot 4 惩罚等级清零并暂存 .tdt.restore。",
            RowKind::Action,
            []() -> std::wstring { return g.has_s4 ? std::to_wstring(g.s4.get_u32_at(0x0040)) : L"--"; },
            nullptr,
            []() {
                if (!g.has_s4) { show_toast(L"未加载 Slot 4 存档", true); return; }
                g.s4.set_u32_at(0x0040, 0);
                std::wstring e;
                if (g.s4.save_and_stage(e)) { load_saves_data(); show_toast(L"Penalty Rank 已重置为 0"); }
                else show_toast(e, true);
            }
        });
        p.rows.push_back({
            L"恢复 Co-Op 匹配率 → 1550",
            L"将 Slot 3 合作匹配率恢复至解锁 HARD 合作任务所需的 1550。",
            RowKind::Action,
            []() -> std::wstring { return g.has_s3 ? std::to_wstring(g.s3.get_coop_rate()) : L"--"; },
            nullptr,
            []() {
                if (!g.has_s3) { show_toast(L"未加载 Slot 3 存档", true); return; }
                g.s3.set_coop_rate(oel::saves::COOP_RATE_FLOOR);
                std::wstring e;
                if (g.s3.save_and_stage(e)) { load_saves_data(); show_toast(L"Co-Op Matching Rate 已设为 1550"); }
                else show_toast(e, true);
            }
        });
        p.rows.push_back({
            L"解锁活动内容 (Slot 3)",
            L"按 ←/→ 选择分组，按 Enter 解锁（首次自动创建 .before-unlocks.json 回滚快照）。",
            RowKind::Action,
            []() -> std::wstring {
                static int grp = 0;
                static const wchar_t* names[] = {L"活动机体", L"全部涂装", L"全部徽章", L"全部昵称", L"全部无线电", L"全部自定义"};
                (void)grp;
                return names[0];
            }
        });
        // Replace placeholder with proper stateful unlock rows
        p.rows.pop_back();
        p.rows.push_back({ L"解锁活动机体",     L"解锁 10 架往期活动限定机体（Slot 3）。", RowKind::Action, [](){ return L"执行"; }, nullptr, [](){ run_unlock(0); } });
        p.rows.push_back({ L"解锁全部自定义",   L"一键解锁全部涂装、徽章、昵称与无线电（Slot 3）。", RowKind::Action, [](){ return L"执行"; }, nullptr, [](){ run_unlock(5); } });
        p.rows.push_back({ L"回滚所有解锁",     L"还原至首次解锁前保存的 .before-unlocks.json 快照。", RowKind::Action, [](){ return L"回滚"; }, nullptr, []() {
            auto snap = oel::saves::read_unlock_snapshot(g.save_dir);
            if (snap.empty() || !oel::util::safe_is_file(snap)) { show_toast(L"未找到解锁前快照", true); return; }
            if (MessageBoxW(g.hwnd, L"确定回滚到首次解锁前的快照吗？", L"确认回滚", MB_YESNO | MB_ICONWARNING) == IDYES) {
                bool ok = false; auto d = oel::util::read_file_bytes(snap, &ok);
                if (ok && oel::util::write_file_atomic(fs::path(g.save_dir) / L"00000000000000000003.tdt.restore", d.data(), d.size()))
                    show_toast(L"已暂存解锁前快照 (.tdt.restore)");
            }
        }});
        p.rows.push_back({
            L"TUS 备份与恢复",
            L"浏览所有本地 .tdt 备份并一键暂存恢复哨兵。",
            RowKind::Action,
            []() -> std::wstring { return std::to_wstring(g.backups.size()) + L" 份备份"; },
            nullptr,
            []() { load_saves_data(); g.sub = SubView::SaveBackups; g.sub_sel = 0; g.sub_scroll = 0; }
        });
        p.rows.push_back({
            L"新游戏覆盖 (New Game Override)",
            L"为 config.ini 中 NpId 的所有槽位写入空哨兵以触发新开局。",
            RowKind::Action,
            []() -> std::wstring { return L"执行"; },
            nullptr,
            []() {
                std::wstring npid = oel::util::to_wide(cfg_get("RPCN", "NpId"));
                if (npid.empty()) { show_toast(L"请先设置 [RPCN] NpId", true); return; }
                if (MessageBoxW(g.hwnd, (L"将为 " + npid + L" 创建空哨兵文件，是否继续？").c_str(), L"新游戏覆盖", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    int n = oel::saves::stage_new_game(g.settings->tus_root(), npid);
                    show_toast(L"已暂存 " + std::to_wstring(n) + L" 个槽位");
                }
            }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 6. 杂项与更新 ====================
    {
        PageDef p{L"杂项与更新", {}};
        p.rows.push_back({
            L"TSS 下载 URL",
            L"用于 [TSS 与校验] 中下载缺失的 NPWR04428_00-0..14.tss。",
            RowKind::Text,
            []() -> std::wstring { return g.settings->tss_download_url.empty() ? L"（未设置）" : g.settings->tss_download_url; },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { g.settings->tss_download_url = oel::util::trim_w(s); g.settings->save(); return true; },
            []() -> std::wstring { return g.settings->tss_download_url; }
        });
        p.rows.push_back({
            L"更新通道",
            L"选择 OEL 上游仓库检查更新的通道（稳定版 / 测试版）。",
            RowKind::Cycle,
            []() -> std::wstring { return oel::util::iequals_w(g.settings->update_channel, L"experimental") ? L"Experimental" : L"Main"; },
            [](int) {
                g.settings->update_channel = oel::util::iequals_w(g.settings->update_channel, L"experimental") ? L"main" : L"experimental";
                g.settings->save();
            }
        });
        p.rows.push_back({
            L"立即检查 OEL 上游更新",
            L"通过原生 WinHTTP 查询 GitHub Releases。",
            RowKind::Action,
            []() -> std::wstring { return g.checking_upd ? L"检查中..." : L"检查更新"; },
            nullptr,
            []() {
                if (g.checking_upd) return;
                g.checking_upd = true;
                bool exp = oel::util::iequals_w(g.settings->update_channel, L"experimental");
                HWND hw = g.hwnd;
                std::thread([hw, exp]() {
                    auto* info = new oel::updater::UpdateInfo(oel::updater::check_latest(exp));
                    PostMessageW(hw, WM_APP_UPDATE_DONE, 0, (LPARAM)info);
                }).detach();
                show_toast(L"正在检查更新...");
            }
        });
        p.rows.push_back({ L"打开游戏目录",   L"在资源管理器中打开游戏根目录。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->game_dir); } });
        p.rows.push_back({ L"打开 N2N 目录",  L"在资源管理器中打开 N2N 客户端目录。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->n2n_dir); } });
        p.rows.push_back({ L"打开 config.ini",L"用默认文本编辑器打开游戏 config.ini。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->config_ini().wstring()); } });
        p.rows.push_back({ L"打开 run.txt 日志",L"查看游戏运行日志 logs\\run.txt。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->log_path().wstring()); } });
        p.rows.push_back({ L"打开启动器目录", L"打开 OEL-Recomp-Launcher.exe 所在目录（含 launcher.ini 与 save_fields.ini）。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(oel::util::exe_dir().wstring()); } });
        g.pages.push_back(std::move(p));
    }
}

void start_inline_edit(int row_abs, const RectF& target_rc, const std::wstring& init_val, bool password) {
    cancel_inline_edit();
    g.edit_row_abs = row_abs;
    DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (password ? ES_PASSWORD : 0);
    int x = (int)std::round(target_rc.X);
    int y = (int)std::round(target_rc.Y);
    int w = std::max(60, (int)std::round(target_rc.Width));
    int h = std::max(20, (int)std::round(target_rc.Height));

    g.edit_ctrl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", init_val.c_str(), style,
                                  x, y, w, h, g.hwnd, (HMENU)(INT_PTR)IDC_INLINE_EDIT, g.hInst, nullptr);
    LOGFONTW lf{};
    lf.lfHeight = -(int)std::round(15.0f * g.s);
    lf.lfWeight = FW_NORMAL;
    wcscpy_s(lf.lfFaceName, L"Microsoft YaHei UI");
    g.edit_font = CreateFontIndirectW(&lf);
    SendMessageW(g.edit_ctrl, WM_SETFONT, (WPARAM)g.edit_font, TRUE);
    SendMessageW(g.edit_ctrl, EM_SETSEL, 0, -1);
    SetFocus(g.edit_ctrl);
}

void commit_inline_edit() {
    if (!g.edit_ctrl || g.edit_row_abs < 0) return;
    std::wstring val = oel::util::get_win_text(g.edit_ctrl);
    int idx = g.edit_row_abs;
    cancel_inline_edit();

    if (g.sub == SubView::SaveFields) {
        if (idx == -2) {
            // search box
            g.field_filter = val;
            rebuild_field_filter();
            g.sub_sel = 0; g.sub_scroll = 0;
        } else if (idx >= 0 && (size_t)idx < g.save_fields.size() && g.save_loaded[(size_t)idx]) {
            const auto& f = g.save_fields[(size_t)idx];
            int parsed = 0;
            try {
                uint32_t uv = std::min((uint32_t)std::stoul(oel::util::trim_w(val)), f.max_val);
                g.save_vals[(size_t)idx] = uv;
                if (f.slot == 2 && g.has_s2) g.s2.set_field(f, uv);
                if (f.slot == 3 && g.has_s3) g.s3.set_field(f, uv);
                if (f.slot == 4 && g.has_s4) g.s4.set_field(f, uv);
                std::wstring e;
                bool ok = (f.slot == 2 && g.has_s2) ? g.s2.save_and_stage(e)
                        : (f.slot == 3 && g.has_s3) ? g.s3.save_and_stage(e)
                        : (f.slot == 4 && g.has_s4) ? g.s4.save_and_stage(e) : false;
                if (ok) show_toast(L"已写入并暂存：" + f.label + L" = " + std::to_wstring(uv));
                else show_toast(e, true);
                (void)parsed;
            } catch (...) {
                show_toast(L"请输入有效的非负整数", true);
            }
        }
    } else if (g.page >= 0 && (size_t)g.page < g.pages.size()) {
        auto& rows = g.pages[(size_t)g.page].rows;
        if (idx >= 0 && (size_t)idx < rows.size() && rows[(size_t)idx].commit_text) {
            std::wstring err;
            if (!rows[(size_t)idx].commit_text(val, err)) {
                show_toast(err.empty() ? L"输入无效" : err, true);
            } else {
                show_toast(L"已保存到 config.ini");
            }
        }
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void draw_bullet_icon(Graphics& g, float x, float y, float sz, const Color& col) {
    Pen p(col, std::max(1.0f, sz * 0.11f));
    g.DrawRectangle(&p, x, y, sz, sz);
    PointF tri[3] = {
        PointF(x + sz * 0.30f, y + sz * 0.22f),
        PointF(x + sz * 0.78f, y + sz * 0.50f),
        PointF(x + sz * 0.30f, y + sz * 0.78f),
    };
    g.DrawPolygon(&p, tri, 3);
}

void draw_triangle(Graphics& g, float cx, float cy, float sz, bool right, const Color& col) {
    Pen p(col, std::max(1.0f, sz * 0.18f));
    PointF pts[3];
    if (right) {
        pts[0] = PointF(cx - sz * 0.38f, cy - sz * 0.58f);
        pts[1] = PointF(cx + sz * 0.44f, cy);
        pts[2] = PointF(cx - sz * 0.38f, cy + sz * 0.58f);
    } else {
        pts[0] = PointF(cx + sz * 0.38f, cy - sz * 0.58f);
        pts[1] = PointF(cx - sz * 0.44f, cy);
        pts[2] = PointF(cx + sz * 0.38f, cy + sz * 0.58f);
    }
    g.DrawPolygon(&p, pts, 3);
}

void draw_keycap(Graphics& gr, Font& font, const RectF& r, const wchar_t* label) {
    GraphicsPath path;
    float rad = 4.0f * g.s;
    float d = rad * 2;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
    SolidBrush bg(COL_KEY_BG);
    gr.FillPath(&bg, &path);
    Pen bd(COL_KEY_BORDER, 1.0f);
    gr.DrawPath(&bd, &path);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush tb(COL_TEXT_SEL);
    gr.DrawString(label, -1, &font, r, &sf, &tb);
}

void draw_panel_box(Graphics& gr, const RectF& r, const Color& fill, const Color& border_c) {
    SolidBrush sh(COL_SHADOW);
    gr.FillRectangle(&sh, r.X + 3.0f, r.Y + 3.0f, r.Width, r.Height);
    SolidBrush bg(fill);
    gr.FillRectangle(&bg, r);
    Pen bd(border_c, 1.1f);
    gr.DrawRectangle(&bd, r.X, r.Y, r.Width, r.Height);
}

void paint_subview(Graphics& gr, FontFamily& ff, float s) {
    float mx = g.rc_list_panel.X;
    float my = g.rc_list_panel.Y;
    float mw = (g.win_w - mx * 2.0f);
    float mh = g.rc_help_panel.Y - my - 14.0f * s;
    g.rc_sub_panel = RectF(mx, my, mw, mh);

    draw_panel_box(gr, g.rc_sub_panel, Color(242, 11, 22, 38), COL_BORDER);

    Font f_hdr(&ff, 16.0f * s, FontStyleBold, UnitPixel);
    Font f_row(&ff, 14.0f * s, FontStyleRegular, UnitPixel);
    Font f_key(&ff, 11.5f * s, FontStyleBold, UnitPixel);
    SolidBrush tb_hdr(COL_TEXT_HDR), tb_row(COL_TEXT), tb_sel(COL_TEXT_SEL), tb_ok(COL_GREEN), tb_err(COL_RED), tb_dim(COL_TEXT_DIM);

    std::wstring title;
    if (g.sub == SubView::TssList) title = L"[ TSS 文件列表 (0..14 基础 + Slot 15 覆盖层) ]";
    else if (g.sub == SubView::VerifyReport) title = L"[ SHA-256 校验报告 ]";
    else if (g.sub == SubView::SaveFields) title = L"[ 存档字段编辑器 — 按 Enter 编辑并写入，共 " + std::to_wstring(g.filtered_field_indices.size()) + L" 项 ]";
    else if (g.sub == SubView::SaveBackups) title = L"[ TUS 本地备份列表 — 按 Enter 暂存恢复 ]";

    gr.DrawString(title.c_str(), -1, &f_hdr, PointF(mx + 14.0f * s, my + 8.0f * s), &tb_hdr);

    // Close badge
    g.rc_sub_close = RectF(mx + mw - 102.0f * s, my + 7.0f * s, 90.0f * s, 24.0f * s);
    draw_keycap(gr, f_key, RectF(g.rc_sub_close.X, g.rc_sub_close.Y + 1.0f * s, 38.0f * s, 22.0f * s), L"Esc");
    gr.DrawString(L"返回", -1, &f_row, PointF(g.rc_sub_close.X + 44.0f * s, g.rc_sub_close.Y + 2.0f * s), &tb_hdr);

    // Optional search box for SaveFields
    float list_y = my + 38.0f * s;
    if (g.sub == SubView::SaveFields) {
        g.rc_sub_search = RectF(mx + mw - 360.0f * s, my + 6.0f * s, 240.0f * s, 25.0f * s);
        SolidBrush sbg(Color(235, 8, 16, 28));
        gr.FillRectangle(&sbg, g.rc_sub_search);
        Pen sbd(COL_BORDER, 1.0f);
        gr.DrawRectangle(&sbd, g.rc_sub_search);
        std::wstring st = g.field_filter.empty() ? L"点击搜索字段..." : (L"筛选：" + g.field_filter);
        gr.DrawString(st.c_str(), -1, &f_row, PointF(g.rc_sub_search.X + 8.0f * s, g.rc_sub_search.Y + 3.0f * s),
                      g.field_filter.empty() ? &tb_dim : &tb_sel);
    } else {
        g.rc_sub_search = RectF(0, 0, 0, 0);
    }

    Pen div(COL_BORDER_DIM, 1.0f);
    gr.DrawLine(&div, mx, list_y - 2.0f * s, mx + mw, list_y - 2.0f * s);

    int total = 0;
    if (g.sub == SubView::TssList) total = 16;
    else if (g.sub == SubView::VerifyReport) total = (int)g.verify_report.files.size();
    else if (g.sub == SubView::SaveFields) total = (int)g.filtered_field_indices.size();
    else if (g.sub == SubView::SaveBackups) total = (int)g.backups.size();

    float rh = 28.0f * s;
    int vis = std::max(1, (int)((my + mh - list_y - 8.0f * s) / rh));
    g.sub_scroll = std::clamp(g.sub_scroll, 0, std::max(0, total - vis));
    g.sub_sel = std::clamp(g.sub_sel, 0, std::max(0, total - 1));

    g.sub_row_rects.clear();
    g.sub_visible_indices.clear();

    auto tss_items = (g.sub == SubView::TssList) ? oel::tss::list_status(g.settings->resolve_tss_dir(IniFile(g.settings->config_ini()))) : std::vector<oel::tss::StatusItem>{};

    for (int i = 0; i < vis && (g.sub_scroll + i) < total; i++) {
        int idx = g.sub_scroll + i;
        RectF rr(mx + 1.0f, list_y + i * rh, mw - 2.0f, rh);
        g.sub_row_rects.push_back(rr);
        g.sub_visible_indices.push_back(idx);

        if (idx == g.sub_sel) {
            LinearGradientBrush hb(PointF(rr.X, rr.Y), PointF(rr.X, rr.Y + rr.Height), COL_HIGHLIGHT, COL_HIGHLIGHT2);
            gr.FillRectangle(&hb, rr);
        }
        SolidBrush* tb = (idx == g.sub_sel) ? &tb_sel : &tb_row;

        if (g.sub == SubView::TssList) {
            const auto& it = tss_items[(size_t)idx];
            gr.DrawString(it.name.c_str(), -1, &f_row, PointF(rr.X + 16.0f * s, rr.Y + 4.0f * s), tb);
            gr.DrawString(it.is_overlay ? L"可选覆盖层 (Slot 15)" : L"基础文件", -1, &f_row, PointF(rr.X + mw * 0.42f, rr.Y + 4.0f * s), &tb_dim);
            std::wstring st = it.present ? (L"OK  (" + oel::util::fmt_size(it.size) + L")") : (it.is_overlay ? L"— 无" : L"缺失");
            SolidBrush* sc = it.present ? &tb_ok : (it.is_overlay ? &tb_dim : &tb_err);
            gr.DrawString(st.c_str(), -1, &f_row, PointF(rr.X + mw * 0.72f, rr.Y + 4.0f * s), sc);
        } else if (g.sub == SubView::VerifyReport) {
            const auto& fr = g.verify_report.files[(size_t)idx];
            gr.DrawString(fr.rel.c_str(), -1, &f_row, PointF(rr.X + 14.0f * s, rr.Y + 4.0f * s), tb);
            gr.DrawString(fr.size ? oel::util::fmt_size(fr.size).c_str() : L"", -1, &f_row, PointF(rr.X + mw * 0.34f, rr.Y + 4.0f * s), tb);
            gr.DrawString(fr.status.c_str(), -1, &f_row, PointF(rr.X + mw * 0.47f, rr.Y + 4.0f * s), fr.ok ? &tb_ok : &tb_err);
            std::wstring hx = oel::util::to_wide(fr.sha256.size() > 24 ? fr.sha256.substr(0, 24) + "..." : fr.sha256);
            gr.DrawString(hx.c_str(), -1, &f_row, PointF(rr.X + mw * 0.63f, rr.Y + 4.0f * s), &tb_dim);
        } else if (g.sub == SubView::SaveFields) {
            int fi = g.filtered_field_indices[(size_t)idx];
            const auto& f = g.save_fields[(size_t)fi];
            wchar_t slotb[16], offb[32];
            swprintf_s(slotb, L"S%d", f.slot);
            swprintf_s(offb, L"0x%04zX", f.offset);
            gr.DrawString(slotb, -1, &f_row, PointF(rr.X + 14.0f * s, rr.Y + 4.0f * s), &tb_dim);
            gr.DrawString(f.label.c_str(), -1, &f_row, PointF(rr.X + 64.0f * s, rr.Y + 4.0f * s), tb);
            gr.DrawString(f.fmt_name().c_str(), -1, &f_row, PointF(rr.X + mw * 0.54f, rr.Y + 4.0f * s), &tb_dim);
            gr.DrawString(offb, -1, &f_row, PointF(rr.X + mw * 0.63f, rr.Y + 4.0f * s), &tb_dim);
            std::wstring vs = g.save_loaded[(size_t)fi] ? std::to_wstring(g.save_vals[(size_t)fi]) : L"--";
            StringFormat sf_r; sf_r.SetAlignment(StringAlignmentFar); sf_r.SetLineAlignment(StringAlignmentCenter);
            gr.DrawString(vs.c_str(), -1, &f_row, RectF(rr.X + mw * 0.72f, rr.Y, mw * 0.25f, rr.Height), &sf_r, tb);
        } else if (g.sub == SubView::SaveBackups) {
            const auto& b = g.backups[(size_t)idx];
            std::wstring info = b.date + L"  " + b.time_s + L"   |   " + b.slot + L"   |   " + std::to_wstring(b.size_kb) + L" KB";
            gr.DrawString(info.c_str(), -1, &f_row, PointF(rr.X + 16.0f * s, rr.Y + 4.0f * s), tb);
        }
    }

    if (total > vis) {
        float track_h = vis * rh;
        float bar_h = std::max(22.0f * s, track_h * ((float)vis / (float)total));
        float bar_y = list_y + (track_h - bar_h) * ((float)g.sub_scroll / (float)(total - vis));
        SolidBrush sb(Color(180, 120, 170, 215));
        gr.FillRectangle(&sb, mx + mw - 6.0f * s, bar_y, 4.0f * s, bar_h);
    }
}

} // namespace

namespace oel::hud {

void init(HWND hwnd, HINSTANCE hInst, LauncherSettings* settings) {
    g.hwnd = hwnd;
    g.hInst = hInst;
    g.settings = settings;
    g.edit_bg = CreateSolidBrush(RGB(12, 24, 42));
    build_pages();
    refresh_cached_status();
    refresh_fw_async();
    load_saves_data();
}

void shutdown() {
    cancel_inline_edit();
    if (g.edit_bg) { DeleteObject(g.edit_bg); g.edit_bg = nullptr; }
}

bool is_open() { return g.open; }

void open(int page) {
    g.open = true;
    g.sub = SubView::None;
    g.page = std::clamp(page, 0, (int)g.pages.size() - 1);
    g.sel = 0;
    g.scroll = 0;
    refresh_cached_status();
    if (g.page == 5) load_saves_data();
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void close() {
    cancel_inline_edit();
    g.sub = SubView::None;
    g.open = false;
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void refresh_status() {
    refresh_cached_status();
    if (g.open && g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

std::wstring status_text_brief() {
    return g.n2n_running ? (g.n2n_ip.empty() ? L"N2N 连接中" : (L"N2N " + g.n2n_ip)) : L"";
}

void paint(Graphics& gr, int win_w, int win_h) {
    if (!g.open) return;
    g.win_w = win_w;
    g.win_h = win_h;
    float s = std::clamp(win_h / 648.0f, 0.72f, 1.50f);
    g.s = s;

    // 1. Soft dark scrim over PIC1.PNG
    SolidBrush scrim(COL_DIM_SCRIM);
    gr.FillRectangle(&scrim, 0, 0, win_w, win_h);

    FontFamily ff(L"Microsoft YaHei UI");
    Font f_title(&ff, 18.0f * s, FontStyleBold, UnitPixel);
    Font f_hdr(&ff, 16.5f * s, FontStyleBold, UnitPixel);
    Font f_row(&ff, 15.0f * s, FontStyleRegular, UnitPixel);
    Font f_row_b(&ff, 15.0f * s, FontStyleBold, UnitPixel);
    Font f_body(&ff, 13.5f * s, FontStyleRegular, UnitPixel);
    Font f_key(&ff, 11.5f * s, FontStyleBold, UnitPixel);
    SolidBrush tb_hdr(COL_TEXT_HDR), tb_row(COL_TEXT), tb_sel(COL_TEXT_SEL), tb_amber(COL_AMBER), tb_dim(COL_TEXT_DIM), tb_ok(COL_GREEN);

    float pad_x = 58.0f * s;
    float top_y = 34.0f * s;
    float list_w = std::min(680.0f * s, win_w - pad_x * 2.0f);

    // 2. [ 设置 ] Top Header Strip (exact match to screenshots 1 & 2)
    RectF title_rc(pad_x, top_y, list_w, 38.0f * s);
    draw_panel_box(gr, title_rc, COL_TITLE_FILL, COL_BORDER);
    StringFormat sf_l, sf_c, sf_r;
    sf_l.SetAlignment(StringAlignmentNear); sf_l.SetLineAlignment(StringAlignmentCenter);
    sf_l.SetFormatFlags(StringFormatFlagsNoWrap); sf_l.SetTrimming(StringTrimmingEllipsisPath);
    sf_c.SetAlignment(StringAlignmentCenter); sf_c.SetLineAlignment(StringAlignmentCenter);
    sf_c.SetFormatFlags(StringFormatFlagsNoWrap); sf_c.SetTrimming(StringTrimmingEllipsisCharacter);
    sf_r.SetAlignment(StringAlignmentFar); sf_r.SetLineAlignment(StringAlignmentCenter);
    sf_r.SetFormatFlags(StringFormatFlagsNoWrap); sf_r.SetTrimming(StringTrimmingEllipsisCharacter);

    gr.DrawString(L"[ 设置 ]", -1, &f_title, RectF(title_rc.X + 12.0f * s, title_rc.Y, 200.0f * s, title_rc.Height), &sf_l, &tb_hdr);

    // Esc Close badge on right side of title bar
    g.rc_close_badge = RectF(title_rc.X + title_rc.Width - 106.0f * s, title_rc.Y + 6.0f * s, 96.0f * s, 26.0f * s);
    draw_keycap(gr, f_key, RectF(g.rc_close_badge.X, g.rc_close_badge.Y + 2.0f * s, 38.0f * s, 22.0f * s), L"Esc");
    gr.DrawString(L"关闭", -1, &f_row, RectF(g.rc_close_badge.X + 44.0f * s, g.rc_close_badge.Y, 50.0f * s, g.rc_close_badge.Height), &sf_l, &tb_hdr);

    // 3. Bottom Description & Status Panels (exact match to screenshot 2 & 3!)
    float bot_h = 104.0f * s;
    float bot_y = win_h - bot_h - 46.0f * s;
    float status_w = std::min(310.0f * s, (win_w - pad_x * 2.0f) * 0.36f);
    float help_w = (win_w - pad_x * 2.0f) - status_w - 16.0f * s;

    g.rc_help_panel = RectF(pad_x, bot_y, help_w, bot_h);
    g.rc_status_panel = RectF(pad_x + help_w + 16.0f * s, bot_y, status_w, bot_h);

    draw_panel_box(gr, g.rc_help_panel, COL_HELP_FILL, COL_BORDER_DIM);
    draw_panel_box(gr, g.rc_status_panel, COL_HELP_FILL, COL_BORDER_DIM);

    // Render right-side [ 状态 ] readout
    {
        float rx = g.rc_status_panel.X + 14.0f * s;
        float ry = g.rc_status_panel.Y + 8.0f * s;
        float rw = g.rc_status_panel.Width - 28.0f * s;
        float lh = 21.5f * s;
        auto draw_kv = [&](int row, const wchar_t* k, const std::wstring& v, SolidBrush* vc = nullptr) {
            RectF r(rx, ry + row * lh, rw, lh);
            gr.DrawString(k, -1, &f_body, r, &sf_l, &tb_dim);
            gr.DrawString(v.c_str(), -1, &f_body, r, &sf_r, vc ? vc : &tb_hdr);
        };
        draw_kv(0, L"[ 分辨率 ]", cur_res_label());
        std::wstring fps_v = g.settings->fps_follow_monitor ? L"自动" : (oel::util::to_wide(cfg_get("Video", "FrameRateLimit", "60")) + L" FPS");
        draw_kv(1, L"[ 帧率 ]", fps_v);
        std::wstring n2n_v = g.n2n_running ? (g.n2n_ip.empty() ? L"连接中" : g.n2n_ip) : L"未运行";
        draw_kv(2, L"[ N2N ]", n2n_v, g.n2n_running ? &tb_ok : &tb_dim);
        std::wstring vr_v = cfg_get("VR", "Enabled", "0") == "1" ? L"On" : L"Off";
        std::wstring tss_v = std::to_wstring(g.tss_base) + L"/15" + (g.tss_overlay ? L" (+15)" : L"");
        draw_kv(3, L"[ TSS / VR ]", tss_v + L" · " + vr_v);
    }

    // 4. Category Header Strip: < [Q]   <Title>   [E] >
    float list_y = title_rc.Y + title_rc.Height + 10.0f * s;
    g.rc_hdr_bar = RectF(pad_x, list_y, list_w, 36.0f * s);
    float avail_h = bot_y - (list_y + 36.0f * s) - 16.0f * s;
    float row_h = 33.0f * s;
    g.max_visible_rows = std::max(5, (int)(avail_h / row_h));
    g.rc_list_panel = RectF(pad_x, list_y, list_w, 36.0f * s + g.max_visible_rows * row_h + 6.0f * s);

    if (g.sub != SubView::None) {
        paint_subview(gr, ff, s);
    } else {
        draw_panel_box(gr, g.rc_list_panel, COL_LIST_FILL, COL_BORDER);
        // Header strip separator
        Pen hdiv(COL_BORDER, 1.0f);
        gr.DrawLine(&hdiv, g.rc_hdr_bar.X, g.rc_hdr_bar.Y + g.rc_hdr_bar.Height, g.rc_hdr_bar.X + g.rc_hdr_bar.Width, g.rc_hdr_bar.Y + g.rc_hdr_bar.Height);

        g.rc_prev_page = RectF(g.rc_hdr_bar.X + 4.0f * s, g.rc_hdr_bar.Y, 64.0f * s, g.rc_hdr_bar.Height);
        g.rc_next_page = RectF(g.rc_hdr_bar.X + g.rc_hdr_bar.Width - 68.0f * s, g.rc_hdr_bar.Y, 64.0f * s, g.rc_hdr_bar.Height);

        draw_triangle(gr, g.rc_prev_page.X + 12.0f * s, g.rc_hdr_bar.Y + g.rc_hdr_bar.Height * 0.5f, 8.0f * s, false, COL_TEXT);
        draw_keycap(gr, f_key, RectF(g.rc_prev_page.X + 26.0f * s, g.rc_hdr_bar.Y + 7.0f * s, 32.0f * s, 22.0f * s), L"Q");
        draw_keycap(gr, f_key, RectF(g.rc_next_page.X + 6.0f * s, g.rc_hdr_bar.Y + 7.0f * s, 32.0f * s, 22.0f * s), L"E");
        draw_triangle(gr, g.rc_next_page.X + 52.0f * s, g.rc_hdr_bar.Y + g.rc_hdr_bar.Height * 0.5f, 8.0f * s, true, COL_TEXT);

        const auto& pg = g.pages[(size_t)g.page];
        gr.DrawString(pg.title.c_str(), -1, &f_hdr, g.rc_hdr_bar, &sf_c, &tb_hdr);

        // Rows
        int total = (int)pg.rows.size();
        g.scroll = std::clamp(g.scroll, 0, std::max(0, total - g.max_visible_rows));
        g.sel = std::clamp(g.sel, 0, std::max(0, total - 1));

        g.row_rects.clear();
        g.row_left_arrows.clear();
        g.row_right_arrows.clear();
        g.visible_row_indices.clear();

        float ry0 = g.rc_hdr_bar.Y + g.rc_hdr_bar.Height + 2.0f * s;
        for (int i = 0; i < g.max_visible_rows && (g.scroll + i) < total; i++) {
            int ri = g.scroll + i;
            const auto& row = pg.rows[(size_t)ri];
            bool is_sel = (ri == g.sel);
            RectF rr(g.rc_list_panel.X + 1.0f, ry0 + i * row_h, g.rc_list_panel.Width - 2.0f, row_h);
            g.row_rects.push_back(rr);
            g.visible_row_indices.push_back(ri);

            if (is_sel) {
                LinearGradientBrush hb(PointF(rr.X, rr.Y), PointF(rr.X, rr.Y + rr.Height), COL_HIGHLIGHT, COL_HIGHLIGHT2);
                gr.FillRectangle(&hb, rr);
            }

            float bsz = 12.0f * s;
            draw_bullet_icon(gr, rr.X + 14.0f * s, rr.Y + (rr.Height - bsz) * 0.5f, bsz, is_sel ? COL_TEXT_SEL : COL_TEXT);

            SolidBrush* tc = is_sel ? &tb_sel : &tb_row;
            RectF lr(rr.X + 34.0f * s, rr.Y, rr.Width * 0.54f - 34.0f * s, rr.Height);
            gr.DrawString(row.label.c_str(), -1, is_sel ? &f_row_b : &f_row, lr, &sf_l, tc);

            // Right-side value area + < > arrows on active Cycle row
            float vx = rr.X + rr.Width * 0.54f;
            float vw = rr.Width * 0.44f;
            RectF la(vx, rr.Y, 26.0f * s, rr.Height);
            RectF ra(vx + vw - 26.0f * s, rr.Y, 26.0f * s, rr.Height);
            g.row_left_arrows.push_back(la);
            g.row_right_arrows.push_back(ra);

            std::wstring val = row.get_value ? row.get_value() : L"";
            if (is_sel && row.step) {
                draw_triangle(gr, la.X + la.Width * 0.5f, la.Y + la.Height * 0.5f, 7.5f * s, false, COL_TEXT_SEL);
                draw_triangle(gr, ra.X + ra.Width * 0.5f, ra.Y + ra.Height * 0.5f, 7.5f * s, true, COL_TEXT_SEL);
            }
            gr.DrawString(val.c_str(), -1, is_sel ? &f_row_b : &f_row,
                          RectF(vx + 24.0f * s, rr.Y, vw - 48.0f * s, rr.Height), &sf_c, tc);
        }

        // Scrollbar indicator if needed
        if (total > g.max_visible_rows) {
            float track_h = g.max_visible_rows * row_h;
            float bar_h = std::max(24.0f * s, track_h * ((float)g.max_visible_rows / (float)total));
            float bar_y = ry0 + (track_h - bar_h) * ((float)g.scroll / (float)(total - g.max_visible_rows));
            SolidBrush sb(Color(180, 120, 170, 215));
            gr.FillRectangle(&sb, g.rc_list_panel.X + g.rc_list_panel.Width - 6.0f * s, bar_y, 4.0f * s, bar_h);
        }

        // Right-side category quick list with subtle translucent navy box for readability
        float dot_x = g.rc_list_panel.X + g.rc_list_panel.Width + 24.0f * s;
        float dot_y = g.rc_hdr_bar.Y;
        float cat_w = 168.0f * s;
        if (dot_x + cat_w <= win_w - 20.0f * s) {
            RectF cat_box(dot_x, dot_y, cat_w, (float)g.pages.size() * 32.0f * s + 12.0f * s);
            draw_panel_box(gr, cat_box, Color(195, 10, 20, 34), COL_BORDER_DIM);
            for (int i = 0; i < (int)g.pages.size(); i++) {
                bool cur = (i == g.page);
                RectF pr(dot_x + 4.0f * s, dot_y + 6.0f * s + i * 32.0f * s, cat_w - 8.0f * s, 28.0f * s);
                if (cur) {
                    LinearGradientBrush cb(PointF(pr.X, pr.Y), PointF(pr.X, pr.Y + pr.Height), COL_HIGHLIGHT, COL_HIGHLIGHT2);
                    gr.FillRectangle(&cb, pr);
                    Pen cbd(COL_BORDER, 1.0f);
                    gr.DrawRectangle(&cbd, pr);
                }
                gr.DrawString(g.pages[(size_t)i].title.c_str(), -1, cur ? &f_row_b : &f_body,
                              RectF(pr.X + 12.0f * s, pr.Y, pr.Width - 16.0f * s, pr.Height), &sf_l, cur ? &tb_sel : &tb_row);
            }
        }
    }

    // 5. Render [ 说明 ] or active toast inside bottom-left panel
    {
        std::wstring help_txt;
        bool use_toast = (!g.toast.empty() && GetTickCount() < g.toast_until);
        if (use_toast) {
            help_txt = g.toast;
        } else if (g.sub == SubView::SaveFields) {
            help_txt = L"使用 ↑↓ 或滚轮选择字段，按 Enter 或点击右侧修改数值并自动重算 CRC-32/BZIP2 写回。\n点击右上角搜索框可按名称快速筛选全部字段。";
        } else if (g.sub == SubView::SaveBackups) {
            help_txt = L"选择备份后按 Enter 或点击，立即暂存对应的 .tdt.restore 哨兵文件。";
        } else if (g.sub != SubView::None) {
            help_txt = L"按 Esc 或点击右上角「返回」回到设置菜单。";
        } else if (g.page >= 0 && (size_t)g.page < g.pages.size() && g.sel >= 0 && (size_t)g.sel < g.pages[(size_t)g.page].rows.size()) {
            help_txt = g.pages[(size_t)g.page].rows[(size_t)g.sel].help;
        }
        RectF hr(g.rc_help_panel.X + 16.0f * s, g.rc_help_panel.Y + 12.0f * s,
                 g.rc_help_panel.Width - 32.0f * s, g.rc_help_panel.Height - 24.0f * s);
        StringFormat sf_wrap;
        sf_wrap.SetAlignment(StringAlignmentNear);
        sf_wrap.SetLineAlignment(StringAlignmentNear);
        gr.DrawString(help_txt.c_str(), -1, &f_body, hr, &sf_wrap, use_toast && g.toast_is_err ? &tb_amber : &tb_hdr);
    }

    // 6. Footer keycap legend (exact match to screenshots 3 & 4)
    {
        float fy = win_h - 32.0f * s;
        float fx = win_w - pad_x;
        auto put_hint = [&](const wchar_t* k, const wchar_t* lbl) {
            RectF mbox, kbox;
            gr.MeasureString(lbl, -1, &f_body, PointF(0, 0), &sf_l, &mbox);
            gr.MeasureString(k, -1, &f_key, PointF(0, 0), &sf_l, &kbox);
            float lw = mbox.Width + 8.0f * s;
            float kw = std::max(28.0f * s, kbox.Width + 14.0f * s);
            fx -= lw;
            gr.DrawString(lbl, -1, &f_body, RectF(fx, fy, lw, 22.0f * s), &sf_l, &tb_row);
            fx -= kw + 4.0f * s;
            draw_keycap(gr, f_key, RectF(fx, fy, kw, 21.0f * s), k);
            fx -= 16.0f * s;
        };
        put_hint(L"Esc", L"返回");
        put_hint(L"Enter", L"编辑/执行");
        put_hint(L"←→/滚轮", L"调整");
        put_hint(L"↑↓", L"选择");
        put_hint(L"Q/E", L"切换分类");
    }
}

void trigger_row_action(int ri) {
    if (g.page < 0 || (size_t)g.page >= g.pages.size()) return;
    auto& rows = g.pages[(size_t)g.page].rows;
    if (ri < 0 || (size_t)ri >= rows.size()) return;
    auto& row = rows[(size_t)ri];
    if (row.kind == RowKind::Cycle && row.step) {
        row.step(1);
    } else if (row.kind == RowKind::Action && row.activate) {
        row.activate();
    } else if ((row.kind == RowKind::Text || row.kind == RowKind::Password) && row.commit_text) {
        // Find visible rect
        RectF tr;
        for (size_t i = 0; i < g.visible_row_indices.size(); i++) {
            if (g.visible_row_indices[i] == ri) {
                const auto& rr = g.row_rects[i];
                tr = RectF(rr.X + rr.Width * 0.56f, rr.Y + 3.0f * g.s, rr.Width * 0.41f, rr.Height - 6.0f * g.s);
                break;
            }
        }
        std::wstring init = row.get_edit_raw ? row.get_edit_raw() : (row.get_value ? row.get_value() : L"");
        if (init == L"（空/离线）" || init == L"（未设置）" || init == L"（自动）") init.clear();
        start_inline_edit(ri, tr, init, row.kind == RowKind::Password);
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void trigger_sub_action(int idx) {
    if (g.sub == SubView::SaveFields) {
        if (idx < 0 || (size_t)idx >= g.filtered_field_indices.size()) return;
        int fi = g.filtered_field_indices[(size_t)idx];
        if (!g.save_loaded[(size_t)fi]) { show_toast(L"未加载对应 Slot 的存档备份", true); return; }
        RectF tr;
        for (size_t i = 0; i < g.sub_visible_indices.size(); i++) {
            if (g.sub_visible_indices[i] == idx) {
                const auto& rr = g.sub_row_rects[i];
                tr = RectF(rr.X + rr.Width * 0.72f, rr.Y + 2.0f * g.s, rr.Width * 0.25f, rr.Height - 4.0f * g.s);
                break;
            }
        }
        start_inline_edit(fi, tr, std::to_wstring(g.save_vals[(size_t)fi]), false);
    } else if (g.sub == SubView::SaveBackups) {
        if (idx < 0 || (size_t)idx >= g.backups.size()) return;
        const auto& b = g.backups[(size_t)idx];
        bool ok = false;
        auto data = oel::util::read_file_bytes(b.file_path, &ok);
        if (ok && oel::util::write_file_atomic(b.slot_dir / (b.slot + L".tdt.restore"), data.data(), data.size())) {
            show_toast(L"已暂存备份：" + b.date + L" " + b.time_s);
        } else {
            show_toast(L"暂存备份失败", true);
        }
    }
}

bool on_mouse_move(int x, int y) {
    if (!g.open) return false;
    float fx = (float)x, fy = (float)y;
    if (g.sub != SubView::None) {
        for (size_t i = 0; i < g.sub_row_rects.size(); i++) {
            if (g.sub_row_rects[i].Contains(fx, fy)) {
                if (g.sub_sel != g.sub_visible_indices[i]) {
                    g.sub_sel = g.sub_visible_indices[i];
                    InvalidateRect(g.hwnd, nullptr, FALSE);
                }
                break;
            }
        }
        return true;
    }
    for (size_t i = 0; i < g.row_rects.size(); i++) {
        if (g.row_rects[i].Contains(fx, fy)) {
            if (g.sel != g.visible_row_indices[i]) {
                g.sel = g.visible_row_indices[i];
                InvalidateRect(g.hwnd, nullptr, FALSE);
            }
            break;
        }
    }
    return true;
}

bool on_mouse_down(int x, int y) {
    if (!g.open) return false;
    float fx = (float)x, fy = (float)y;

    if (g.edit_ctrl) {
        RECT er{}; GetWindowRect(g.edit_ctrl, &er);
        POINT pt{x, y}; ClientToScreen(g.hwnd, &pt);
        if (!PtInRect(&er, pt)) commit_inline_edit();
        return true;
    }

    if (g.sub != SubView::None) {
        if (g.rc_sub_close.Contains(fx, fy)) {
            g.sub = SubView::None;
            InvalidateRect(g.hwnd, nullptr, FALSE);
            return true;
        }
        if (g.sub == SubView::SaveFields && g.rc_sub_search.Contains(fx, fy)) {
            start_inline_edit(-2, g.rc_sub_search, g.field_filter, false);
            return true;
        }
        for (size_t i = 0; i < g.sub_row_rects.size(); i++) {
            if (g.sub_row_rects[i].Contains(fx, fy)) {
                g.sub_sel = g.sub_visible_indices[i];
                trigger_sub_action(g.sub_sel);
                return true;
            }
        }
        return true;
    }

    if (g.rc_close_badge.Contains(fx, fy)) { close(); return true; }
    if (g.rc_prev_page.Contains(fx, fy)) {
        g.page = (g.page + (int)g.pages.size() - 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        if (g.page == 5) load_saves_data();
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }
    if (g.rc_next_page.Contains(fx, fy)) {
        g.page = (g.page + 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        if (g.page == 5) load_saves_data();
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }

    // Right-side category quick list click
    float dot_x = g.rc_list_panel.X + g.rc_list_panel.Width + 24.0f * g.s;
    float dot_y = g.rc_hdr_bar.Y;
    for (int i = 0; i < (int)g.pages.size(); i++) {
        RectF pr(dot_x + 4.0f * g.s, dot_y + 6.0f * g.s + i * 32.0f * g.s, 160.0f * g.s, 28.0f * g.s);
        if (pr.Contains(fx, fy)) {
            g.page = i; g.sel = 0; g.scroll = 0;
            if (g.page == 5) load_saves_data();
            InvalidateRect(g.hwnd, nullptr, FALSE);
            return true;
        }
    }

    for (size_t i = 0; i < g.row_rects.size(); i++) {
        if (g.row_rects[i].Contains(fx, fy)) {
            int ri = g.visible_row_indices[i];
            g.sel = ri;
            auto& row = g.pages[(size_t)g.page].rows[(size_t)ri];
            if (row.step && g.row_left_arrows[i].Contains(fx, fy)) {
                row.step(-1);
                InvalidateRect(g.hwnd, nullptr, FALSE);
            } else if (row.step && g.row_right_arrows[i].Contains(fx, fy)) {
                row.step(1);
                InvalidateRect(g.hwnd, nullptr, FALSE);
            } else if (row.kind == RowKind::Cycle && row.step) {
                row.step(1);
                InvalidateRect(g.hwnd, nullptr, FALSE);
            } else {
                trigger_row_action(ri);
            }
            return true;
        }
    }
    return true;
}

bool on_mouse_up(int, int) { return g.open; }

bool on_mouse_wheel(int x, int y, int delta) {
    if (!g.open || delta == 0) return false;
    if (g.edit_ctrl) return true;

    int dir = (delta > 0) ? 1 : -1;
    if (g.sub != SubView::None) {
        g.sub_scroll = std::max(0, g.sub_scroll + (delta > 0 ? -2 : 2));
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }

    float fx = (float)x, fy = (float)y;

    // 1. Wheel over category header bar or right-side category box switches page
    float dot_x = g.rc_list_panel.X + g.rc_list_panel.Width + 24.0f * g.s;
    RectF cat_box(dot_x, g.rc_hdr_bar.Y, 168.0f * g.s, (float)g.pages.size() * 32.0f * g.s + 12.0f * g.s);
    if (g.rc_hdr_bar.Contains(fx, fy) || cat_box.Contains(fx, fy)) {
        int pdir = (delta > 0) ? -1 : 1;
        g.page = (g.page + pdir + (int)g.pages.size()) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        if (g.page == 5) load_saves_data();
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }

    auto& rows = g.pages[(size_t)g.page].rows;
    bool scrollable = ((int)rows.size() > g.max_visible_rows);

    // 2. Wheel over a steppable row modifies its value directly
    //    (On scrollable pages, wheel over right value column modifies value; over left label column scrolls list)
    for (size_t i = 0; i < g.row_rects.size(); i++) {
        const auto& rr = g.row_rects[i];
        if (rr.Contains(fx, fy)) {
            int ri = g.visible_row_indices[i];
            g.sel = ri;
            auto& row = rows[(size_t)ri];
            bool in_val_col = (fx >= rr.X + rr.Width * 0.50f);
            if (row.step && (!scrollable || in_val_col)) {
                row.step(dir);
                InvalidateRect(g.hwnd, nullptr, FALSE);
                return true;
            }
            break;
        }
    }

    // 3. Fallback: scroll list if scrollable, otherwise adjust currently selected row if steppable
    if (scrollable) {
        g.scroll = std::clamp(g.scroll + (delta > 0 ? -2 : 2), 0, std::max(0, (int)rows.size() - g.max_visible_rows));
    } else if (g.sel >= 0 && (size_t)g.sel < rows.size() && rows[(size_t)g.sel].step) {
        rows[(size_t)g.sel].step(dir);
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
    return true;
}

bool on_key_down(WPARAM vk) {
    if (!g.open) return false;
    if (g.edit_ctrl) {
        if (vk == VK_RETURN) { commit_inline_edit(); return true; }
        if (vk == VK_ESCAPE) { cancel_inline_edit(); InvalidateRect(g.hwnd, nullptr, FALSE); return true; }
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (g.sub != SubView::None) { g.sub = SubView::None; InvalidateRect(g.hwnd, nullptr, FALSE); }
        else close();
        return true;
    }
    if (g.sub != SubView::None) {
        int total = (g.sub == SubView::TssList) ? 16 :
                    (g.sub == SubView::VerifyReport) ? (int)g.verify_report.files.size() :
                    (g.sub == SubView::SaveFields) ? (int)g.filtered_field_indices.size() : (int)g.backups.size();
        if (vk == VK_UP) { g.sub_sel = std::max(0, g.sub_sel - 1); if (g.sub_sel < g.sub_scroll) g.sub_scroll = g.sub_sel; }
        else if (vk == VK_DOWN) { g.sub_sel = std::min(std::max(0, total - 1), g.sub_sel + 1); }
        else if (vk == VK_RETURN) trigger_sub_action(g.sub_sel);
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }

    auto& rows = g.pages[(size_t)g.page].rows;
    if (vk == 'Q' || vk == VK_PRIOR) {
        g.page = (g.page + (int)g.pages.size() - 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        if (g.page == 5) load_saves_data();
    } else if (vk == 'E' || vk == VK_NEXT) {
        g.page = (g.page + 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        if (g.page == 5) load_saves_data();
    } else if (vk == VK_UP) {
        g.sel = (g.sel + (int)rows.size() - 1) % (int)rows.size();
        if (g.sel < g.scroll) g.scroll = g.sel;
        if (g.sel >= g.scroll + g.max_visible_rows) g.scroll = g.sel - g.max_visible_rows + 1;
    } else if (vk == VK_DOWN) {
        g.sel = (g.sel + 1) % (int)rows.size();
        if (g.sel < g.scroll) g.scroll = g.sel;
        if (g.sel >= g.scroll + g.max_visible_rows) g.scroll = g.sel - g.max_visible_rows + 1;
    } else if (vk == VK_LEFT || vk == VK_RIGHT) {
        auto& row = rows[(size_t)g.sel];
        if (row.step) row.step(vk == VK_LEFT ? -1 : 1);
    } else if (vk == VK_RETURN) {
        trigger_row_action(g.sel);
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
    return true;
}

bool on_char(wchar_t) { return g.open && !g.edit_ctrl; }

bool on_command(WPARAM, LPARAM) { return false; }

bool on_ctlcolor_edit(HDC hdc, HWND ctrl, LRESULT& out_brush) {
    if (ctrl == g.edit_ctrl) {
        SetTextColor(hdc, RGB(240, 248, 255));
        SetBkColor(hdc, RGB(12, 24, 42));
        out_brush = (LRESULT)g.edit_bg;
        return true;
    }
    return false;
}

bool on_app_msg(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_APP_VERIFY_PROGRESS) {
        g.verify_progress_txt = std::to_wstring((int)wp) + L"/" + std::to_wstring((int)lp);
        if (g.open) InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }
    if (msg == WM_APP_VERIFY_DONE) {
        auto* rep = reinterpret_cast<oel::verify::Report*>(lp);
        g.verify_report = std::move(*rep);
        delete rep;
        g.verifying = false;
        g.has_verify_report = true;
        show_toast(g.verify_report.all_ok ? L"校验完成：全部文件正常！" : L"校验发现异常文件，点击「查看校验报告」", !g.verify_report.all_ok, 5000);
        return true;
    }
    if (msg == WM_APP_TSS_DL_DONE) {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        g.downloading = false;
        refresh_cached_status();
        show_toast(*s, wp == 0, 4500);
        delete s;
        return true;
    }
    if (msg == WM_APP_UPDATE_DONE) {
        auto* info = reinterpret_cast<oel::updater::UpdateInfo*>(lp);
        g.checking_upd = false;
        if (!info->error.empty()) show_toast(L"更新检查失败：" + info->error, true);
        else if (info->found) {
            if (MessageBoxW(g.hwnd, (L"OEL 上游最新版本：" + info->version + L"\n是否打开下载页面？").c_str(),
                            L"发现更新", MB_YESNO | MB_ICONINFORMATION) == IDYES && !info->url.empty()) {
                oel::util::shell_open(info->url);
            }
        }
        delete info;
        return true;
    }
    if (msg == WM_APP_FW_DONE && wp == 99) {
        int code = (int)lp;
        g.fw_ok = (code == 1);
        g.fw_state_txt = (code == 1) ? L"已放行" : (code == 0 ? L"待放行" : L"未知");
        if (g.open) InvalidateRect(g.hwnd, nullptr, FALSE);
        return true;
    }
    return false;
}

void on_timer() {
    if (!g.open) return;
    refresh_cached_status();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

} // namespace oel::hud
