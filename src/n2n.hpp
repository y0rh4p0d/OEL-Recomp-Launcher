#pragma once
#include <windows.h>
#include <tlhelp32.h>
#include <shellapi.h>

#include <algorithm>
#include <string>
#include <vector>

#include "net_info.hpp"
#include "util.hpp"

namespace oel::n2n {

struct Profile {
    std::wstring name;
    std::wstring label;
    fs::path path;
    std::wstring adapter_hint = L"ACI-CN-N2N";
};

inline std::wstring friendly_label(const std::wstring& name) {
    if (util::iequals_w(name, L"edge_UDP.conf"))       return L"KCP 连接 ACI 国服（推荐）  (edge_UDP.conf)";
    if (util::iequals_w(name, L"edge_TCP.conf"))       return L"TCP 连接 ACI 国服（网差用）  (edge_TCP.conf)";
    if (util::iequals_w(name, L"edge_TCP+UDP.conf"))   return L"TCP+UDP 混合连接 ACI 国服  (edge_TCP+UDP.conf)";
    if (util::iequals_w(name, L"edge_UDP_Local.conf")) return L"KCP 连接本地服务器  (edge_UDP_Local.conf)";
    return name;
}

inline std::wstring parse_adapter_hint(const fs::path& conf) {
    std::string text = util::read_file_text(conf);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = util::trim(nl == std::string::npos ? text.substr(pos) : text.substr(pos, nl - pos));
        if (line.size() >= 3 && line[0] == '-' && (line[1] == 'd' || line[1] == 'D')) {
            size_t i = 2;
            if (i < line.size() && line[i] == '=') i++;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
            std::string v = util::trim(line.substr(i));
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
            if (!v.empty()) return util::to_wide(v);
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return L"ACI-CN-N2N";
}

inline std::vector<Profile> list_profiles(const fs::path& conf_dir) {
    std::vector<Profile> out;
    if (!util::safe_is_dir(conf_dir)) return out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(conf_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (!util::iequals_w(entry.path().extension().wstring(), L".conf")) continue;
        std::wstring nm = entry.path().filename().wstring();
        out.push_back({nm, friendly_label(nm), entry.path(), parse_adapter_hint(entry.path())});
    }
    auto rank = [](const std::wstring& n) {
        if (util::iequals_w(n, L"edge_UDP.conf")) return 0;
        if (util::iequals_w(n, L"edge_TCP.conf")) return 1;
        if (util::iequals_w(n, L"edge_TCP+UDP.conf")) return 2;
        if (util::iequals_w(n, L"edge_UDP_Local.conf")) return 3;
        return 4;
    };
    std::sort(out.begin(), out.end(), [&](const Profile& a, const Profile& b) {
        int ra = rank(a.name), rb = rank(b.name);
        if (ra != rb) return ra < rb;
        return util::to_lower_w(a.name) < util::to_lower_w(b.name);
    });
    return out;
}

inline fs::path resolve_conf(const fs::path& conf_dir, const std::wstring& conf) {
    if (conf.empty()) return conf_dir / L"edge_UDP.conf";
    fs::path p = conf;
    return p.is_absolute() ? p : (conf_dir / p);
}

inline std::vector<DWORD> list_pids(const std::wstring& image_name = L"edge.exe") {
    std::vector<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    std::wstring target = util::to_lower_w(image_name);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (util::to_lower_w(pe.szExeFile) == target) pids.push_back(pe.th32ProcessID);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

inline bool is_running(const std::wstring& image_name = L"edge.exe") {
    return !list_pids(image_name).empty();
}

inline std::wstring detect_ip(const std::wstring& adapter_hint = L"ACI-CN-N2N") {
    auto adapters = net::list_adapters();
    std::wstring hint = util::to_lower_w(adapter_hint.empty() ? L"ACI-CN-N2N" : adapter_hint);
    for (const auto& a : adapters) {
        if (!a.is_up) continue;
        auto fn = util::to_lower_w(a.friendly_name);
        auto ds = util::to_lower_w(a.description);
        if (fn.find(hint) != std::wstring::npos || fn.find(L"n2n") != std::wstring::npos ||
            ds.find(L"wintun") != std::wstring::npos || ds.find(L"aci-cn-n2n") != std::wstring::npos) {
            return a.ip;
        }
    }
    for (const auto& a : adapters) {
        if (a.is_up && a.ip.rfind(L"10.162.", 0) == 0) return a.ip;
    }
    return {};
}

inline fs::path session_file() { return util::exe_dir() / L".n2n_session"; }

inline std::wstring gen_token() {
    GUID g{};
    CoCreateGuid(&g);
    wchar_t buf[64];
    swprintf_s(buf, L"%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X",
               g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
               g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

enum class LaunchResult { Granted, Cancelled, Failed };
enum class StopResult { Stopped, NeedElevation, Failed };

// Launches self in --n2n-helper mode elevated via a single UAC prompt.
// The helper allocates a console, runs edge.exe inside that same elevated
// session, and watches the stop-token file so stopping N2N needs ZERO extra UAC.
inline LaunchResult launch_elevated(const fs::path& edge_exe, const fs::path& conf_path,
                                    const fs::path& n2n_dir, bool minimized) {
    if (!util::safe_is_file(edge_exe) || !util::safe_is_file(conf_path))
        return LaunchResult::Failed;

    std::wstring token = gen_token();
    fs::path stop_file = util::exe_dir() / (L".n2n_stop_" + token + L".flag");
    fs::path sess = session_file();
    util::write_file_text_atomic(sess, util::to_utf8(stop_file.wstring()) + "\n" + util::to_utf8(token) + "\n");

    std::wstring self = util::exe_path().wstring();
    std::wstring params = L"--n2n-helper"
        L" \"" + edge_exe.wstring() + L"\""
        L" \"" + conf_path.wstring() + L"\""
        L" \"" + n2n_dir.wstring() + L"\""
        L" \"" + stop_file.wstring() + L"\""
        L" \"" + token + L"\""
        L" \"" + sess.wstring() + L"\""
        + (minimized ? L" 1" : L" 0");

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = self.c_str();
    sei.lpParameters = params.c_str();
    sei.lpDirectory = n2n_dir.c_str();
    sei.nShow = SW_HIDE; // helper allocates its own console with requested show mode

    if (!ShellExecuteExW(&sei)) {
        std::error_code ec;
        fs::remove(sess, ec);
        return (GetLastError() == ERROR_CANCELLED) ? LaunchResult::Cancelled : LaunchResult::Failed;
    }
    if (sei.hProcess) CloseHandle(sei.hProcess);
    return LaunchResult::Granted;
}

// Runs inside the single elevated helper instance (called from wWinMain).
inline int run_helper_mode(int argc, wchar_t** argv) {
    // argv: [0]=self [1]=--n2n-helper [2]=edge [3]=conf [4]=dir [5]=stop_file [6]=token [7]=sess_file [8]=minimized
    if (argc < 8) return 2;
    fs::path edge_exe = argv[2];
    fs::path conf_path = argv[3];
    fs::path n2n_dir = argv[4];
    fs::path stop_file = argv[5];
    std::string token = util::to_utf8(argv[6]);
    fs::path sess_file = argv[7];
    bool minimized = (argc >= 9 && wcscmp(argv[8], L"1") == 0);

    AllocConsole();
    SetConsoleTitleW(L"ACI-CN N2N Edge");
    if (minimized) {
        if (HWND cw = GetConsoleWindow()) ShowWindow(cw, SW_SHOWMINNOACTIVE);
    }

    auto cleanup = [&]() {
        std::error_code ec;
        fs::remove(stop_file, ec);
        fs::remove(sess_file, ec);
    };

    std::wstring cmd = L"\"" + edge_exe.wstring() + L"\" \"" + conf_path.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(edge_exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, 0,
                        nullptr, n2n_dir.c_str(), &si, &pi)) {
        cleanup();
        return 1;
    }

    while (WaitForSingleObject(pi.hProcess, 250) == WAIT_TIMEOUT) {
        if (util::safe_is_file(stop_file)) {
            std::string got = util::trim(util::read_file_text(stop_file));
            if (got == token) {
                TerminateProcess(pi.hProcess, 0);
                WaitForSingleObject(pi.hProcess, 3000);
                break;
            }
        }
    }

    DWORD rc = 0;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    cleanup();
    return (int)rc;
}

inline std::wstring wait_for_ready(const std::wstring& hint, int timeout_sec) {
    DWORD end = GetTickCount() + (DWORD)(std::max(1, timeout_sec) * 1000);
    while ((int)(end - GetTickCount()) > 0) {
        std::wstring ip = detect_ip(hint);
        if (!ip.empty()) return ip;
        Sleep(400);
    }
    return detect_ip(hint);
}

inline StopResult stop_n2n(bool allow_uac_fallback = false) {
    auto pids = list_pids(L"edge.exe");
    fs::path sess = session_file();
    if (pids.empty()) {
        std::error_code ec;
        fs::remove(sess, ec);
        return StopResult::Stopped;
    }

    // 1. Signal elevated helper session (0 UAC!)
    if (util::safe_is_file(sess)) {
        std::string txt = util::read_file_text(sess);
        size_t nl = txt.find('\n');
        if (nl != std::string::npos) {
            fs::path stop_file = util::to_wide(util::trim(txt.substr(0, nl)));
            std::string token = util::trim(txt.substr(nl + 1));
            if (!stop_file.empty() && !token.empty() && util::write_file_text_atomic(stop_file, token)) {
                DWORD end = GetTickCount() + 4000;
                while ((int)(end - GetTickCount()) > 0) {
                    if (!is_running()) {
                        std::error_code ec;
                        fs::remove(stop_file, ec);
                        fs::remove(sess, ec);
                        return StopResult::Stopped;
                    }
                    Sleep(200);
                }
            }
        }
    }

    // 2. Direct TerminateProcess (works if launcher itself is elevated)
    bool denied = false;
    for (DWORD pid : pids) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (!h) { denied = true; continue; }
        if (!TerminateProcess(h, 0)) denied = true;
        CloseHandle(h);
    }
    Sleep(200);
    if (!denied && !is_running()) return StopResult::Stopped;
    if (!allow_uac_fallback) return StopResult::NeedElevation;

    // 3. Explicit user-confirmed fallback only
    wchar_t sysdir[MAX_PATH] = {};
    GetSystemDirectoryW(sysdir, MAX_PATH);
    std::wstring tk = std::wstring(sysdir) + L"\\taskkill.exe";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = tk.c_str();
    sei.lpParameters = L"/F /IM edge.exe";
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) return StopResult::Failed;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 10000);
        CloseHandle(sei.hProcess);
    }
    return is_running() ? StopResult::Failed : StopResult::Stopped;
}

} // namespace oel::n2n
