#pragma once
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace oel::util {

inline std::wstring to_wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out((size_t)len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), out.data(), len);
    return out;
}

inline std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out((size_t)len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), len, nullptr, nullptr);
    return out;
}

inline std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') a++;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

inline std::wstring trim_w(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) a++;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) b--;
    return s.substr(a, b - a);
}

inline std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

inline std::wstring to_lower_w(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    return s;
}

inline bool iequals(const std::string& a, const std::string& b) {
    return to_lower(a) == to_lower(b);
}

inline bool iequals_w(const std::wstring& a, const std::wstring& b) {
    return to_lower_w(a) == to_lower_w(b);
}

inline bool safe_is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

inline bool safe_is_dir(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

inline fs::path exe_path() {
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
    buf.resize(n);
    return fs::path(buf);
}

inline fs::path exe_dir() {
    return exe_path().parent_path();
}

inline std::string read_file_text(const fs::path& p, bool* ok = nullptr) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        if (ok) *ok = false;
        return {};
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string data = ss.str();
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF) {
        data.erase(0, 3);
    }
    if (ok) *ok = true;
    return data;
}

inline std::vector<uint8_t> read_file_bytes(const fs::path& p, bool* ok = nullptr) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) {
        if (ok) *ok = false;
        return {};
    }
    auto sz = f.tellg();
    if (sz < 0) {
        if (ok) *ok = false;
        return {};
    }
    f.seekg(0);
    std::vector<uint8_t> buf((size_t)sz);
    if (sz > 0) f.read(reinterpret_cast<char*>(buf.data()), sz);
    if (ok) *ok = (bool)f;
    return buf;
}

inline bool write_file_atomic(const fs::path& p, const void* data, size_t size) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += L".tmp." + std::to_wstring(GetCurrentProcessId());
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        if (size > 0) f.write(static_cast<const char*>(data), (std::streamsize)size);
        f.flush();
        if (!f) {
            f.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

inline bool write_file_text_atomic(const fs::path& p, const std::string& text) {
    return write_file_atomic(p, text.data(), text.size());
}

inline std::wstring browse_folder(HWND owner, const std::wstring& title, const std::wstring& initial = {}) {
    std::wstring result;
    IFileDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(title.c_str());
        if (!initial.empty() && safe_is_dir(initial)) {
            IShellItem* psi = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&psi)))) {
                dlg->SetFolder(psi);
                psi->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    result = path;
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    return result;
}

inline std::wstring browse_file(HWND owner, const std::wstring& title, const wchar_t* filter, const std::wstring& initial = {}) {
    wchar_t buf[MAX_PATH * 2] = {};
    if (!initial.empty()) wcsncpy_s(buf, initial.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return buf;
    return {};
}

inline void shell_open(const std::wstring& path) {
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

inline std::wstring get_win_text(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring s((size_t)len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize((size_t)len);
    return s;
}

inline std::string fmt_float(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.2f", v);
    std::string s = buf;
    while (s.size() > 1 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
    return s;
}

inline std::wstring fmt_size(uint64_t bytes) {
    double sz = (double)bytes;
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB"};
    int u = 0;
    while (sz >= 1024.0 && u < 3) { sz /= 1024.0; u++; }
    wchar_t buf[64];
    if (u == 0) swprintf_s(buf, L"%llu B", (unsigned long long)bytes);
    else swprintf_s(buf, L"%.2f %s", sz, units[u]);
    return buf;
}

inline int monitor_refresh_rate(HWND hwnd) {
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
            if (dm.dmDisplayFrequency >= 50 && dm.dmDisplayFrequency <= 240)
                return (int)dm.dmDisplayFrequency;
        }
    }
    return 60;
}

} // namespace oel::util
