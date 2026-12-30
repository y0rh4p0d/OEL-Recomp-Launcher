#pragma once
#include <windows.h>
#include <winhttp.h>

#include <functional>
#include <string>
#include <vector>

#include "util.hpp"

namespace oel::tss {

inline std::vector<std::wstring> file_names(bool include_overlay = true) {
    std::vector<std::wstring> out;
    for (int i = 0; i < (include_overlay ? 16 : 15); i++) {
        out.push_back(L"NPWR04428_00-" + std::to_wstring(i) + L".tss");
    }
    return out;
}

struct StatusItem {
    std::wstring name;
    bool present = false;
    bool is_overlay = false;
    uint64_t size = 0;
};

inline std::vector<StatusItem> list_status(const fs::path& tss_dir) {
    std::vector<StatusItem> out;
    for (int i = 0; i < 16; i++) {
        std::wstring nm = L"NPWR04428_00-" + std::to_wstring(i) + L".tss";
        fs::path fp = tss_dir / nm;
        std::error_code ec;
        bool exists = fs::is_regular_file(fp, ec);
        uint64_t sz = exists ? (uint64_t)fs::file_size(fp, ec) : 0;
        out.push_back({nm, exists, i == 15, sz});
    }
    return out;
}

inline int copy_from_folder(const fs::path& src_dir, const fs::path& dst_dir) {
    std::error_code ec;
    fs::create_directories(dst_dir, ec);
    int copied = 0;
    for (const auto& entry : fs::directory_iterator(src_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::wstring nm = entry.path().filename().wstring();
        if (nm.rfind(L"NPWR04428_00-", 0) == 0 && util::iequals_w(entry.path().extension().wstring(), L".tss")) {
            fs::path target = dst_dir / nm;
            if (fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, ec)) copied++;
        }
    }
    return copied;
}

inline bool http_get_to_bytes(const std::wstring& url, std::vector<uint8_t>& out, std::wstring& err) {
    out.clear();
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[1024] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = L"URL 格式无效"; return false; }

    HINTERNET hs = WinHttpOpen(L"OEL-Recomp-Launcher/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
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

inline std::vector<std::wstring> download_missing(
    const std::wstring& base_url, const fs::path& dst_dir,
    const std::function<void(int, int, const std::wstring&)>& progress = nullptr) {
    std::vector<std::wstring> errors;
    std::wstring base = base_url;
    while (!base.empty() && base.back() == L'/') base.pop_back();
    std::error_code ec;
    fs::create_directories(dst_dir, ec);

    auto names = file_names(false);
    int done = 0;
    for (const auto& nm : names) {
        fs::path fp = dst_dir / nm;
        if (!util::safe_is_file(fp)) {
            std::vector<uint8_t> data;
            std::wstring err;
            if (http_get_to_bytes(base + L"/" + nm, data, err)) {
                if (!util::write_file_atomic(fp, data.data(), data.size())) {
                    errors.push_back(nm + L": 写入失败");
                }
            } else {
                errors.push_back(nm + L": " + err);
            }
        }
        if (progress) progress(++done, (int)names.size(), nm);
    }
    return errors;
}

} // namespace oel::tss
