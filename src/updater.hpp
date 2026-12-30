#pragma once
#include <string>
#include <vector>

#include "tss.hpp"
#include "util.hpp"

namespace oel::updater {

struct UpdateInfo {
    bool found = false;
    std::wstring version;
    std::wstring url;
    std::wstring error;
};

inline UpdateInfo check_latest(bool experimental) {
    UpdateInfo info;
    std::vector<uint8_t> data;
    std::wstring err;
    if (!tss::http_get_to_bytes(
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
