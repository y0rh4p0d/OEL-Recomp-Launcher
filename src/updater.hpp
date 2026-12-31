#pragma once
#include <windows.h>
#include <winhttp.h>

#include <string>
#include <vector>

#include "util.hpp"

namespace oel::updater {

struct UpdateInfo {
    bool found = false;
    std::wstring version;
    std::wstring url;
    std::wstring error;
};

inline bool http_get_to_bytes(const std::wstring& url, std::vector<uint8_t>& out, std::wstring& err) {
    out.clear();
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[1024] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = L"URL 格式无效"; return false; }

    HINTERNET hs = WinHttpOpen(L"OEL-Recomp-Launcher/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hs) { err = L"WinHttpOpen 失败"; return false; }
    WinHttpSetTimeouts(hs, 8000, 8000, 15000, 30000);

    HINTERNET hc = WinHttpConnect(hs, host, uc.nPort, 0);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hr = hc ? WinHttpOpenRequest(hc, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, flags) : nullptr;
    bool ok = false;
    if (hr && WinHttpSendRequest(hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hr, nullptr)) {
        DWORD status = 0, slen = sizeof(status);
        WinHttpQueryHeaders(hr, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 300) {
            ok = true;
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hr, &avail) && avail > 0) {
                size_t old = out.size();
                out.resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(hr, out.data() + old, avail, &got)) { ok = false; break; }
                out.resize(old + got);
            }
        } else {
            err = L"HTTP " + std::to_wstring(status);
        }
    } else {
        err = L"网络请求失败";
    }
    if (hr) WinHttpCloseHandle(hr);
    if (hc) WinHttpCloseHandle(hc);
    WinHttpCloseHandle(hs);
    return ok;
}

inline UpdateInfo check_latest(bool experimental) {
    UpdateInfo info;
    std::vector<uint8_t> data;
    std::wstring err;
    if (!http_get_to_bytes(
            L"https://api.github.com/repos/The-OPERATIONS-Team/OPERATION-ETERNAL-LIBERATION/releases",
            data, err)) {
        info.error = err;
        return info;
    }
    std::string json(data.begin(), data.end());
    size_t pos = 0;
    while (true) {
        size_t tk = json.find("\"tag_name\"", pos);
        if (tk == std::string::npos) break;
        size_t q1 = json.find('"', json.find(':', tk) + 1);
        size_t q2 = q1 != std::string::npos ? json.find('"', q1 + 1) : std::string::npos;
        if (q1 == std::string::npos || q2 == std::string::npos) break;
        std::string tag = json.substr(q1 + 1, q2 - q1 - 1);

        size_t pre_pos = json.find("\"prerelease\"", q2);
        bool is_pre = (pre_pos != std::string::npos && json.find("true", pre_pos) == pre_pos + 13) ||
                      (pre_pos != std::string::npos && json.substr(pre_pos, 24).find("true") != std::string::npos);
        size_t url_pos = json.find("\"html_url\"", q2);
        std::string url;
        if (url_pos != std::string::npos) {
            size_t u1 = json.find('"', json.find(':', url_pos) + 1);
            size_t u2 = u1 != std::string::npos ? json.find('"', u1 + 1) : std::string::npos;
            if (u1 != std::string::npos && u2 != std::string::npos) url = json.substr(u1 + 1, u2 - u1 - 1);
        }
        if (experimental || !is_pre) {
            info.found = true;
            info.version = util::to_wide(tag);
            info.url = util::to_wide(url);
            break;
        }
        pos = q2 + 1;
    }
    return info;
}

} // namespace oel::updater
