#pragma once
#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "util.hpp"

namespace oel::verify {

struct ManifestEntry {
    const char* rel;
    const char* sha256;
};

// Baked from OEL data/game_manifest.json (NPUB31347 US 2.11).
// Encrypted USRDIR/EBOOT.BIN is excluded; recomp checks decrypted EBOOT.ELF instead.
inline constexpr ManifestEntry MANIFEST[] = {
    {"USRDIR/DATA00.PAC", "29f03ed103932b522b9363bb3e0a5f1a57d4f1065b9a46dac8b7932c0d3eff4f"},
    {"USRDIR/DATA01.PAC", "fa3a649ebf2063d4be3098b936bc75b0c697d92cd8768f31e3881cd4fa8838bc"},
    {"USRDIR/DATA90.PAC", "825f5e48bf87e037ea7920d964365d927af8eb320db6c1dca88da0ff87e39ea7"},
    {"USRDIR/DATA91.PAC", "af7dfedea970f8cc87bf61c4fcda484da8dd71cc33063e47374cf2b10132dfd9"},
    {"USRDIR/DATA92.PAC", "742a4d579de9e120dc285b93dea3b75a3e0543f77570743bba3a13340c852d9c"},
    {"USRDIR/DATA93.PAC", "d3fb61f5f34bec4e0a8ece3c63225f9305b04871bf8e796b1a9c2ea35434f9d6"},
    {"USRDIR/DATA94.PAC", "f1966d72591cb8d9683ab60fefdf320919390e8ec024f49d88b4e27c3e7c33b3"},
    {"USRDIR/DATA99.PAC", "75325bb68792f0713fa61b43329db73998554569be9dbab2c44feff853fe6f0b"},
    {"USRDIR/target/ACEARENA.edat", "57c7b23558ebc35936a6f2e82359ebc94d6e108acfa13a3576bca15f3101cbc2"},
    {"USRDIR/target/DATA10.PAC", "e6919bd87a3247c808feaa062da44e4f68fdb20bca992412259132341409df65"},
    {"USRDIR/target/DATA11.PAC", "fb6cfb1dc1d5ed3e1700f134278fa0ea7276fef966112079e763b3298e75c337"},
    {"USRDIR/target/DATA12.PAC", "08f0e3acfa1d10e56faa15f03b1e4fc49d1bd90b520ce72491b4ab03f5243f28"},
    {"USRDIR/target/DATA13.PAC", "093cae76b5403d642944b1076faf2f1d6bb317d52dbae6e1056191f1bed7fa70"},
    {"USRDIR/target/DATA14.PAC", "2f43d7b6e5ada42492e1f8bbb5b0c13d3bdf90e6b30b8dfce6ebf148ef304500"},
    {"USRDIR/target/DATA20.PAC", "0c492c3d78f85eac2110bf48fa1812593ff906fedcc0bb2fe19af794f7626c58"},
    {"USRDIR/target/DATA21.PAC", "1c85045f893092f53b5cc53f019d4cda0188f655a503ba63aad2443992ad90af"},
};

inline std::string sha256_file(const fs::path& p, uint64_t* out_size = nullptr) {
    HANDLE hf = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return {};

    LARGE_INTEGER li{};
    GetFileSizeEx(hf, &li);
    if (out_size) *out_size = (uint64_t)li.QuadPart;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<uint8_t> buf(1024 * 1024);
        DWORD read = 0;
        bool ok = true;
        while (ReadFile(hf, buf.data(), (DWORD)buf.size(), &read, nullptr) && read > 0) {
            if (BCryptHashData(hash, buf.data(), read, 0) != 0) { ok = false; break; }
        }
        uint8_t digest[32] = {};
        if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            static const char digits[] = "0123456789abcdef";
            hex.reserve(64);
            for (uint8_t b : digest) {
                hex.push_back(digits[b >> 4]);
                hex.push_back(digits[b & 0xF]);
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(hf);
    return hex;
}

struct FileResult {
    std::wstring rel;
    uint64_t size = 0;
    std::string sha256;
    std::wstring status; // L"OK" / L"缺失" / L"不匹配" / L"读取错误"
    bool ok = false;
};

struct Report {
    std::vector<FileResult> files;
    bool all_ok = true;
    uint64_t total_bytes = 0;
};

inline Report run_verify(const fs::path& usrdir, const fs::path& eboot,
                         const std::function<void(int, int)>& progress = nullptr) {
    Report r;
    int total = 1 + (int)(sizeof(MANIFEST) / sizeof(MANIFEST[0]));
    int done = 0;

    // 1. Decrypted EBOOT.ELF check
    {
        FileResult fr;
        fr.rel = L"EBOOT (" + eboot.filename().wstring() + L")";
        if (util::safe_is_file(eboot)) {
            fr.sha256 = sha256_file(eboot, &fr.size);
            fr.ok = !fr.sha256.empty() && fr.size > 0;
            fr.status = fr.ok ? L"OK (解密版)" : L"读取错误";
            r.total_bytes += fr.size;
        } else {
            fr.status = L"缺失";
            fr.ok = false;
        }
        if (!fr.ok) r.all_ok = false;
        r.files.push_back(fr);
        if (progress) progress(++done, total);
    }

    // 2. USRDIR manifest entries (case-insensitive lookup)
    for (const auto& entry : MANIFEST) {
        std::wstring rel_w = util::to_wide(entry.rel);
        std::wstring sub = rel_w.substr(7); // strip "USRDIR/"
        for (auto& c : sub) if (c == L'/') c = L'\\';
        fs::path fp = usrdir / sub;

        FileResult fr;
        fr.rel = rel_w;
        if (!util::safe_is_file(fp)) {
            fr.status = L"缺失";
            fr.ok = false;
        } else {
            fr.sha256 = sha256_file(fp, &fr.size);
            r.total_bytes += fr.size;
            if (fr.sha256.empty()) {
                fr.status = L"读取错误";
                fr.ok = false;
            } else if (util::iequals(fr.sha256, entry.sha256)) {
                fr.status = L"OK";
                fr.ok = true;
            } else {
                fr.status = L"不匹配";
                fr.ok = false;
            }
        }
        if (!fr.ok) r.all_ok = false;
        r.files.push_back(fr);
        if (progress) progress(++done, total);
    }
    return r;
}

} // namespace oel::verify
