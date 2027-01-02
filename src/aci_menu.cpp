#include "aci_menu.hpp"
#include "firewall.hpp"
#include "net_info.hpp"
#include "resource.h"
#include "rpcn_account.hpp"
#include "saves.hpp"
#include "tss.hpp"
#include "updater.hpp"
#include "verify.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace Gdiplus;
using oel::IniFile;

namespace {

// Ace Combat Infinity & recomp rsx/menu.c HUD palette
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
const Color COL_SHADOW     (120,   0,   0,   0);

constexpr int SCALE_PCT_PRESETS[] = {40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90};
constexpr int SCALE_PCT_COUNT = 11;

enum class RowKind { Cycle, Text, Password, Action };

struct MenuRow {
    std::wstring label;
    std::wstring help;
    RowKind kind = RowKind::Cycle;
    std::function<std::wstring()> get_value;
    std::function<void(int dir)> step;
    std::function<void()> activate;
    std::function<bool(const std::wstring& txt, std::wstring& err)> commit_text;
    std::function<std::wstring()> get_edit_raw;
    std::function<std::wstring()> get_help;
};

enum class SubView { None, TssList, VerifyReport, RpcnRegister, RpcnRecover, SaveFields, SaveBackups };

enum class RpcnOpKind { TestLogin, CreateAccount, ResendToken, SendResetToken, ResetPassword };

struct RpcnAsyncResult {
    RpcnOpKind kind = RpcnOpKind::TestLogin;
    oel::rpcn::OpResult res;
    std::string npid;
    std::string password;
};

struct PageDef {
    std::wstring title;
    std::vector<MenuRow> rows;
};

constexpr int IDC_INLINE_EDIT = 9001;

struct FontCache {
    float scale = -1.0f;
    std::unique_ptr<FontFamily> ff;
    std::unique_ptr<Font> f_title;
    std::unique_ptr<Font> f_hdr;
    std::unique_ptr<Font> f_row;
    std::unique_ptr<Font> f_row_b;
    std::unique_ptr<Font> f_body;
    std::unique_ptr<Font> f_key;

    void ensure(float s) {
        if (ff && std::abs(s - scale) < 0.002f) return;
        scale = s;
        if (!ff) ff = std::make_unique<FontFamily>(L"Microsoft YaHei UI");
        f_title = std::make_unique<Font>(ff.get(), 18.0f * s, FontStyleBold, UnitPixel);
        f_hdr   = std::make_unique<Font>(ff.get(), 16.5f * s, FontStyleBold, UnitPixel);
        f_row   = std::make_unique<Font>(ff.get(), 15.0f * s, FontStyleRegular, UnitPixel);
        f_row_b = std::make_unique<Font>(ff.get(), 15.0f * s, FontStyleBold, UnitPixel);
        f_body  = std::make_unique<Font>(ff.get(), 13.5f * s, FontStyleRegular, UnitPixel);
        f_key   = std::make_unique<Font>(ff.get(), 11.5f * s, FontStyleBold, UnitPixel);
    }

    void reset() {
        f_title.reset(); f_hdr.reset(); f_row.reset();
        f_row_b.reset(); f_body.reset(); f_key.reset();
        ff.reset();
        scale = -1.0f;
    }
};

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

    // In-memory caches (zero disk I/O during WM_PAINT!)
    IniFile cfg_cache;
    bool cfg_loaded = false;
    std::vector<oel::tss::StatusItem> tss_items;
    int tss_base = 0;
    bool tss_overlay = false;
    bool adapters_loaded = false;
    std::vector<oel::net::AdapterInfo> adapters;
    FontCache fonts;

    // Inline editor overlay
    HWND edit_ctrl = nullptr;
    HBRUSH edit_bg = nullptr;
    HFONT edit_font = nullptr;
    int edit_row_abs = -1;

    // Transient alert/toast displayed in [ 说明 ] panel
    std::wstring toast;
    bool toast_is_err = false;
    DWORD toast_until = 0;

    // Cached firewall state
    std::wstring fw_state_txt = L"检测中";
    bool fw_ok = true;

    // Background workers
    bool verifying = false;
    bool checking_upd = false;
    bool rpcn_busy = false;
    std::wstring rpcn_check_badge = L"点击检查";
    oel::verify::Report verify_report;
    bool has_verify_report = false;
    std::wstring verify_progress_txt;

    // RPCN account form state
    std::wstring reg_user;
    std::wstring reg_pass;
    std::wstring reg_pass2;
    std::wstring reg_email;

    std::wstring rec_user;
    std::wstring rec_email;
    std::wstring rec_token;
    std::wstring rec_pass;
    std::wstring rec_pass2;

    // Saves state (loaded lazily when visiting 存档工具 page)
    bool saves_loaded = false;
    std::wstring save_dir;
    bool has_s2 = false, has_s3 = false, has_s4 = false;
    oel::saves::SaveSlot s2, s3, s4;
    std::vector<oel::saves::FieldDef> save_fields;
    std::vector<uint32_t> save_vals;
    std::vector<bool> save_val_loaded;
    std::vector<int> filtered_field_indices;
    std::wstring field_filter;
    std::vector<oel::saves::BackupEntry> backups;
    int staged_restore_count = 0;

    // Subview modal
    SubView sub = SubView::None;
    int sub_sel = 0;
    int sub_scroll = 0;
    std::vector<MenuRow> sub_rows;

    // Layout rects
    RectF rc_close_badge;
    RectF rc_hdr_bar;
    RectF rc_prev_page, rc_next_page;
    RectF rc_list_panel;
    RectF rc_help_panel;
    RectF rc_status_panel;
    RectF rc_sub_panel;
    RectF rc_sub_close;
    RectF rc_sub_search;
    std::vector<RectF> row_rects;
    std::vector<RectF> row_left_arrows;
    std::vector<RectF> row_right_arrows;
    std::vector<int> visible_row_indices;
    int max_visible_rows = 10;
    std::vector<RectF> sub_row_rects;
    std::vector<int> sub_visible_indices;

    std::vector<PageDef> pages;
};

HudState g;

