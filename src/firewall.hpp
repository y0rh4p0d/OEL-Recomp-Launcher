#pragma once
#include <windows.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "util.hpp"

namespace oel::firewall {

enum class State { Ok, Blocked, MissingAllow, Unknown };

struct Status {
    State state = State::Unknown;
    std::wstring summary;
    bool is_problem() const { return state == State::Blocked || state == State::MissingAllow; }
};

inline std::wstring norm_path(std::wstring p) {
    for (auto& c : p) if (c == L'/') c = L'\\';
    return util::to_lower_w(p);
}

inline bool covers(const std::vector<std::wstring>& profiles, const std::wstring& want) {
    for (const auto& p : profiles) {
        if (util::iequals_w(p, L"Any") || util::iequals_w(p, want)) return true;
    }
    return false;
}

inline Status check(const fs::path& target_exe) {
    if (target_exe.empty()) return {State::Unknown, L"未配置 game.exe 路径。"};
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      LR"(SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\FirewallRules)",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return {State::Unknown, L"无法读取 Windows 防火墙规则。"};
    }

    std::wstring target = norm_path(target_exe.wstring());
    bool any_block = false;
    bool allow_priv = false;
    bool allow_pub = false;

    DWORD idx = 0;
    wchar_t name[1024];
    std::vector<wchar_t> data(8192);
    while (true) {
        DWORD nlen = (DWORD)(sizeof(name) / sizeof(name[0]));
        DWORD dbytes = (DWORD)(data.size() * sizeof(wchar_t));
        DWORD type = 0;
        LSTATUS st = RegEnumValueW(hKey, idx++, name, &nlen, nullptr, &type,
                                   reinterpret_cast<BYTE*>(data.data()), &dbytes);
        if (st == ERROR_MORE_DATA) {
            data.resize((dbytes / sizeof(wchar_t)) + 16);
            idx--;
            continue;
        }
        if (st != ERROR_SUCCESS) break;
        if (type != REG_SZ) continue;

        std::wstring raw(data.data());
        std::wstring dir, active, app, action;
        std::vector<std::wstring> profiles;
        size_t pos = 0;
        while (pos <= raw.size()) {
            size_t bar = raw.find(L'|', pos);
            std::wstring tok = (bar == std::wstring::npos) ? raw.substr(pos) : raw.substr(pos, bar - pos);
            size_t eq = tok.find(L'=');
            if (eq != std::wstring::npos) {
                std::wstring k = tok.substr(0, eq);
                std::wstring v = tok.substr(eq + 1);
                if (k == L"Dir") dir = v;
                else if (k == L"Active") active = v;
                else if (k == L"App") app = v;
                else if (k == L"Action") action = v;
                else if (k == L"Profile") profiles.push_back(v);
            }
            if (bar == std::wstring::npos) break;
            pos = bar + 1;
        }
        if (profiles.empty()) profiles.push_back(L"Any");
        if (dir != L"In" || !util::iequals_w(active, L"TRUE") || norm_path(app) != target) continue;

        if (action == L"Block" && (covers(profiles, L"Private") || covers(profiles, L"Public"))) {
            any_block = true;
        } else if (action == L"Allow") {
            if (covers(profiles, L"Private")) allow_priv = true;
            if (covers(profiles, L"Public")) allow_pub = true;
        }
    }
    RegCloseKey(hKey);

    if (any_block)
        return {State::Blocked, L"Windows 防火墙正在阻止 game.exe 的联机入站连接（Block 规则覆盖 Allow）。"};
    if (!allow_priv || !allow_pub)
        return {State::MissingAllow, L"game.exe 尚未在 Windows 防火墙中放行入站联机（专有/公用网络）。"};
    return {State::Ok, L"game.exe 防火墙入站联机已放行。"};
}

inline bool run_netsh_elevated(const std::wstring& params) {
    wchar_t sysdir[MAX_PATH] = {};
    GetSystemDirectoryW(sysdir, MAX_PATH);
    std::wstring netsh = std::wstring(sysdir) + L"\\netsh.exe";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = netsh.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) return false;
    DWORD code = 1;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 20000);
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
    }
    return code == 0;
}

inline bool repair(const fs::path& target_exe) {
    Status st = check(target_exe);
    if (st.state == State::Blocked) {
        run_netsh_elevated(L"advfirewall firewall delete rule name=all program=\"" +
                           target_exe.wstring() + L"\" dir=in");
    }
    return run_netsh_elevated(
        L"advfirewall firewall add rule name=\"OP ETERNAL Recomp - netplay (in)\""
        L" dir=in action=allow program=\"" + target_exe.wstring() + L"\" enable=yes profile=any");
}

} // namespace oel::firewall
