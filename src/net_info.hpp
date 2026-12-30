#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

#include "util.hpp"

namespace oel::net {

struct AdapterInfo {
    std::wstring friendly_name;
    std::wstring description;
    std::wstring ip;
    bool is_up = false;
};

inline std::vector<AdapterInfo> list_adapters() {
    std::vector<AdapterInfo> out;
    ULONG sz = 16384;
    std::vector<uint8_t> buf(sz);
    ULONG rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr,
                                    reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &sz);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(sz);
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr,
                                  reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &sz);
    }
    if (rc != NO_ERROR) return out;

    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        std::wstring fname = a->FriendlyName ? a->FriendlyName : L"";
        std::wstring desc = a->Description ? a->Description : L"";
        bool up = (a->OperStatus == IfOperStatusUp);
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.iSockaddrLength < (int)sizeof(sockaddr_in)) continue;
            auto* sa = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
            if (sa->sin_family != AF_INET) continue;
            wchar_t ipbuf[64] = {};
            if (InetNtopW(AF_INET, &sa->sin_addr, ipbuf, 64)) {
                std::wstring ip = ipbuf;
                if (ip.rfind(L"127.", 0) == 0 || ip.rfind(L"169.254.", 0) == 0) continue;
                out.push_back({fname, desc, ip, up});
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const AdapterInfo& a, const AdapterInfo& b) {
        if (a.is_up != b.is_up) return a.is_up > b.is_up;
        auto fa = util::to_lower_w(a.friendly_name), fb = util::to_lower_w(b.friendly_name);
        if (fa != fb) return fa < fb;
        return a.ip < b.ip;
    });
    return out;
}

inline bool is_relay_addr(const std::wstring& ip) {
    return ip.rfind(L"10.99.99.", 0) == 0;
}

inline std::wstring relay_bind_ip() {
    for (const auto& a : list_adapters()) {
        if (a.is_up && is_relay_addr(a.ip)) return a.ip;
    }
    return {};
}

} // namespace oel::net