void show_toast(const std::wstring& msg, bool err = false, DWORD ms = 3600) {
    g.toast = msg;
    g.toast_is_err = err;
    g.toast_until = GetTickCount() + ms;
    oel::request_redraw();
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

void reload_cfg_cache() {
    g.cfg_cache = IniFile(g.settings->config_ini());
    g.cfg_loaded = true;
}

std::string cfg_get(const char* sec, const char* key, const char* def = "") {
    if (!g.cfg_loaded) reload_cfg_cache();
    return g.cfg_cache.get(sec, key, def);
}

bool cfg_set(const char* sec, const char* key, const std::string& val) {
    fs::path p = g.settings->config_ini();
    if (!oel::util::safe_is_dir(p.parent_path())) {
        show_toast(L"游戏目录不存在，无法写入 config.ini", true);
        return false;
    }
    if (!g.cfg_loaded) reload_cfg_cache();
    g.cfg_cache.path = p;
    g.cfg_cache.set(sec, key, val);
    if (!g.cfg_cache.save()) {
        show_toast(L"写入 config.ini 失败", true);
        return false;
    }
    return true;
}

void refresh_tss_cache() {
    if (!g.cfg_loaded) reload_cfg_cache();
    fs::path tss_dir = g.settings->resolve_tss_dir(g.cfg_cache);
    g.tss_items = oel::tss::list_status(tss_dir);
    g.tss_base = 0;
    g.tss_overlay = false;
    for (const auto& it : g.tss_items) {
        if (it.is_overlay) g.tss_overlay = it.present;
        else if (it.present) g.tss_base++;
    }
}

void refresh_cached_status() {
    reload_cfg_cache();
    refresh_tss_cache();
    g.adapters_loaded = false;
    g.saves_loaded = false;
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
    g.saves_loaded = true;
    std::wstring npid = oel::util::to_wide(cfg_get("RPCN", "NpId"));
    if (!g.settings->save_editor_folder.empty() && oel::util::safe_is_dir(g.settings->save_editor_folder)) {
        g.save_dir = g.settings->save_editor_folder;
    } else {
        fs::path detected = oel::saves::detect_account_dir(g.settings->tus_root(), npid);
        g.save_dir = detected.wstring();
    }

    g.save_fields = oel::saves::load_fields(true);
    g.save_vals.assign(g.save_fields.size(), 0);
    g.save_val_loaded.assign(g.save_fields.size(), false);
    g.has_s2 = g.has_s3 = g.has_s4 = false;
    g.staged_restore_count = 0;

    if (!g.save_dir.empty()) {
        std::wstring err;
        auto p2 = oel::saves::latest_slot_path(g.save_dir, 2);
        auto p3 = oel::saves::latest_slot_path(g.save_dir, 3);
        auto p4 = oel::saves::latest_slot_path(g.save_dir, 4);
        if (!p2.empty()) g.has_s2 = g.s2.load(2, p2, g.save_dir, err);
        if (!p3.empty()) g.has_s3 = g.s3.load(3, p3, g.save_dir, err);
        if (!p4.empty()) g.has_s4 = g.s4.load(4, p4, g.save_dir, err);
        g.staged_restore_count = oel::saves::count_staged_restores(g.save_dir);
    }

    for (size_t i = 0; i < g.save_fields.size(); i++) {
        const auto& f = g.save_fields[i];
        bool has = (f.slot == 2 && g.has_s2) || (f.slot == 3 && g.has_s3) || (f.slot == 4 && g.has_s4);
        if (has) {
            const auto& sl = (f.slot == 2) ? g.s2 : (f.slot == 3 ? g.s3 : g.s4);
            g.save_vals[i] = sl.get_field(f);
            g.save_val_loaded[i] = true;
        }
    }
    rebuild_field_filter();
    g.backups = oel::saves::list_backups(g.settings->tus_root());
}

void ensure_saves_loaded_for_page() {
    if (g.page == 3 && !g.saves_loaded) load_saves_data();
}

void run_unlock(int kind) {
    if (!g.saves_loaded) load_saves_data();
    if (g.save_dir.empty()) { show_toast(L"未找到玩家存档目录（请先联机产生 TUS 备份或手动选择目录）", true); return; }
    auto p3 = oel::saves::latest_slot_path(g.save_dir, 3);
    if (p3.empty()) { show_toast(L"未找到 Slot 3 存档备份", true); return; }
    oel::saves::SaveSlot s3;
    std::wstring err;
    if (!s3.load(3, p3, g.save_dir, err)) { show_toast(err, true); return; }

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
    std::wstring q = L"将解锁 " + std::to_wstring(prev.granted) + L" 项（跳过已拥有 " + std::to_wstring(prev.skipped) + L" 项）\n"
                     L"修改将写入 00000000000000000003.tdt.restore（原备份保留），下次联机进入游戏生效。\n\n是否继续？";
    if (MessageBoxW(g.hwnd, q.c_str(), L"确认解锁", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    oel::saves::ensure_unlock_snapshot(g.save_dir, p3, "hud-launcher");
    run_set(true);
    if (!s3.save_and_stage(err)) { show_toast(err, true); return; }
    load_saves_data();
    show_toast(L"解锁已暂存至 00000000000000000003.tdt.restore（下次联机启动生效）");
}

void refresh_fw_async() {
    fs::path exe = g.settings->game_exe();
    HWND hw = g.hwnd;
    std::thread([exe, hw]() {
        auto st = oel::firewall::check(exe);
        int code = (st.state == oel::firewall::State::Ok) ? 1 : (st.is_problem() ? 0 : 2);
        PostMessageW(hw, WM_APP_FW_DONE, 99, (LPARAM)code);
    }).detach();
}

oel::rpcn::ServerConfig make_rpcn_server_cfg() {
    oel::rpcn::ServerConfig sc;
    sc.host = cfg_get("RPCN", "Host");
    sc.port = cfg_get("RPCN", "Port", "31313");
    if (sc.port.empty()) sc.port = "31313";
    sc.cert_sha256 = cfg_get("RPCN", "CertSha256");
    sc.trust_dir = fs::path(g.settings->game_dir) / L"rpcn-trust";
    return sc;
}

void start_rpcn_test_login() {
    if (g.rpcn_busy) { show_toast(L"RPCN 请求进行中，请稍候...", true); return; }
    auto sc = make_rpcn_server_cfg();
    std::string npid = cfg_get("RPCN", "NpId");
    std::string pass = cfg_get("RPCN", "Password");
    std::string tok  = cfg_get("RPCN", "Token");
    if (sc.host.empty()) { show_toast(L"请先在 [RPCN 设置] 填写 RPCN Host", true); return; }
    if (npid.empty() || pass.empty()) { show_toast(L"请先在 [RPCN 设置] 填写账号 (NpId) 和密码", true); return; }

    g.rpcn_busy = true;
    g.rpcn_check_badge = L"检查中...";
    show_toast(L"正在连接 " + oel::util::to_wide(sc.host) + L" 并计算 PBKDF2 密钥验证登录...");
    HWND hw = g.hwnd;
    std::thread([hw, sc, npid, pass, tok]() {
        auto* out = new RpcnAsyncResult();
        out->kind = RpcnOpKind::TestLogin;
        out->npid = npid;
        out->res = oel::rpcn::test_login(sc, npid, pass, tok);
        PostMessageW(hw, WM_APP_RPCN_DONE, 0, (LPARAM)out);
    }).detach();
}

void start_rpcn_resend_token() {
    if (g.rpcn_busy) { show_toast(L"RPCN 请求进行中，请稍候...", true); return; }
    auto sc = make_rpcn_server_cfg();
    std::string npid = cfg_get("RPCN", "NpId");
    std::string pass = cfg_get("RPCN", "Password");
    if (sc.host.empty()) { show_toast(L"请先在 [RPCN 设置] 填写 RPCN Host", true); return; }
    if (npid.empty() || pass.empty()) { show_toast(L"请先在 [RPCN 设置] 填写账号 (NpId) 和密码", true); return; }

    g.rpcn_busy = true;
    show_toast(L"正在请求重发邮箱验证 Token...");
    HWND hw = g.hwnd;
    std::thread([hw, sc, npid, pass]() {
        auto* out = new RpcnAsyncResult();
        out->kind = RpcnOpKind::ResendToken;
        out->npid = npid;
        out->res = oel::rpcn::resend_token(sc, npid, pass);
        PostMessageW(hw, WM_APP_RPCN_DONE, 0, (LPARAM)out);
    }).detach();
}

void open_register_form() {
    g.sub_rows.clear();
    g.sub_rows.push_back({
        L"用户名 (NpId)",
        L"3–16 位，仅允许字母 (a-z, A-Z)、数字 (0-9)、连字符 (-) 与下划线 (_)，区分大小写。",
        RowKind::Text,
        []() -> std::wstring { return g.reg_user.empty() ? L"（点击输入）" : g.reg_user; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring& err) {
            std::wstring t = oel::util::trim_w(s);
            if (!t.empty() && !oel::rpcn::validate_username(oel::util::to_utf8(t), err)) return false;
            g.reg_user = t;
            return true;
        },
        []() -> std::wstring { return g.reg_user; }
    });
    g.sub_rows.push_back({
        L"设置密码",
        L"输入新账号的登录密码（发送至服务器前会按 RPCN 协议进行 PBKDF2-HMAC-SHA3-256 派生）。",
        RowKind::Password,
        []() -> std::wstring { return g.reg_pass.empty() ? L"（点击输入）" : L"••••••••"; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring&) { g.reg_pass = s; return true; },
        []() -> std::wstring { return g.reg_pass; }
    });
    g.sub_rows.push_back({
        L"确认密码",
        L"再次输入密码以防止拼写错误。",
        RowKind::Password,
        []() -> std::wstring { return g.reg_pass2.empty() ? L"（点击输入）" : L"••••••••"; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring&) { g.reg_pass2 = s; return true; },
        []() -> std::wstring { return g.reg_pass2; }
    });
    g.sub_rows.push_back({
        L"电子邮箱",
        L"用于接收账号激活 Token 及后续找回密码（服务器不会用于其他用途）。",
        RowKind::Text,
        []() -> std::wstring { return g.reg_email.empty() ? L"（点击输入）" : g.reg_email; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring& err) {
            std::wstring t = oel::util::trim_w(s);
            if (!t.empty() && !oel::rpcn::validate_email(oel::util::to_utf8(t), err)) return false;
            g.reg_email = t;
            return true;
        },
        []() -> std::wstring { return g.reg_email; }
    });
    g.sub_rows.push_back({
        L"提交注册",
        L"向当前 [RPCN 设置] 中的服务器提交注册；成功后自动保存账号与密码到 config.ini。",
        RowKind::Action,
        []() -> std::wstring { return g.rpcn_busy ? L"提交中..." : L"立即注册"; },
        nullptr,
        []() {
            if (g.rpcn_busy) { show_toast(L"RPCN 请求进行中，请稍候...", true); return; }
            auto sc = make_rpcn_server_cfg();
            if (sc.host.empty()) { show_toast(L"请先在 [RPCN 设置] 填写 RPCN Host", true); return; }
            std::string u = oel::util::to_utf8(g.reg_user);
            std::string p1 = oel::util::to_utf8(g.reg_pass);
            std::string p2 = oel::util::to_utf8(g.reg_pass2);
            std::string em = oel::util::to_utf8(g.reg_email);
            std::wstring err;
            if (!oel::rpcn::validate_username(u, err)) { show_toast(err, true); return; }
            if (p1.empty()) { show_toast(L"请先填写密码", true); return; }
            if (p1 != p2) { show_toast(L"两次输入的密码不一致", true); return; }
            if (!oel::rpcn::validate_email(em, err)) { show_toast(err, true); return; }

            std::wstring confirm = L"即将向 " + oel::util::to_wide(sc.host + ":" + sc.port) +
                                   L" 注册账号：\n\n用户名：" + g.reg_user + L"\n邮箱：" + g.reg_email + L"\n\n确认提交吗？";
            if (MessageBoxW(g.hwnd, confirm.c_str(), L"确认注册 RPCN 账号", MB_YESNO | MB_ICONQUESTION) != IDYES) return;

            g.rpcn_busy = true;
            show_toast(L"正在派生密钥并向服务器提交注册...");
            HWND hw = g.hwnd;
            std::thread([hw, sc, u, p1, em]() {
                auto* out = new RpcnAsyncResult();
                out->kind = RpcnOpKind::CreateAccount;
                out->npid = u;
                out->password = p1;
                out->res = oel::rpcn::create_account(sc, u, p1, em);
                PostMessageW(hw, WM_APP_RPCN_DONE, 0, (LPARAM)out);
            }).detach();
        }
    });
    g.sub = SubView::RpcnRegister;
    g.sub_sel = 0;
    g.sub_scroll = 0;
}

void open_recover_form() {
    if (g.rec_user.empty()) g.rec_user = oel::util::to_wide(cfg_get("RPCN", "NpId"));
    g.sub_rows.clear();
    g.sub_rows.push_back({
        L"用户名 (NpId)",
        L"输入需要找回密码的 RPCN 用户名（默认预填 config.ini 中的 NpId）。",
        RowKind::Text,
        []() -> std::wstring { return g.rec_user.empty() ? L"（点击输入）" : g.rec_user; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring&) { g.rec_user = oel::util::trim_w(s); return true; },
        []() -> std::wstring { return g.rec_user; }
    });
    g.sub_rows.push_back({
        L"注册邮箱",
        L"输入注册该账号时填写的电子邮箱（仅步骤 1 请求重置令牌时需要）。",
        RowKind::Text,
        []() -> std::wstring { return g.rec_email.empty() ? L"（点击输入）" : g.rec_email; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring& err) {
            std::wstring t = oel::util::trim_w(s);
            if (!t.empty() && !oel::rpcn::validate_email(oel::util::to_utf8(t), err)) return false;
            g.rec_email = t;
            return true;
        },
        []() -> std::wstring { return g.rec_email; }
    });
    g.sub_rows.push_back({
        L"[步骤 1] 发送重置令牌到邮箱",
        L"向服务器申请密码重置令牌（Reset Token）；如已收到邮件可直接跳至下方步骤 2。",
        RowKind::Action,
        []() -> std::wstring { return g.rpcn_busy ? L"发送中..." : L"发送令牌"; },
        nullptr,
        []() {
            if (g.rpcn_busy) { show_toast(L"RPCN 请求进行中，请稍候...", true); return; }
            auto sc = make_rpcn_server_cfg();
            if (sc.host.empty()) { show_toast(L"请先在 [RPCN 设置] 填写 RPCN Host", true); return; }
            std::string u = oel::util::to_utf8(g.rec_user);
            std::string em = oel::util::to_utf8(g.rec_email);
            std::wstring err;
            if (u.empty()) { show_toast(L"请先填写用户名 (NpId)", true); return; }
            if (!oel::rpcn::validate_email(em, err)) { show_toast(err, true); return; }

            g.rpcn_busy = true;
            show_toast(L"正在向服务器请求发送密码重置令牌...");
            HWND hw = g.hwnd;
            std::thread([hw, sc, u, em]() {
                auto* out = new RpcnAsyncResult();
                out->kind = RpcnOpKind::SendResetToken;
                out->npid = u;
                out->res = oel::rpcn::send_reset_token(sc, u, em);
                PostMessageW(hw, WM_APP_RPCN_DONE, 0, (LPARAM)out);
            }).detach();
        }
    });
    g.sub_rows.push_back({
        L"重置令牌 (Reset Token)",
        L"输入邮箱收到的密码重置令牌（注意：不是注册时的账号验证 Token）。",
        RowKind::Text,
        []() -> std::wstring { return g.rec_token.empty() ? L"（点击输入）" : g.rec_token; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring&) { g.rec_token = oel::util::trim_w(s); return true; },
        []() -> std::wstring { return g.rec_token; }
    });
    g.sub_rows.push_back({
        L"新密码",
        L"输入要设置的新登录密码。",
        RowKind::Password,
        []() -> std::wstring { return g.rec_pass.empty() ? L"（点击输入）" : L"••••••••"; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring&) { g.rec_pass = s; return true; },
        []() -> std::wstring { return g.rec_pass; }
    });
    g.sub_rows.push_back({
        L"确认新密码",
        L"再次输入新密码以确认一致。",
        RowKind::Password,
        []() -> std::wstring { return g.rec_pass2.empty() ? L"（点击输入）" : L"••••••••"; },
        nullptr, nullptr,
        [](const std::wstring& s, std::wstring&) { g.rec_pass2 = s; return true; },
        []() -> std::wstring { return g.rec_pass2; }
    });
    g.sub_rows.push_back({
        L"[步骤 2] 提交重置密码",
        L"使用上方重置令牌修改密码；成功后自动同步新密码至 config.ini。",
        RowKind::Action,
        []() -> std::wstring { return g.rpcn_busy ? L"提交中..." : L"确认重置"; },
        nullptr,
        []() {
            if (g.rpcn_busy) { show_toast(L"RPCN 请求进行中，请稍候...", true); return; }
            auto sc = make_rpcn_server_cfg();
            if (sc.host.empty()) { show_toast(L"请先在 [RPCN 设置] 填写 RPCN Host", true); return; }
            std::string u = oel::util::to_utf8(g.rec_user);
            std::string tok = oel::util::to_utf8(g.rec_token);
            std::string p1 = oel::util::to_utf8(g.rec_pass);
            std::string p2 = oel::util::to_utf8(g.rec_pass2);
            if (u.empty()) { show_toast(L"请填写用户名 (NpId)", true); return; }
            if (tok.empty()) { show_toast(L"请填写邮箱收到的重置令牌 (Reset Token)", true); return; }
            if (p1.empty()) { show_toast(L"请填写新密码", true); return; }
            if (p1 != p2) { show_toast(L"两次输入的新密码不一致", true); return; }

            g.rpcn_busy = true;
            show_toast(L"正在派生新密钥并提交密码重置...");
            HWND hw = g.hwnd;
            std::thread([hw, sc, u, tok, p1]() {
                auto* out = new RpcnAsyncResult();
                out->kind = RpcnOpKind::ResetPassword;
                out->npid = u;
                out->password = p1;
                out->res = oel::rpcn::reset_password(sc, u, tok, p1);
                PostMessageW(hw, WM_APP_RPCN_DONE, 0, (LPARAM)out);
            }).detach();
        }
    });
    g.sub = SubView::RpcnRecover;
    g.sub_sel = 0;
    g.sub_scroll = 0;
}

void build_pages() {
    g.pages.clear();

    // ==================== 0. RPCN 设置 ====================
    {
        PageDef p{L"RPCN 设置", {}};
        p.rows.push_back({
            L"临时离线模式",
            L"开启后仅在启动游戏期间置空 Host / Url，游戏退出后自动恢复原配置。\n游戏内画面、音频、手柄与 VR 设置请直接使用游戏内 F4 菜单调整。",
            RowKind::Cycle,
            []() -> std::wstring { return g.settings->offline_mode ? L"On" : L"Off"; },
            [](int) { g.settings->offline_mode = !g.settings->offline_mode; g.settings->save(); }
        });
        p.rows.push_back({
            L"RPCN Host",
            L"RPCN 服务器域名或 IP；留空则为离线模式。点击或按 Enter 编辑。",
            RowKind::Text,
            []() -> std::wstring { auto v = cfg_get("RPCN", "Host"); return v.empty() ? L"（空/离线）" : oel::util::to_wide(v); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "Host", oel::util::to_utf8(oel::util::trim_w(s))); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Host")); }
        });
        p.rows.push_back({
            L"RPCN Port",
            L"RPCN TCP 端口（1–65535，默认 31313）。点击或按 Enter 编辑。",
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
            L"对应 [RPCN] BindAddress；留空 (Auto) 自动跟随 RPCN 连接。\n使用 ←/→ 或滚轮在本机网卡间切换。",
            RowKind::Cycle,
            []() -> std::wstring { auto v = cfg_get("RPCN", "BindAddress"); return v.empty() ? L"Auto" : oel::util::to_wide(v); },
            [](int dir) {
                if (!g.adapters_loaded) {
                    g.adapters = oel::net::list_adapters();
                    g.adapters_loaded = true;
                }
                std::vector<std::string> opts = {""};
                for (const auto& a : g.adapters) opts.push_back(oel::util::to_utf8(a.ip));
                auto cur = cfg_get("RPCN", "BindAddress");
                int idx = 0;
                for (size_t i = 0; i < opts.size(); i++) if (opts[i] == cur) idx = (int)i;
                idx = (idx + dir + (int)opts.size()) % (int)opts.size();
                cfg_set("RPCN", "BindAddress", opts[(size_t)idx]);
            }
        });
        p.rows.push_back({
            L"RPCN 账号 (NpId)",
            L"你的 RPCN 登录用户名。点击或按 Enter 编辑。",
            RowKind::Text,
            []() -> std::wstring { auto v = cfg_get("RPCN", "NpId"); return v.empty() ? L"（未设置）" : oel::util::to_wide(v); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "NpId", oel::util::to_utf8(oel::util::trim_w(s))); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "NpId")); }
        });
        p.rows.push_back({
            L"RPCN 密码 (Password)",
            L"RPCN 原始明文密码（写入 config.ini）。点击或按 Enter 重新输入。",
            RowKind::Password,
            []() -> std::wstring { return cfg_get("RPCN", "Password").empty() ? L"（未设置）" : L"••••••••"; },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "Password", oel::util::to_utf8(s)); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Password")); }
        });
        p.rows.push_back({
            L"RPCN Token",
            L"服务器要求的 RPCN 令牌。点击或按 Enter 编辑。",
            RowKind::Text,
            []() -> std::wstring { auto v = cfg_get("RPCN", "Token"); return v.empty() ? L"（未设置）" : oel::util::to_wide(v); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("RPCN", "Token", oel::util::to_utf8(oel::util::trim_w(s))); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("RPCN", "Token")); }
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
            L"游戏后端 HTTP/HTTPS 地址；留空使用内置离线响应。",
            RowKind::Text,
            []() -> std::wstring { auto v = cfg_get("GameServer", "Url"); return v.empty() ? L"（空/离线）" : oel::util::to_wide(v); },
            nullptr, nullptr,
            [](const std::wstring& s, std::wstring&) { return cfg_set("GameServer", "Url", oel::util::to_utf8(oel::util::trim_w(s))); },
            []() -> std::wstring { return oel::util::to_wide(cfg_get("GameServer", "Url")); }
        });
        p.rows.push_back({
            L"使用系统代理",
            L"对应 [GameServer] UseSystemProxy；开启后使用 Windows 系统代理。",
            RowKind::Cycle,
            []() -> std::wstring { return cfg_get("GameServer", "UseSystemProxy", "0") == "1" ? L"On" : L"Off"; },
            [](int) { cfg_set("GameServer", "UseSystemProxy", cfg_get("GameServer", "UseSystemProxy", "0") == "1" ? "0" : "1"); }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 1. RPCN 账户 ====================
    {
        PageDef p{L"RPCN 账户", {}};
        p.rows.push_back({
            L"登录检查 (测试当前账号)",
            L"使用当前 config.ini 中的 Host / Port / NpId / Password / Token 发起 TLS 1.2 登录验证，\n验证成功后立即断开会话（不影响随后启动游戏）。",
            RowKind::Action,
            []() -> std::wstring { return g.rpcn_busy ? L"请求中..." : g.rpcn_check_badge; },
            nullptr,
            []() { start_rpcn_test_login(); }
        });
        p.rows.push_back({
            L"注册新 RPCN 账号...",
            L"打开注册表单，向当前配置的 RPCN 服务器创建新账号（协议 v34）。\n注册成功后将自动保存账号与密码至 config.ini。",
            RowKind::Action,
            []() -> std::wstring { return L"打开表单"; },
            nullptr,
            []() { open_register_form(); }
        });
        p.rows.push_back({
            L"找回 / 重置密码...",
            L"打开密码找回表单：通过绑定邮箱获取重置令牌 (Reset Token) 并重设登录密码。\n重置成功后自动同步新密码至 config.ini。",
            RowKind::Action,
            []() -> std::wstring { return L"打开表单"; },
            nullptr,
            []() { open_recover_form(); }
        });
        p.rows.push_back({
            L"重发邮箱验证 Token",
            L"若注册后未收到激活邮件，可使用当前 config.ini 中的账号与密码请求重发验证 Token\n（同一账号每 24 小时限发一次）。",
            RowKind::Action,
            []() -> std::wstring { return g.rpcn_busy ? L"请求中..." : L"重新发送"; },
            nullptr,
            []() { start_rpcn_resend_token(); }
        });
        p.rows.push_back({
            L"当前目标服务器",
            L"点击跳转至 [RPCN 设置] 修改服务器 Host、Port、账号或 Token。",
            RowKind::Action,
            []() -> std::wstring {
                auto h = cfg_get("RPCN", "Host");
                auto pt = cfg_get("RPCN", "Port", "31313");
                if (h.empty()) return L"未配置";
                return oel::util::to_wide(h + ":" + (pt.empty() ? "31313" : pt));
            },
            nullptr,
            []() { g.page = 0; g.sel = 1; g.scroll = 0; }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 2. TSS 管理 ====================
    {
        PageDef p{L"TSS 管理", {}};
        p.rows.push_back({
            L"查看 TSS 文件列表",
            L"查看当前 TSS 目录中 0..14 基础文件与可选 Slot 15 覆盖层的完整状态。\n重编译版直接使用自带 TSS，启动游戏时不会自动复制或下载。",
            RowKind::Action,
            []() -> std::wstring {
                return std::to_wstring(g.tss_base) + L"/15" + (g.tss_overlay ? L" (+15)" : L"");
            },
            nullptr,
            []() { refresh_tss_cache(); g.sub = SubView::TssList; g.sub_sel = 0; g.sub_scroll = 0; }
        });
        p.rows.push_back({
            L"从本地目录导入 TSS...",
            L"手动选择包含 NPWR04428_00-*.tss 的本地文件夹，复制到当前游戏 TSS 目录。",
            RowKind::Action,
            []() -> std::wstring { return L"浏览..."; },
            nullptr,
            []() {
                auto src = oel::util::browse_folder(g.hwnd, L"选择包含 NPWR04428_00-*.tss 的文件夹");
                if (!src.empty()) {
                    int n = oel::tss::copy_from_folder(src, g.settings->resolve_tss_dir(g.cfg_cache));
                    refresh_tss_cache();
                    show_toast(L"已导入 " + std::to_wstring(n) + L" 个 TSS 文件");
                }
            }
        });
        p.rows.push_back({
            L"导入 Slot 15 覆盖层...",
            L"手动选择单个 .tss 文件作为 NPWR04428_00-15.tss 写入当前 TSS 目录。",
            RowKind::Action,
            []() -> std::wstring { return g.tss_overlay ? L"替换..." : L"选择文件..."; },
            nullptr,
            []() {
                auto f = oel::util::browse_file(g.hwnd, L"选择 Slot 15 覆盖层 TSS 文件", L"TSS 文件 (*.tss)\0*.tss\0所有文件 (*.*)\0*.*\0");
                if (!f.empty()) {
                    if (oel::tss::install_overlay_file(f, g.settings->resolve_tss_dir(g.cfg_cache))) {
                        refresh_tss_cache();
                        show_toast(L"已导入 Slot 15 覆盖层 (NPWR04428_00-15.tss)");
                    } else {
                        show_toast(L"导入 Slot 15 覆盖层失败", true);
                    }
                }
            }
        });
        p.rows.push_back({
            L"移除 Slot 15 覆盖层",
            L"删除当前 TSS 目录中的 NPWR04428_00-15.tss（不影响 0..14 基础文件）。",
            RowKind::Action,
            []() -> std::wstring { return g.tss_overlay ? L"移除" : L"无覆盖层"; },
            nullptr,
            []() {
                if (!g.tss_overlay) { show_toast(L"当前没有 Slot 15 覆盖层"); return; }
                if (MessageBoxW(g.hwnd, L"确定移除 NPWR04428_00-15.tss 吗？", L"移除覆盖层", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    if (oel::tss::remove_overlay_file(g.settings->resolve_tss_dir(g.cfg_cache))) {
                        refresh_tss_cache();
                        show_toast(L"已移除 Slot 15 覆盖层");
                    } else {
                        show_toast(L"移除失败", true);
                    }
                }
            }
        });
        p.rows.push_back({
            L"自定义 TSS 目录 (TssDir)",
            L"对应 config.ini 中的 [Game] TssDir；留空则使用默认 game\\tss。",
            RowKind::Action,
            []() -> std::wstring {
                auto v = cfg_get("Game", "TssDir");
                return v.empty() ? L"默认 (game\\tss)" : fs::path(oel::util::to_wide(v)).filename().wstring();
            },
            nullptr,
            []() {
                fs::path cur = g.settings->resolve_tss_dir(g.cfg_cache);
                auto d = oel::util::browse_folder(g.hwnd, L"选择自定义 TSS 目录", cur.wstring());
                if (!d.empty()) {
                    if (cfg_set("Game", "TssDir", oel::util::to_utf8(d))) {
                        refresh_tss_cache();
                        show_toast(L"已更新 [Game] TssDir");
                    }
                }
            },
            nullptr, nullptr,
            []() -> std::wstring {
                return L"对应 config.ini 中 [Game] TssDir（留空使用默认 game\\tss）。\n当前生效：" +
                       g.settings->resolve_tss_dir(g.cfg_cache).wstring();
            }
        });
        p.rows.push_back({
            L"恢复默认 TSS 目录",
            L"清空 config.ini 中自定义的 [Game] TssDir，恢复使用游戏自带 game\\tss。",
            RowKind::Action,
            []() -> std::wstring { return cfg_get("Game", "TssDir").empty() ? L"已是默认" : L"重置"; },
            nullptr,
            []() {
                if (cfg_get("Game", "TssDir").empty()) { show_toast(L"当前已使用默认 game\\tss"); return; }
                if (cfg_set("Game", "TssDir", "")) {
                    refresh_tss_cache();
                    show_toast(L"已恢复使用默认 game\\tss");
                }
            }
        });
        p.rows.push_back({
            L"打开 TSS 目录",
            L"在资源管理器中打开当前生效的 TSS 文件夹。",
            RowKind::Action,
            []() -> std::wstring { return L"打开"; },
            nullptr,
            []() { oel::util::shell_open(g.settings->resolve_tss_dir(g.cfg_cache).wstring()); }
        });
        p.rows.push_back({
            L"刷新 TSS 状态",
            L"重新扫描当前 TSS 目录中的文件存在性与大小。",
            RowKind::Action,
            []() -> std::wstring { return L"刷新"; },
            nullptr,
            []() { refresh_tss_cache(); show_toast(L"TSS 状态已刷新"); }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 3. 存档工具 ====================
    {
        PageDef p{L"存档工具", {}};
        p.rows.push_back({
            L"当前玩家存档目录",
            L"自动定位 game.exe 同级 tus\\<RPCN账号>（兼容 RPCS3 布局）；点击可手动选择玩家目录。",
            RowKind::Action,
            []() -> std::wstring {
                if (g.save_dir.empty()) return L"未找到";
                return fs::path(g.save_dir).filename().wstring();
            },
            nullptr,
            []() {
                fs::path init = !g.save_dir.empty() ? fs::path(g.save_dir) : g.settings->tus_root();
                auto d = oel::util::browse_folder(g.hwnd, L"选择玩家存档目录（包含 backups\\）", init.wstring());
                if (!d.empty()) {
                    g.settings->save_editor_folder = d;
                    g.settings->save();
                    load_saves_data();
                    show_toast(L"已加载存档目录：" + d);
                }
            },
            nullptr, nullptr,
            []() -> std::wstring {
                if (g.save_dir.empty()) {
                    return L"未检测到存档目录。联机保存一次后游戏会自动在 tus\\<账号>\\backups\\ 生成备份。\n当前 TUS 根：" +
                           g.settings->tus_root().wstring();
                }
                return L"修改均写入 <账号>\\<槽位>.tdt.restore（原 backups\\ 文件保持不变），下次联机启动生效。\n当前目录：" + g.save_dir;
            }
        });
        p.rows.push_back({
            L"可扩展字段编辑器 (save_fields.ini)",
            L"展开全部可编辑字段（支持搜索与 479+ 字段大表滚动）；修改后自动重算 CRC-32/BZIP2 并暂存 .tdt.restore。",
            RowKind::Action,
            []() -> std::wstring { return std::to_wstring(g.save_fields.size()) + L" 项"; },
            nullptr,
            []() { load_saves_data(); g.sub = SubView::SaveFields; g.sub_sel = 0; g.sub_scroll = 0; }
        });
        p.rows.push_back({
            L"编辑 save_fields.ini",
            L"打开启动器同目录的 save_fields.ini（免编译扩展任意 Slot 2/3/4 字段）。",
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
            L"将 Slot 4 惩罚等级清零并暂存 00000000000000000004.tdt.restore。",
            RowKind::Action,
            []() -> std::wstring { return g.has_s4 ? std::to_wstring(g.s4.get_u32_at(0x0040)) : L"--"; },
            nullptr,
            []() {
                if (!g.has_s4) { show_toast(L"未加载 Slot 4 存档备份", true); return; }
                g.s4.set_u32_at(0x0040, 0);
                std::wstring e;
                if (g.s4.save_and_stage(e)) { load_saves_data(); show_toast(L"Penalty Rank 已清零并暂存 .tdt.restore"); }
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
                if (!g.has_s3) { show_toast(L"未加载 Slot 3 存档备份", true); return; }
                g.s3.set_coop_rate(oel::saves::COOP_RATE_FLOOR);
                std::wstring e;
                if (g.s3.save_and_stage(e)) { load_saves_data(); show_toast(L"Co-Op 匹配率已设为 1550 并暂存 .tdt.restore"); }
                else show_toast(e, true);
            }
        });
        p.rows.push_back({
            L"解锁活动机体 (Slot 3)",
            L"解锁 10 架往期活动限定机体（首次自动创建 .before-unlocks.json 回滚快照）。",
            RowKind::Action,
            []() -> std::wstring { return L"执行"; },
            nullptr,
            []() { run_unlock(0); }
        });
        p.rows.push_back({
            L"解锁全部自定义 (Slot 3)",
            L"一键解锁全部涂装、徽章、昵称与无线电语音（首次自动创建回滚快照）。",
            RowKind::Action,
            []() -> std::wstring { return L"执行"; },
            nullptr,
            []() { run_unlock(5); }
        });
        p.rows.push_back({
            L"回滚所有解锁",
            L"将首次解锁前保存的 .before-unlocks.json 快照暂存为 Slot 3 .tdt.restore。",
            RowKind::Action,
            []() -> std::wstring { return L"回滚"; },
            nullptr,
            []() {
                auto snap = oel::saves::read_unlock_snapshot(g.save_dir);
                if (snap.empty() || !oel::util::safe_is_file(snap)) { show_toast(L"未找到解锁前快照", true); return; }
                if (MessageBoxW(g.hwnd, L"确定回滚到首次解锁前的快照吗？", L"确认回滚", MB_YESNO | MB_ICONWARNING) == IDYES) {
                    bool ok = false;
                    auto d = oel::util::read_file_bytes(snap, &ok);
                    if (ok && oel::util::write_file_atomic(fs::path(g.save_dir) / L"00000000000000000003.tdt.restore", d.data(), d.size())) {
                        load_saves_data();
                        show_toast(L"已暂存解锁前快照 (00000000000000000003.tdt.restore)");
                    } else show_toast(L"写入回滚快照失败", true);
                }
            }
        });
        p.rows.push_back({
            L"TUS 备份列表与恢复",
            L"浏览 tus\\<账号>\\backups\\ 下的全部自动备份，点击即复制为对应槽位的 .tdt.restore。",
            RowKind::Action,
            []() -> std::wstring { return std::to_wstring(g.backups.size()) + L" 份备份"; },
            nullptr,
            []() { load_saves_data(); g.sub = SubView::SaveBackups; g.sub_sel = 0; g.sub_scroll = 0; }
        });
        p.rows.push_back({
            L"清除待恢复暂存 (.tdt.restore)",
            L"取消当前目录下所有尚未被游戏读取消耗的 .tdt.restore 哨兵文件。",
            RowKind::Action,
            []() -> std::wstring {
                return g.staged_restore_count > 0
                    ? (L"已暂存 " + std::to_wstring(g.staged_restore_count) + L" 个")
                    : L"无暂存";
            },
            nullptr,
            []() {
                if (g.save_dir.empty() || g.staged_restore_count == 0) { show_toast(L"当前没有待恢复的 .tdt.restore 文件"); return; }
                int n = oel::saves::clear_staged_restores(g.save_dir);
                load_saves_data();
                show_toast(L"已清除 " + std::to_wstring(n) + L" 个待恢复暂存文件");
            }
        });
        p.rows.push_back({
            L"新游戏覆盖 (New Game Override)",
            L"为当前账号的所有槽位写入 0 字节 .tdt.restore 空哨兵，下次联机读取将视为空存档重新开局。",
            RowKind::Action,
            []() -> std::wstring { return L"执行"; },
            nullptr,
            []() {
                std::wstring npid = oel::util::to_wide(cfg_get("RPCN", "NpId"));
                if (npid.empty() && g.save_dir.empty()) { show_toast(L"请先设置 [RPCN] NpId 或选择玩家存档目录", true); return; }
                std::wstring target_lbl = !g.save_dir.empty() ? g.save_dir : (g.settings->tus_root() / npid).wstring();
                if (MessageBoxW(g.hwnd, (L"将在以下目录写入 0 字节空哨兵（会触发重新开局，请确认已有备份）：\n" + target_lbl + L"\n\n是否继续？").c_str(),
                                L"新游戏覆盖", MB_YESNO | MB_ICONWARNING) == IDYES) {
                    int n = oel::saves::stage_new_game(g.settings->tus_root(), npid, g.save_dir);
                    load_saves_data();
                    show_toast(L"已写入 " + std::to_wstring(n) + L" 个空哨兵槽位");
                }
            }
        });
        p.rows.push_back({
            L"自定义 TUS 根目录",
            L"默认使用 game.exe 同级 tus\\；如需读取 RPCS3 备份也可指向外部 tus 目录。",
            RowKind::Action,
            []() -> std::wstring {
                return g.settings->save_tus_root.empty() ? L"默认 (游戏\\tus)" : fs::path(g.settings->save_tus_root).filename().wstring();
            },
            nullptr,
            []() {
                auto d = oel::util::browse_folder(g.hwnd, L"选择 TUS 根目录", g.settings->tus_root().wstring());
                if (!d.empty()) {
                    g.settings->save_tus_root = d;
                    g.settings->save_editor_folder.clear();
                    g.settings->save();
                    load_saves_data();
                    show_toast(L"已更新 TUS 根目录");
                }
            },
            nullptr, nullptr,
            []() -> std::wstring {
                return L"默认 game.exe 同级 tus\\（留空即使用默认）。\n当前 TUS 根：" + g.settings->tus_root().wstring();
            }
        });
        p.rows.push_back({
            L"打开存档目录",
            L"在资源管理器中打开当前玩家存档目录（或 tus 根目录）。",
            RowKind::Action,
            []() -> std::wstring { return L"打开"; },
            nullptr,
            []() {
                fs::path target = !g.save_dir.empty() ? fs::path(g.save_dir) : g.settings->tus_root();
                if (!oel::util::safe_is_dir(target)) { std::error_code ec; fs::create_directories(target, ec); }
                oel::util::shell_open(target.wstring());
            }
        });
        g.pages.push_back(std::move(p));
    }

    // ==================== 4. 启动器与工具 ====================
    {
        PageDef p{L"启动器与工具", {}};
        p.rows.push_back({
            L"游戏目录 (game.exe)",
            L"点击或按 Enter 选择包含 game.exe 的目录；移动游戏文件夹后可随时修改。",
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
            },
            nullptr, nullptr,
            []() -> std::wstring {
                return L"选择包含 game.exe 与 config.ini 的目录。\n当前路径：" + g.settings->game_dir;
            }
        });
        p.rows.push_back({
            L"游戏资源文件夹 (game / UsrDir)",
            L"选择游戏资源根目录（含 USRDIR / EBOOT.ELF / tss）或直接选择 USRDIR；写入 config.ini。",
            RowKind::Action,
            []() -> std::wstring {
                auto v = cfg_get("Game", "UsrDir");
                if (v.empty()) return L"默认 (game\\USRDIR)";
                fs::path fp = oel::util::to_wide(v);
                std::wstring nm = fp.filename().wstring();
                if (oel::util::iequals_w(nm, L"USRDIR") && fp.has_parent_path()) {
                    std::wstring par = fp.parent_path().filename().wstring();
                    if (!par.empty()) return par + L"\\USRDIR";
                }
                return nm;
            },
            nullptr,
            []() {
                fs::path cur = g.settings->resolve_usrdir(g.cfg_cache);
                fs::path init = oel::util::safe_is_dir(cur) ? cur : fs::path(g.settings->game_dir);
                auto d = oel::util::browse_folder(g.hwnd, L"选择 game 资源文件夹（包含 USRDIR / EBOOT.ELF）或直接选择 USRDIR", init.wstring());
                if (d.empty()) return;

                fs::path sel(d);
                fs::path sub_usr = sel / L"USRDIR";
                bool picked_root = oel::util::safe_is_dir(sub_usr);
                fs::path usr_target = picked_root ? sub_usr : sel;
                fs::path base_dir = picked_root ? sel : sel.parent_path();

                if (!cfg_set("Game", "UsrDir", oel::util::to_utf8(usr_target.wstring()))) return;

                std::wstring summary = L"已设置 UsrDir";
                // Auto-detect EBOOT.ELF / EBOOT.elf in resource root (game) or inside USRDIR
                fs::path found_eboot;
                for (const fs::path& dir : {base_dir, usr_target}) {
                    for (auto name : {L"EBOOT.ELF", L"EBOOT.elf"}) {
                        fs::path cand = dir / name;
                        if (oel::util::safe_is_file(cand)) { found_eboot = cand; break; }
                    }
                    if (!found_eboot.empty()) break;
                }
                if (!found_eboot.empty() && (picked_root || cfg_get("Game", "Eboot").empty())) {
                    if (cfg_set("Game", "Eboot", oel::util::to_utf8(found_eboot.wstring()))) {
                        summary += L" / Eboot";
                    }
                }
                // Auto-detect tss folder when user selected the game resource root
                if (picked_root) {
                    fs::path sub_tss = sel / L"tss";
                    if (oel::util::safe_is_dir(sub_tss)) {
                        if (cfg_set("Game", "TssDir", oel::util::to_utf8(sub_tss.wstring()))) {
                            summary += L" / TssDir";
                        }
                    }
                }
                refresh_tss_cache();
                show_toast(summary + L"：" + usr_target.wstring());
            },
            nullptr, nullptr,
            []() -> std::wstring {
                return L"选择 game 资源文件夹（自动关联 USRDIR、EBOOT.ELF、tss）或直接选 USRDIR。\n当前 UsrDir：" +
                       g.settings->resolve_usrdir(g.cfg_cache).wstring();
            }
        });
        p.rows.push_back({
            L"EBOOT 文件 (Eboot)",
            L"单独指定 EBOOT.ELF / EBOOT.elf 文件路径（对应 config.ini 中 [Game] Eboot）。",
            RowKind::Action,
            []() -> std::wstring {
                auto v = cfg_get("Game", "Eboot");
                return v.empty() ? L"默认 (game\\EBOOT.ELF)" : fs::path(oel::util::to_wide(v)).filename().wstring();
            },
            nullptr,
            []() {
                fs::path cur = g.settings->resolve_eboot(g.cfg_cache);
                std::wstring init = oel::util::safe_is_file(cur) ? cur.wstring() : L"";
                auto f = oel::util::browse_file(g.hwnd, L"选择 EBOOT.ELF 文件", L"ELF 文件 (*.elf;*.ELF)\0*.elf;*.ELF\0所有文件 (*.*)\0*.*\0", init);
                if (!f.empty()) {
                    if (cfg_set("Game", "Eboot", oel::util::to_utf8(f))) {
                        show_toast(L"已更新 [Game] Eboot：" + f);
                    }
                }
            },
            nullptr, nullptr,
            []() -> std::wstring {
                return L"对应 config.ini 中 [Game] Eboot（留空使用默认 game\\EBOOT.ELF）。\n当前生效：" +
                       g.settings->resolve_eboot(g.cfg_cache).wstring();
            }
        });
        p.rows.push_back({
            L"恢复默认资源路径",
            L"清空 config.ini 中的 [Game] UsrDir / Eboot / TssDir，恢复使用 game.exe 同级 game\\ 目录。",
            RowKind::Action,
            []() -> std::wstring {
                bool custom = !cfg_get("Game", "UsrDir").empty() || !cfg_get("Game", "Eboot").empty() || !cfg_get("Game", "TssDir").empty();
                return custom ? L"重置" : L"已是默认";
            },
            nullptr,
            []() {
                bool custom = !cfg_get("Game", "UsrDir").empty() || !cfg_get("Game", "Eboot").empty() || !cfg_get("Game", "TssDir").empty();
                if (!custom) { show_toast(L"当前已使用默认 game\\ 资源路径"); return; }
                cfg_set("Game", "UsrDir", "");
                cfg_set("Game", "Eboot", "");
                cfg_set("Game", "TssDir", "");
                refresh_tss_cache();
                show_toast(L"已清空自定义路径，恢复默认 game\\ 目录");
            }
        });
        p.rows.push_back({
            L"主页窗口缩放比例",
            L"启动器窗口相对屏幕分辨率的缩放百分比（40%–90%，默认 60%，保持 16:9）。\n支持滚轮或 ←/→ 实时调整。",
            RowKind::Cycle,
            []() -> std::wstring {
                int pct = g.settings->window_scale_pct;
                return std::to_wstring(pct) + (pct == 60 ? L"% (默认)" : L"%");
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
                fs::path usr = g.settings->resolve_usrdir(g.cfg_cache);
                fs::path ebt = g.settings->resolve_eboot(g.cfg_cache);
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
            L"清除针对 game.exe 的 Block 规则并添加入站 Allow（需要一次管理员授权）。",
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
            L"检查 OEL 上游更新",
            L"通过原生 WinHTTP 查询 GitHub Releases 最新版本。",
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
        p.rows.push_back({ L"打开 config.ini",   L"用默认文本编辑器打开游戏 config.ini。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->config_ini().wstring()); } });
        p.rows.push_back({ L"打开 run.txt 日志", L"查看游戏运行日志 logs\\run.txt。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->log_path().wstring()); } });
        p.rows.push_back({ L"打开游戏目录",      L"在资源管理器中打开游戏根目录。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(g.settings->game_dir); } });
        p.rows.push_back({ L"打开启动器目录",    L"打开 OEL-Recomp-Launcher.exe 所在目录（含 launcher.ini）。", RowKind::Action, [](){ return L"打开"; }, nullptr, [](){ oel::util::shell_open(oel::util::exe_dir().wstring()); } });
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
    if (!g.edit_ctrl || g.edit_row_abs == -1) return;
    std::wstring val = oel::util::get_win_text(g.edit_ctrl);
    int idx = g.edit_row_abs;
    cancel_inline_edit();

    if (g.sub == SubView::SaveFields) {
        if (idx == -2) {
            g.field_filter = val;
            rebuild_field_filter();
            g.sub_sel = 0; g.sub_scroll = 0;
        } else if (idx >= 0 && (size_t)idx < g.save_fields.size() && g.save_val_loaded[(size_t)idx]) {
            const auto& f = g.save_fields[(size_t)idx];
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
                if (ok) {
                    g.staged_restore_count = oel::saves::count_staged_restores(g.save_dir);
                    show_toast(L"已写入并暂存 .tdt.restore：" + f.label + L" = " + std::to_wstring(uv));
                } else show_toast(e, true);
            } catch (...) {
                show_toast(L"请输入有效的非负整数", true);
            }
        }
    } else if (g.sub == SubView::RpcnRegister || g.sub == SubView::RpcnRecover) {
        if (idx >= 0 && (size_t)idx < g.sub_rows.size() && g.sub_rows[(size_t)idx].commit_text) {
            std::wstring err;
            if (!g.sub_rows[(size_t)idx].commit_text(val, err)) {
                show_toast(err.empty() ? L"输入无效" : err, true);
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
    oel::request_redraw();
}

void draw_bullet_icon(Graphics& gr, float x, float y, float sz, const Color& col) {
    float sw = std::max(1.1f, sz * 0.10f);
    Pen box_p(col, sw);
    gr.DrawRectangle(&box_p, x, y, sz, sz);

    Pen chev_p(col, std::max(1.1f, sz * 0.11f));
    chev_p.SetLineJoin(LineJoinMiter);
    chev_p.SetStartCap(LineCapSquare);
    chev_p.SetEndCap(LineCapSquare);
    PointF chev[3] = {
        PointF(x + sz * 0.20f, y + sz * 0.20f),
        PointF(x + sz * 0.58f, y + sz * 0.50f),
        PointF(x + sz * 0.20f, y + sz * 0.80f),
    };
    gr.DrawLines(&chev_p, chev, 3);
}

void draw_triangle(Graphics& gr, float cx, float cy, float sz, bool right, const Color& col) {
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
    gr.DrawPolygon(&p, pts, 3);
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

void paint_subview(Graphics& gr, float s) {
    float mx = g.rc_list_panel.X;
    float my = g.rc_list_panel.Y;
    float mw = (g.win_w - mx * 2.0f);
    float mh = g.rc_help_panel.Y - my - 14.0f * s;
    g.rc_sub_panel = RectF(mx, my, mw, mh);

    draw_panel_box(gr, g.rc_sub_panel, Color(242, 11, 22, 38), COL_BORDER);

    Font& f_hdr = *g.fonts.f_hdr;
    Font& f_row = *g.fonts.f_body;
    Font& f_key = *g.fonts.f_key;
    SolidBrush tb_hdr(COL_TEXT_HDR), tb_row(COL_TEXT), tb_sel(COL_TEXT_SEL), tb_ok(COL_GREEN), tb_err(COL_RED), tb_dim(COL_TEXT_DIM);

    std::wstring title;
    if (g.sub == SubView::TssList) title = L"[ TSS 文件列表 (0..14 基础文件 + 可选 Slot 15 覆盖层) ]";
    else if (g.sub == SubView::VerifyReport) title = L"[ SHA-256 校验报告 ]";
    else if (g.sub == SubView::RpcnRegister) title = L"[ 注册新 RPCN 账号 — 点击或按 Enter 填写表单 ]";
    else if (g.sub == SubView::RpcnRecover) title = L"[ 找回 / 重置 RPCN 密码 — 步骤 1 获取令牌，步骤 2 重设密码 ]";
    else if (g.sub == SubView::SaveFields) title = L"[ 存档字段编辑器 — 共 " + std::to_wstring(g.filtered_field_indices.size()) + L" 项 ]";
    else if (g.sub == SubView::SaveBackups) title = L"[ TUS 自动备份列表 — 点击或按 Enter 复制为 .tdt.restore ]";

    gr.DrawString(title.c_str(), -1, &f_hdr, PointF(mx + 14.0f * s, my + 8.0f * s), &tb_hdr);

    g.rc_sub_close = RectF(mx + mw - 102.0f * s, my + 7.0f * s, 90.0f * s, 24.0f * s);
    draw_keycap(gr, f_key, RectF(g.rc_sub_close.X, g.rc_sub_close.Y + 1.0f * s, 38.0f * s, 22.0f * s), L"Esc");
    gr.DrawString(L"返回", -1, &f_row, PointF(g.rc_sub_close.X + 44.0f * s, g.rc_sub_close.Y + 2.0f * s), &tb_hdr);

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

    float list_y = my + 38.0f * s;
    Pen div(COL_BORDER_DIM, 1.0f);
    gr.DrawLine(&div, mx, list_y - 2.0f * s, mx + mw, list_y - 2.0f * s);

    bool is_form = (g.sub == SubView::RpcnRegister || g.sub == SubView::RpcnRecover);
    int total = (g.sub == SubView::TssList) ? (int)g.tss_items.size()
              : (g.sub == SubView::VerifyReport) ? (int)g.verify_report.files.size()
              : (g.sub == SubView::SaveFields) ? (int)g.filtered_field_indices.size()
              : (g.sub == SubView::SaveBackups) ? (int)g.backups.size()
              : (int)g.sub_rows.size();
    float rh = is_form ? (36.0f * s) : (28.0f * s);
    int vis = std::max(1, (int)((my + mh - list_y - 8.0f * s) / rh));
    g.sub_scroll = std::clamp(g.sub_scroll, 0, std::max(0, total - vis));
    g.sub_sel = std::clamp(g.sub_sel, 0, std::max(0, total - 1));

    g.sub_row_rects.clear();
    g.sub_visible_indices.clear();

    StringFormat sf_l, sf_c;
    sf_l.SetAlignment(StringAlignmentNear); sf_l.SetLineAlignment(StringAlignmentCenter);
    sf_l.SetFormatFlags(StringFormatFlagsNoWrap); sf_l.SetTrimming(StringTrimmingEllipsisCharacter);
    sf_c.SetAlignment(StringAlignmentCenter); sf_c.SetLineAlignment(StringAlignmentCenter);
    sf_c.SetFormatFlags(StringFormatFlagsNoWrap); sf_c.SetTrimming(StringTrimmingEllipsisCharacter);

    for (int i = 0; i < vis && (g.sub_scroll + i) < total; i++) {
        int idx = g.sub_scroll + i;
        RectF rr(mx + 1.0f, list_y + i * rh, mw - 2.0f, rh);
        g.sub_row_rects.push_back(rr);
        g.sub_visible_indices.push_back(idx);

        bool is_sel = (idx == g.sub_sel);
        if (is_sel) {
            LinearGradientBrush hb(PointF(rr.X, rr.Y), PointF(rr.X, rr.Y + rr.Height), COL_HIGHLIGHT, COL_HIGHLIGHT2);
            gr.FillRectangle(&hb, rr);
        }
        SolidBrush* tb = is_sel ? &tb_sel : &tb_row;

        if (is_form) {
            const auto& row = g.sub_rows[(size_t)idx];
            float bsz = 12.0f * s;
            draw_bullet_icon(gr, rr.X + 16.0f * s, rr.Y + (rr.Height - bsz) * 0.5f, bsz, is_sel ? COL_TEXT_SEL : COL_TEXT);
            Font& rf = is_sel ? *g.fonts.f_row_b : *g.fonts.f_row;
            gr.DrawString(row.label.c_str(), -1, &rf,
                          RectF(rr.X + 38.0f * s, rr.Y, rr.Width * 0.44f - 38.0f * s, rr.Height), &sf_l,
                          row.kind == RowKind::Action && !is_sel ? &tb_ok : tb);
            std::wstring val = row.get_value ? row.get_value() : L"";
            SolidBrush* vc = (row.kind == RowKind::Action) ? (is_sel ? &tb_sel : &tb_ok)
                           : (val == L"（点击输入）" && !is_sel ? &tb_dim : tb);
            gr.DrawString(val.c_str(), -1, &rf,
                          RectF(rr.X + rr.Width * 0.46f, rr.Y, rr.Width * 0.50f, rr.Height), &sf_c, vc);
        } else if (g.sub == SubView::TssList) {
            const auto& it = g.tss_items[(size_t)idx];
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
            gr.DrawString(f.label.c_str(), -1, &f_row, PointF(rr.X + 60.0f * s, rr.Y + 4.0f * s), tb);
            gr.DrawString(f.fmt_name().c_str(), -1, &f_row, PointF(rr.X + mw * 0.54f, rr.Y + 4.0f * s), &tb_dim);
            gr.DrawString(offb, -1, &f_row, PointF(rr.X + mw * 0.63f, rr.Y + 4.0f * s), &tb_dim);
            std::wstring vs = g.save_val_loaded[(size_t)fi] ? std::to_wstring(g.save_vals[(size_t)fi]) : L"--";
            StringFormat sf_r; sf_r.SetAlignment(StringAlignmentFar); sf_r.SetLineAlignment(StringAlignmentCenter);
            gr.DrawString(vs.c_str(), -1, &f_row, RectF(rr.X + mw * 0.72f, rr.Y, mw * 0.25f, rr.Height), &sf_r, tb);
        } else if (g.sub == SubView::SaveBackups) {
            const auto& b = g.backups[(size_t)idx];
            std::wstring info = b.account + L"   |   " + b.date + L"  " + b.time_s + L"   |   " + b.slot + L"   |   " + std::to_wstring(b.size_kb) + L" KB";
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

void trigger_sub_action(int idx) {
    if (g.sub == SubView::SaveFields) {
        if (idx < 0 || (size_t)idx >= g.filtered_field_indices.size()) return;
        int fi = g.filtered_field_indices[(size_t)idx];
        if (!g.save_val_loaded[(size_t)fi]) { show_toast(L"未加载对应 Slot 的存档备份", true); return; }
        RectF tr;
        for (size_t i = 0; i < g.sub_visible_indices.size(); i++) {
            if (g.sub_visible_indices[i] == idx) {
                const auto& rr = g.sub_row_rects[i];
                tr = RectF(rr.X + rr.Width * 0.72f, rr.Y + 2.0f * g.s, rr.Width * 0.25f, rr.Height - 4.0f * g.s);
                break;
            }
        }
        start_inline_edit(fi, tr, std::to_wstring(g.save_vals[(size_t)fi]), false);
        oel::request_redraw();
        return;
    }
    if (g.sub == SubView::SaveBackups) {
        if (idx < 0 || (size_t)idx >= g.backups.size()) return;
        const auto& b = g.backups[(size_t)idx];
        bool ok = false;
        auto data = oel::util::read_file_bytes(b.file_path, &ok);
        if (ok && oel::util::write_file_atomic(b.slot_dir / (b.slot + L".tdt.restore"), data.data(), data.size())) {
            load_saves_data();
            show_toast(L"已复制为恢复哨兵：" + b.account + L" / " + b.date + L" " + b.time_s);
        } else {
            show_toast(L"暂存备份失败", true);
        }
        oel::request_redraw();
        return;
    }
    if (g.sub != SubView::RpcnRegister && g.sub != SubView::RpcnRecover) return;
    if (idx < 0 || (size_t)idx >= g.sub_rows.size()) return;
    auto& row = g.sub_rows[(size_t)idx];
    if (row.kind == RowKind::Action && row.activate) {
        row.activate();
    } else if ((row.kind == RowKind::Text || row.kind == RowKind::Password) && row.commit_text) {
        RectF tr;
        for (size_t i = 0; i < g.sub_visible_indices.size(); i++) {
            if (g.sub_visible_indices[i] == idx) {
                const auto& rr = g.sub_row_rects[i];
                tr = RectF(rr.X + rr.Width * 0.48f, rr.Y + 4.0f * g.s, rr.Width * 0.48f, rr.Height - 8.0f * g.s);
                break;
            }
        }
        std::wstring init = row.get_edit_raw ? row.get_edit_raw() : L"";
        start_inline_edit(idx, tr, init, row.kind == RowKind::Password);
    }
    oel::request_redraw();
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
    oel::request_redraw();
}

} // namespace

namespace oel::hud {

void init(HWND hwnd, HINSTANCE hInst, LauncherSettings* settings) {
    g.hwnd = hwnd;
    g.hInst = hInst;
    g.settings = settings;
    g.edit_bg = CreateSolidBrush(RGB(12, 24, 42));
    build_pages();
    refresh_fw_async();
}

void shutdown() {
    cancel_inline_edit();
    g.fonts.reset();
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
    ensure_saves_loaded_for_page();
    oel::request_redraw();
}

void close() {
    cancel_inline_edit();
    g.sub = SubView::None;
    g.open = false;
    oel::request_redraw();
}

void refresh_status() {
    refresh_cached_status();
    if (g.open) oel::request_redraw();
}

void paint(Graphics& gr, int win_w, int win_h) {
    if (!g.open) return;
    g.win_w = win_w;
    g.win_h = win_h;
    float s = std::clamp(win_h / 648.0f, 0.72f, 1.50f);
    g.s = s;
    g.fonts.ensure(s);

    Font& f_title = *g.fonts.f_title;
    Font& f_hdr   = *g.fonts.f_hdr;
    Font& f_row   = *g.fonts.f_row;
    Font& f_row_b = *g.fonts.f_row_b;
    Font& f_body  = *g.fonts.f_body;
    Font& f_key   = *g.fonts.f_key;
    SolidBrush tb_hdr(COL_TEXT_HDR), tb_row(COL_TEXT), tb_sel(COL_TEXT_SEL), tb_amber(COL_AMBER), tb_dim(COL_TEXT_DIM), tb_ok(COL_GREEN);

    float pad_x = 58.0f * s;
    float top_y = 34.0f * s;
    float list_w = std::min(680.0f * s, win_w - pad_x * 2.0f);

    // 1. [ 设置 ] Top Header Strip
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

    g.rc_close_badge = RectF(title_rc.X + title_rc.Width - 106.0f * s, title_rc.Y + 6.0f * s, 96.0f * s, 26.0f * s);
    draw_keycap(gr, f_key, RectF(g.rc_close_badge.X, g.rc_close_badge.Y + 2.0f * s, 38.0f * s, 22.0f * s), L"Esc");
    gr.DrawString(L"关闭", -1, &f_row, RectF(g.rc_close_badge.X + 44.0f * s, g.rc_close_badge.Y, 50.0f * s, g.rc_close_badge.Height), &sf_l, &tb_hdr);

    // 2. Bottom Description & Status Panels
    float bot_h = 104.0f * s;
    float bot_y = win_h - bot_h - 46.0f * s;
    float status_w = std::min(310.0f * s, (win_w - pad_x * 2.0f) * 0.36f);
    float help_w = (win_w - pad_x * 2.0f) - status_w - 16.0f * s;

    g.rc_help_panel = RectF(pad_x, bot_y, help_w, bot_h);
    g.rc_status_panel = RectF(pad_x + help_w + 16.0f * s, bot_y, status_w, bot_h);

    draw_panel_box(gr, g.rc_help_panel, COL_HELP_FILL, COL_BORDER_DIM);
    draw_panel_box(gr, g.rc_status_panel, COL_HELP_FILL, COL_BORDER_DIM);

    // Right-side [ 状态 ] readout (purely memory-cached, zero disk I/O)
    {
        float rx = g.rc_status_panel.X + 14.0f * s;
        float ry = g.rc_status_panel.Y + 8.0f * s;
        float rw = g.rc_status_panel.Width - 28.0f * s;
        float lh = 21.5f * s;
        auto draw_kv = [&](int row, const wchar_t* k, const std::wstring& v, SolidBrush* vc = nullptr) {
            RectF r(rx, ry + row * lh, rw, lh);
            gr.DrawString(k, -1, &f_body, r, &sf_l, &tb_dim);
            gr.DrawString(v.c_str(), -1, &f_body, RectF(rx + 84.0f * s, r.Y, rw - 84.0f * s, lh), &sf_r, vc ? vc : &tb_hdr);
        };
        std::string host = cfg_get("RPCN", "Host");
        std::wstring mode_v = g.settings->offline_mode ? L"临时离线" : (host.empty() ? L"离线" : oel::util::to_wide(host));
        draw_kv(0, L"[ RPCN ]", mode_v, (!g.settings->offline_mode && !host.empty()) ? &tb_ok : &tb_dim);
        std::string npid = cfg_get("RPCN", "NpId");
        draw_kv(1, L"[ 账号 ]", npid.empty() ? L"未设置" : oel::util::to_wide(npid));
        std::wstring tss_v = std::to_wstring(g.tss_base) + L"/15" + (g.tss_overlay ? L" (+15)" : L"");
        draw_kv(2, L"[ TSS ]", tss_v, g.tss_base >= 15 ? &tb_ok : &tb_amber);
        draw_kv(3, L"[ 防火墙 ]", g.fw_state_txt, g.fw_ok ? &tb_ok : &tb_amber);
    }

    // 3. Category Header Strip: < [Q]   <Title>   [E] >
    float list_y = title_rc.Y + title_rc.Height + 10.0f * s;
    g.rc_hdr_bar = RectF(pad_x, list_y, list_w, 36.0f * s);
    float avail_h = bot_y - (list_y + 36.0f * s) - 16.0f * s;
    float row_h = 33.0f * s;
    g.max_visible_rows = std::max(5, (int)(avail_h / row_h));
    g.rc_list_panel = RectF(pad_x, list_y, list_w, 36.0f * s + g.max_visible_rows * row_h + 6.0f * s);

    if (g.sub != SubView::None) {
        paint_subview(gr, s);
    } else {
        draw_panel_box(gr, g.rc_list_panel, COL_LIST_FILL, COL_BORDER);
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

        if (total > g.max_visible_rows) {
            float track_h = g.max_visible_rows * row_h;
            float bar_h = std::max(24.0f * s, track_h * ((float)g.max_visible_rows / (float)total));
            float bar_y = ry0 + (track_h - bar_h) * ((float)g.scroll / (float)(total - g.max_visible_rows));
            SolidBrush sb(Color(180, 120, 170, 215));
            gr.FillRectangle(&sb, g.rc_list_panel.X + g.rc_list_panel.Width - 6.0f * s, bar_y, 4.0f * s, bar_h);
        }

        // Right-side category quick list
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

    // 4. [ 说明 ] or active toast
    {
        std::wstring help_txt;
        bool use_toast = (!g.toast.empty() && GetTickCount() < g.toast_until);
        if (use_toast) {
            help_txt = g.toast;
        } else if (g.sub == SubView::SaveFields) {
            help_txt = L"点击或按 Enter 编辑数值并自动重算 CRC-32/BZIP2 写入 .tdt.restore（原备份保留）；\n点击右上角搜索框可按名称快速筛选全部字段。";
        } else if (g.sub == SubView::SaveBackups) {
            help_txt = L"选择任意自动备份后点击或按 Enter，即复制为对应账号目录下的 <槽位>.tdt.restore（下次联机生效）。";
        } else if ((g.sub == SubView::RpcnRegister || g.sub == SubView::RpcnRecover) &&
                   g.sub_sel >= 0 && (size_t)g.sub_sel < g.sub_rows.size()) {
            const auto& r = g.sub_rows[(size_t)g.sub_sel];
            help_txt = r.get_help ? r.get_help() : r.help;
        } else if (g.sub != SubView::None) {
            help_txt = L"按 Esc 或点击右上角「返回」回到设置菜单；可使用滚轮或 ↑↓ 浏览列表。";
        } else if (g.page >= 0 && (size_t)g.page < g.pages.size() && g.sel >= 0 && (size_t)g.sel < g.pages[(size_t)g.page].rows.size()) {
            const auto& r = g.pages[(size_t)g.page].rows[(size_t)g.sel];
            help_txt = r.get_help ? r.get_help() : r.help;
        }
        RectF hr(g.rc_help_panel.X + 16.0f * s, g.rc_help_panel.Y + 12.0f * s,
                 g.rc_help_panel.Width - 32.0f * s, g.rc_help_panel.Height - 24.0f * s);
        StringFormat sf_wrap;
        sf_wrap.SetAlignment(StringAlignmentNear);
        sf_wrap.SetLineAlignment(StringAlignmentNear);
        gr.DrawString(help_txt.c_str(), -1, &f_body, hr, &sf_wrap, use_toast && g.toast_is_err ? &tb_amber : &tb_hdr);
    }

    // 5. Footer keycap legend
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

bool on_mouse_move(int x, int y) {
    if (!g.open) return false;
    float fx = (float)x, fy = (float)y;
    if (g.sub != SubView::None) {
        for (size_t i = 0; i < g.sub_row_rects.size(); i++) {
            if (g.sub_row_rects[i].Contains(fx, fy)) {
                if (g.sub_sel != g.sub_visible_indices[i]) {
                    g.sub_sel = g.sub_visible_indices[i];
                    oel::request_redraw();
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
                oel::request_redraw();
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
            oel::request_redraw();
            return true;
        }
        if (g.sub == SubView::SaveFields && g.rc_sub_search.Contains(fx, fy)) {
            start_inline_edit(-2, g.rc_sub_search, g.field_filter, false);
            return true;
        }
        if (g.sub == SubView::RpcnRegister || g.sub == SubView::RpcnRecover ||
            g.sub == SubView::SaveFields || g.sub == SubView::SaveBackups) {
            for (size_t i = 0; i < g.sub_row_rects.size(); i++) {
                if (g.sub_row_rects[i].Contains(fx, fy)) {
                    g.sub_sel = g.sub_visible_indices[i];
                    trigger_sub_action(g.sub_sel);
                    return true;
                }
            }
        }
        return true;
    }

    if (g.rc_close_badge.Contains(fx, fy)) { close(); return true; }
    if (g.rc_prev_page.Contains(fx, fy)) {
        g.page = (g.page + (int)g.pages.size() - 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        ensure_saves_loaded_for_page();
        oel::request_redraw();
        return true;
    }
    if (g.rc_next_page.Contains(fx, fy)) {
        g.page = (g.page + 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        ensure_saves_loaded_for_page();
        oel::request_redraw();
        return true;
    }

    float dot_x = g.rc_list_panel.X + g.rc_list_panel.Width + 24.0f * g.s;
    float dot_y = g.rc_hdr_bar.Y;
    for (int i = 0; i < (int)g.pages.size(); i++) {
        RectF pr(dot_x + 4.0f * g.s, dot_y + 6.0f * g.s + i * 32.0f * g.s, 160.0f * g.s, 28.0f * g.s);
        if (pr.Contains(fx, fy)) {
            g.page = i; g.sel = 0; g.scroll = 0;
            ensure_saves_loaded_for_page();
            oel::request_redraw();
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
                oel::request_redraw();
            } else if (row.step && g.row_right_arrows[i].Contains(fx, fy)) {
                row.step(1);
                oel::request_redraw();
            } else if (row.kind == RowKind::Cycle && row.step) {
                row.step(1);
                oel::request_redraw();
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
        oel::request_redraw();
        return true;
    }

    float fx = (float)x, fy = (float)y;

    float dot_x = g.rc_list_panel.X + g.rc_list_panel.Width + 24.0f * g.s;
    RectF cat_box(dot_x, g.rc_hdr_bar.Y, 168.0f * g.s, (float)g.pages.size() * 32.0f * g.s + 12.0f * g.s);
    if (g.rc_hdr_bar.Contains(fx, fy) || cat_box.Contains(fx, fy)) {
        int pdir = (delta > 0) ? -1 : 1;
        g.page = (g.page + pdir + (int)g.pages.size()) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        ensure_saves_loaded_for_page();
        oel::request_redraw();
        return true;
    }

    auto& rows = g.pages[(size_t)g.page].rows;
    bool scrollable = ((int)rows.size() > g.max_visible_rows);

    for (size_t i = 0; i < g.row_rects.size(); i++) {
        const auto& rr = g.row_rects[i];
        if (rr.Contains(fx, fy)) {
            int ri = g.visible_row_indices[i];
            g.sel = ri;
            auto& row = rows[(size_t)ri];
            bool in_val_col = (fx >= rr.X + rr.Width * 0.50f);
            if (row.step && (!scrollable || in_val_col)) {
                row.step(dir);
                oel::request_redraw();
                return true;
            }
            break;
        }
    }

    if (scrollable) {
        g.scroll = std::clamp(g.scroll + (delta > 0 ? -2 : 2), 0, std::max(0, (int)rows.size() - g.max_visible_rows));
    } else if (g.sel >= 0 && (size_t)g.sel < rows.size() && rows[(size_t)g.sel].step) {
        rows[(size_t)g.sel].step(dir);
    }
    oel::request_redraw();
    return true;
}

bool on_key_down(WPARAM vk) {
    if (!g.open) return false;
    if (g.edit_ctrl) {
        if (vk == VK_RETURN) { commit_inline_edit(); return true; }
        if (vk == VK_ESCAPE) { cancel_inline_edit(); oel::request_redraw(); return true; }
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (g.sub != SubView::None) { g.sub = SubView::None; oel::request_redraw(); }
        else close();
        return true;
    }
    if (g.sub != SubView::None) {
        int total = (g.sub == SubView::TssList) ? (int)g.tss_items.size()
                  : (g.sub == SubView::VerifyReport) ? (int)g.verify_report.files.size()
                  : (g.sub == SubView::SaveFields) ? (int)g.filtered_field_indices.size()
                  : (g.sub == SubView::SaveBackups) ? (int)g.backups.size()
                  : (int)g.sub_rows.size();
        if (vk == VK_UP) { g.sub_sel = std::max(0, g.sub_sel - 1); if (g.sub_sel < g.sub_scroll) g.sub_scroll = g.sub_sel; }
        else if (vk == VK_DOWN) { g.sub_sel = std::min(std::max(0, total - 1), g.sub_sel + 1); }
        else if (vk == VK_RETURN) { trigger_sub_action(g.sub_sel); return true; }
        oel::request_redraw();
        return true;
    }

    auto& rows = g.pages[(size_t)g.page].rows;
    if (vk == 'Q' || vk == VK_PRIOR) {
        g.page = (g.page + (int)g.pages.size() - 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        ensure_saves_loaded_for_page();
    } else if (vk == 'E' || vk == VK_NEXT) {
        g.page = (g.page + 1) % (int)g.pages.size();
        g.sel = 0; g.scroll = 0;
        ensure_saves_loaded_for_page();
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
    oel::request_redraw();
    return true;
}

bool on_char(wchar_t) { return g.open && !g.edit_ctrl; }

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
        if (g.open) oel::request_redraw();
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
    if (msg == WM_APP_RPCN_DONE) {
        auto* out = reinterpret_cast<RpcnAsyncResult*>(lp);
        g.rpcn_busy = false;
        if (out->kind == RpcnOpKind::TestLogin) {
            g.rpcn_check_badge = out->res.ok ? L"验证通过" : L"验证失败";
            show_toast(out->res.message, !out->res.ok, 8000);
        } else if (out->kind == RpcnOpKind::CreateAccount) {
            if (out->res.ok) {
                cfg_set("RPCN", "NpId", out->npid);
                cfg_set("RPCN", "Password", out->password);
                cfg_set("RPCN", "Token", "");
                g.reg_pass.clear();
                g.reg_pass2.clear();
                g.sub = SubView::None;
                show_toast(out->res.message, false, 9000);
                MessageBoxW(g.hwnd, out->res.message.c_str(), L"RPCN 注册成功", MB_OK | MB_ICONINFORMATION);
            } else {
                show_toast(out->res.message, true, 7000);
            }
        } else if (out->kind == RpcnOpKind::ResendToken) {
            show_toast(out->res.message, !out->res.ok, 7000);
            if (out->res.ok) {
                MessageBoxW(g.hwnd, out->res.message.c_str(), L"已重发验证 Token", MB_OK | MB_ICONINFORMATION);
            }
        } else if (out->kind == RpcnOpKind::SendResetToken) {
            show_toast(out->res.message, !out->res.ok, 8000);
            if (out->res.ok) {
                MessageBoxW(g.hwnd, out->res.message.c_str(), L"重置令牌已发送", MB_OK | MB_ICONINFORMATION);
            }
        } else if (out->kind == RpcnOpKind::ResetPassword) {
            if (out->res.ok) {
                std::string cur_npid = cfg_get("RPCN", "NpId");
                if (cur_npid.empty() || cur_npid == out->npid) {
                    cfg_set("RPCN", "NpId", out->npid);
                    cfg_set("RPCN", "Password", out->password);
                }
                g.rec_token.clear();
                g.rec_pass.clear();
                g.rec_pass2.clear();
                g.sub = SubView::None;
                show_toast(out->res.message, false, 8000);
                MessageBoxW(g.hwnd, out->res.message.c_str(), L"密码重置成功", MB_OK | MB_ICONINFORMATION);
            } else {
                show_toast(out->res.message, true, 7000);
            }
        }
        SecureZeroMemory(out->password.data(), out->password.size());
        delete out;
        oel::request_redraw();
        return true;
    }
    if (msg == WM_APP_FW_DONE && wp == 99) {
        int code = (int)lp;
        g.fw_ok = (code == 1);
        g.fw_state_txt = (code == 1) ? L"已放行" : (code == 0 ? L"待放行" : L"未知");
        if (g.open) oel::request_redraw();
        return true;
    }
    return false;
}

} // namespace oel::hud
