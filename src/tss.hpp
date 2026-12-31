#pragma once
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
    out.reserve(16);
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

inline bool install_overlay_file(const fs::path& src_file, const fs::path& dst_dir) {
    if (!util::safe_is_file(src_file)) return false;
    std::error_code ec;
    fs::create_directories(dst_dir, ec);
    fs::path target = dst_dir / L"NPWR04428_00-15.tss";
    return fs::copy_file(src_file, target, fs::copy_options::overwrite_existing, ec);
}

inline bool remove_overlay_file(const fs::path& dst_dir) {
    std::error_code ec;
    fs::path target = dst_dir / L"NPWR04428_00-15.tss";
    if (!fs::exists(target, ec)) return false;
    return fs::remove(target, ec);
}

} // namespace oel::tss
