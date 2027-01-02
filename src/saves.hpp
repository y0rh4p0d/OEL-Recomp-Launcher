#pragma once
#include <algorithm>
#include <cstdint>
#include <ctime>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "settings.hpp"
#include "unlock_data.hpp"
#include "util.hpp"

namespace oel::saves {

// CRC-32/BZIP2 (poly 0x04C11DB7, init 0xFFFFFFFF, MSB-first, xorout 0xFFFFFFFF)
inline uint32_t crc32_bzip2(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i] << 24;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ 0x04C11DB7u) : (crc << 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

inline uint32_t read_u32_be(const std::vector<uint8_t>& d, size_t off) {
    return ((uint32_t)d[off] << 24) | ((uint32_t)d[off + 1] << 16) |
           ((uint32_t)d[off + 2] << 8) | (uint32_t)d[off + 3];
}
inline void write_u32_be(std::vector<uint8_t>& d, size_t off, uint32_t v) {
    d[off] = (uint8_t)(v >> 24); d[off + 1] = (uint8_t)(v >> 16);
    d[off + 2] = (uint8_t)(v >> 8); d[off + 3] = (uint8_t)v;
}
inline uint16_t read_u16_be(const std::vector<uint8_t>& d, size_t off) {
    return (uint16_t)(((uint16_t)d[off] << 8) | d[off + 1]);
}
inline void write_u16_be(std::vector<uint8_t>& d, size_t off, uint16_t v) {
    d[off] = (uint8_t)(v >> 8); d[off + 1] = (uint8_t)v;
}

struct SlotMeta { size_t file_size; size_t entry_count; size_t data_zone; };
inline bool get_slot_meta(int slot, SlotMeta& m) {
    if (slot == 2) { m = {0x0440, 1, 0x0024}; return true; }
    if (slot == 3) { m = {0x16DE8, 17, 0x00E4}; return true; }
    if (slot == 4) { m = {0x0078, 3, 0x003C}; return true; }
    return false;
}

inline constexpr size_t COOP_RATE_OFFSET = 0xBC70;
inline constexpr uint16_t COOP_RATE_FLOOR = 1550;
inline constexpr uint32_t DEFAULT_FIELD_MAX = 999999000u;

enum class FieldFmt { U8, U16, U32 };

struct FieldDef {
    int slot = 3;
    std::string key;
    std::wstring label;
    size_t offset = 0;
    FieldFmt fmt = FieldFmt::U32;
    uint32_t max_val = DEFAULT_FIELD_MAX;
    std::vector<size_t> copies;

    std::wstring fmt_name() const {
        if (fmt == FieldFmt::U8) return L"u8";
        if (fmt == FieldFmt::U16) return L"u16";
        return L"u32";
    }
    size_t byte_width() const {
        if (fmt == FieldFmt::U8) return 1;
        if (fmt == FieldFmt::U16) return 2;
        return 4;
    }
};

inline std::vector<FieldDef> default_fields() {
    return {
        {3, "credits",           L"Credits (资金)",                    0x4848, FieldFmt::U32, DEFAULT_FIELD_MAX, {0x484C, 0x4854}},
        {3, "coop-match-rate",   L"Co-Op Matching Rate (合作匹配率)",   0xBC70, FieldFmt::U16, 65535, {}},
        {2, "fuel",              L"Stocked Fuel (库存燃油)",           0x0074, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "aircraft-research", L"Aircraft Research (机体研发报告)",  0x00EC, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "sw-research",       L"SP Weapon Research (特武研发报告)", 0x0104, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "parts-research",    L"Parts Research (零件研发报告)",     0x011C, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "tickets",           L"Supply Tickets (特别补给券)",       0x0164, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "ns-upgrade-forms",  L"Nonstandard Forms (非标准升级表)",  0x008C, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "lv-cap-forms",      L"Lv.Cap Forms (等级上限突破表)",     0x00BC, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {2, "pilot-medals",      L"Pilot Medals (王牌勋章)",           0x0254, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
        {4, "penalty-rank",      L"Penalty Rank (惩罚等级)",           0x0040, FieldFmt::U32, DEFAULT_FIELD_MAX, {}},
    };
}

inline fs::path fields_config_path() {
    return util::exe_dir() / L"save_fields.ini";
}

inline std::vector<size_t> parse_hex_list(const std::string& s) {
    std::vector<size_t> out;
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        tok = util::trim(tok);
        if (tok.empty()) continue;
        try { out.push_back((size_t)std::stoull(tok, nullptr, 0)); } catch (...) {}
    }
    return out;
}

inline void write_default_fields_ini(const fs::path& p) {
    std::ostringstream o;
    o << "; OEL Recomp 启动器 - 可扩展存档字段定义 (UTF-8)\r\n"
      << "; 无需重新编译启动器即可新增或修改存档字段。\r\n"
      << ";\r\n"
      << "; 格式：每个 [字段名] 节定义一个字段：\r\n"
      << ";   Slot   = 2 | 3 | 4\r\n"
      << ";   Label  = 显示名称\r\n"
      << ";   Offset = 0xXXXX (十六进制偏移)\r\n"
      << ";   Type   = u8 | u16 | u32 (均为大端序 Big-Endian)\r\n"
      << ";   Max    = 最大允许值\r\n"
      << ";   Copies = 0xAAAA, 0xBBBB (可选，同步写入的镜像偏移)\r\n"
      << "\r\n";
    for (const auto& f : default_fields()) {
        char offbuf[32];
        snprintf(offbuf, sizeof(offbuf), "0x%04zX", f.offset);
        o << "[" << f.key << "]\r\n"
          << "Slot = " << f.slot << "\r\n"
          << "Label = " << util::to_utf8(f.label) << "\r\n"
          << "Offset = " << offbuf << "\r\n"
          << "Type = " << util::to_utf8(f.fmt_name()) << "\r\n"
          << "Max = " << f.max_val << "\r\n";
        if (!f.copies.empty()) {
            o << "Copies = ";
            for (size_t i = 0; i < f.copies.size(); i++) {
                if (i) o << ", ";
                snprintf(offbuf, sizeof(offbuf), "0x%04zX", f.copies[i]);
                o << offbuf;
            }
            o << "\r\n";
        }
        o << "\r\n";
    }
    util::write_file_text_atomic(p, o.str());
}

inline std::vector<FieldDef> load_fields(bool create_if_missing = true) {
    fs::path p = fields_config_path();
    if (!util::safe_is_file(p)) {
        if (create_if_missing) write_default_fields_ini(p);
        return default_fields();
    }
    std::string content = util::read_file_text(p);
    std::vector<FieldDef> out;
    FieldDef cur;
    bool in_sec = false;
    auto flush = [&]() {
        if (in_sec && !cur.key.empty() && (cur.slot == 2 || cur.slot == 3 || cur.slot == 4)) {
            if (cur.label.empty()) cur.label = util::to_wide(cur.key);
            out.push_back(cur);
        }
        cur = FieldDef{};
    };

    size_t pos = 0;
    while (pos <= content.size()) {
        size_t nl = content.find('\n', pos);
        std::string line = util::trim(nl == std::string::npos ? content.substr(pos) : content.substr(pos, nl - pos));
        if (!line.empty() && line[0] != ';' && line[0] != '#') {
            if (line.front() == '[' && line.back() == ']') {
                flush();
                cur.key = util::trim(line.substr(1, line.size() - 2));
                in_sec = !cur.key.empty();
            } else if (in_sec) {
                size_t eq = line.find('=');
                if (eq != std::string::npos) {
                    std::string k = util::to_lower(util::trim(line.substr(0, eq)));
                    std::string v = util::trim(line.substr(eq + 1));
                    try {
                        if (k == "slot") cur.slot = std::stoi(v);
                        else if (k == "label") cur.label = util::to_wide(v);
                        else if (k == "offset") cur.offset = (size_t)std::stoull(v, nullptr, 0);
                        else if (k == "type" || k == "fmt") {
                            std::string lv = util::to_lower(v);
                            if (lv == "u8") cur.fmt = FieldFmt::U8;
                            else if (lv == "u16") cur.fmt = FieldFmt::U16;
                            else cur.fmt = FieldFmt::U32;
                        } else if (k == "max") cur.max_val = (uint32_t)std::stoul(v, nullptr, 0);
                        else if (k == "copies") cur.copies = parse_hex_list(v);
                    } catch (...) {}
                }
            }
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    flush();
    return out.empty() ? default_fields() : out;
}

inline std::wstring slot_20d(int slot) {
    wchar_t buf[32];
    swprintf_s(buf, L"%020d", slot);
    return buf;
}

class SaveSlot {
public:
    int slot_num = 0;
    fs::path path;      // source file loaded (staged .tdt.restore or backups\*.tdt)
    fs::path save_dir;  // player account directory (e.g. <game_dir>\tus\<npid>)
    bool from_staged = false;
    SlotMeta meta{};
    std::vector<uint8_t> data;

    bool load(int slot, const fs::path& p, const fs::path& account_dir, std::wstring& err) {
        if (!get_slot_meta(slot, meta)) { err = L"未知槽位"; return false; }
        bool ok = false;
        data = util::read_file_bytes(p, &ok);
        if (!ok) { err = L"无法读取存档文件"; return false; }
        if (data.size() != meta.file_size) { err = L"文件大小不符合预期"; return false; }
        if (data[0] != 'S' || data[1] != 'A' || data[2] != 'V' || data[3] != 'E') {
            err = L"缺少 SAVE 文件头";
            return false;
        }
        slot_num = slot;
        path = p;
        save_dir = account_dir;
        from_staged = util::iequals_w(p.extension().wstring(), L".restore");
        return true;
    }

    uint32_t get_field(const FieldDef& f) const {
        if (f.offset + f.byte_width() > data.size()) return 0;
        if (f.fmt == FieldFmt::U8) return data[f.offset];
        if (f.fmt == FieldFmt::U16) return read_u16_be(data, f.offset);
        return read_u32_be(data, f.offset);
    }

    void set_field(const FieldDef& f, uint32_t v) {
        v = std::min(v, f.max_val);
        auto write_one = [&](size_t off) {
            if (off + f.byte_width() > data.size()) return;
            if (f.fmt == FieldFmt::U8) data[off] = (uint8_t)v;
            else if (f.fmt == FieldFmt::U16) write_u16_be(data, off, (uint16_t)v);
            else write_u32_be(data, off, v);
        };
        write_one(f.offset);
        for (size_t cp : f.copies) write_one(cp);
    }

    uint32_t get_u32_at(size_t off) const { return (off + 4 <= data.size()) ? read_u32_be(data, off) : 0; }
    void set_u32_at(size_t off, uint32_t v) { if (off + 4 <= data.size()) write_u32_be(data, off, std::min(v, DEFAULT_FIELD_MAX)); }
    uint16_t get_coop_rate() const { return (COOP_RATE_OFFSET + 2 <= data.size()) ? read_u16_be(data, COOP_RATE_OFFSET) : 0; }
    void set_coop_rate(uint16_t v) { if (COOP_RATE_OFFSET + 2 <= data.size()) write_u16_be(data, COOP_RATE_OFFSET, v); }

    bool verify_crc() const {
        for (size_t i = 0; i < meta.entry_count; i++) {
            size_t e = 0x18 + i * 12;
            uint32_t len = read_u32_be(data, e);
            uint32_t off = read_u32_be(data, e + 4);
            uint32_t stored = read_u32_be(data, e + 8);
            if ((size_t)off + len > data.size()) return false;
            if (crc32_bzip2(data.data() + off, len) != stored) return false;
        }
        return crc32_bzip2(data.data() + meta.data_zone, data.size() - meta.data_zone) == read_u32_be(data, 0x08);
    }

    // Recalculate CRC-32/BZIP2 and write ONLY to <save_dir>\<20-digit-slot>.tdt.restore,
    // preserving original backups in backups\ untouched (matches ACI-CN-Recomp TUS restore spec).
    bool save_and_stage(std::wstring& err) {
        for (size_t i = 0; i < meta.entry_count; i++) {
            size_t e = 0x18 + i * 12;
            uint32_t len = read_u32_be(data, e);
            uint32_t off = read_u32_be(data, e + 4);
            if ((size_t)off + len > data.size()) { err = L"存档表越界"; return false; }
            write_u32_be(data, e + 8, crc32_bzip2(data.data() + off, len));
        }
        write_u32_be(data, 0x08, crc32_bzip2(data.data() + meta.data_zone, data.size() - meta.data_zone));
        if (!verify_crc()) { err = L"CRC 校验失败"; return false; }

        fs::path target_dir = save_dir;
        if (target_dir.empty()) {
            target_dir = (path.parent_path().filename() == L"backups") ? path.parent_path().parent_path() : path.parent_path();
        }
        fs::path sentinel = target_dir / (slot_20d(slot_num) + L".tdt.restore");
        if (!util::write_file_atomic(sentinel, data.data(), data.size())) {
            err = L"写入 .tdt.restore 失败";
            return false;
        }
        path = sentinel;
        from_staged = true;
        return true;
    }
};

struct UnlockResult { int granted = 0; int skipped = 0; };

inline UnlockResult apply_aircraft(std::vector<uint8_t>& d, bool do_apply) {
    constexpr size_t STRIDE = 0x34, TAG_OFF = 1, OFF_LVL = 2, OFF_AVAIL = 6;
    size_t best_base = 0, best_cnt = 0;
    for (size_t base = 0x4000; base < 0x8000 && base + STRIDE <= d.size(); base++) {
        if (d[base + TAG_OFF] != 0x14) continue;
        size_t n = 0;
        while (base + (n + 1) * STRIDE <= d.size() && d[base + n * STRIDE + TAG_OFF] == 0x14) n++;
        if (n >= 200 && n > best_cnt) { best_base = base; best_cnt = n; }
    }
    UnlockResult res;
    if (!best_cnt) return res;
    for (size_t i = 0; i < unlock_data::EVENT_AIRCRAFT_IDS_COUNT; i++) {
        uint8_t target = (uint8_t)unlock_data::EVENT_AIRCRAFT_IDS[i];
        for (size_t j = 0; j < best_cnt; j++) {
            size_t rec = best_base + j * STRIDE;
            if (d[rec] == target) {
                if (d[rec + OFF_LVL] > 0) res.skipped++;
                else {
                    res.granted++;
                    if (do_apply) { d[rec + OFF_LVL] = 1; d[rec + OFF_AVAIL] = 0xD2; }
                }
                break;
            }
        }
    }
    return res;
}

inline UnlockResult apply_list(std::vector<uint8_t>& d, size_t start, size_t slots,
                               const uint16_t* ids, size_t id_count, bool do_apply) {
    std::set<uint16_t> cur;
    for (size_t i = 0; i < slots && start + (i + 1) * 4 <= d.size(); i++) {
        uint16_t v = read_u16_be(d, start + i * 4);
        if (v == 0xFFFF) break;
        cur.insert(v);
    }
    UnlockResult res;
    for (size_t i = 0; i < id_count; i++) {
        if (cur.count(ids[i])) res.skipped++;
        else { res.granted++; cur.insert(ids[i]); }
    }
    if (do_apply && res.granted > 0 && cur.size() <= slots) {
        size_t p = start;
        for (uint16_t v : cur) {
            write_u16_be(d, p, v);
            d[p + 2] = 0x00; d[p + 3] = 0x01;
            p += 4;
        }
        while (p + 4 <= start + slots * 4) {
            d[p] = 0xFF; d[p + 1] = 0xFF; d[p + 2] = 0x00; d[p + 3] = 0x00;
            p += 4;
        }
    }
    return res;
}

inline fs::path unlock_marker_path(const fs::path& save_dir) {
    return save_dir / L".before-unlocks.json";
}

inline std::wstring read_unlock_snapshot(const fs::path& save_dir) {
    std::string txt = util::read_file_text(unlock_marker_path(save_dir));
    size_t k = txt.find("\"snapshot\"");
    if (k == std::string::npos) return {};
    size_t q1 = txt.find('"', txt.find(':', k) + 1);
    size_t q2 = (q1 != std::string::npos) ? txt.find('"', q1 + 1) : std::string::npos;
    if (q1 == std::string::npos || q2 == std::string::npos) return {};
    std::string raw = txt.substr(q1 + 1, q2 - q1 - 1);
    std::string unesc;
    for (size_t i = 0; i < raw.size(); i++) {
        if (raw[i] == '\\' && i + 1 < raw.size()) unesc.push_back(raw[++i]);
        else unesc.push_back(raw[i]);
    }
    return util::to_wide(unesc);
}

inline void ensure_unlock_snapshot(const fs::path& save_dir, const fs::path& slot3_path, const char* label) {
    fs::path marker = unlock_marker_path(save_dir);
    if (util::safe_is_file(marker)) return;
    time_t now = time(nullptr);
    tm tmv{}; localtime_s(&tmv, &now);
    wchar_t ts[64]; wcsftime(ts, 64, L"%Y-%m-%d_%H%M%S", &tmv);
    fs::path backups = save_dir / L"backups";
    std::error_code ec; fs::create_directories(backups, ec);
    fs::path snap = backups / (std::wstring(ts) + L"_NPWR04428_00_00000000000000000003.tdt");
    fs::copy_file(slot3_path, snap, fs::copy_options::overwrite_existing, ec);
    std::string snap_u8 = util::to_utf8(snap.wstring());
    std::string esc;
    for (char c : snap_u8) { if (c == '\\' || c == '"') esc.push_back('\\'); esc.push_back(c); }
    std::string json = "{\n  \"snapshot\": \"" + esc + "\",\n  \"first_unlock\": \"" + label + "\"\n}\n";
    util::write_file_text_atomic(marker, json);
}

// Detect player save directory matching ACI-CN-Recomp layout (<tus_root>\<npid>),
// with graceful fallback to RPCS3 layout (<tus_root>\NPWR04428_00\<npid>).
inline fs::path detect_account_dir(const fs::path& tus_root, const std::wstring& npid) {
    if (!npid.empty()) {
        fs::path direct = tus_root / npid;
        if (util::safe_is_dir(direct)) return direct;
        fs::path legacy = tus_root / L"NPWR04428_00" / npid;
        if (util::safe_is_dir(legacy)) return legacy;
    }
    std::error_code ec;
    if (util::safe_is_dir(tus_root)) {
        for (const auto& e : fs::directory_iterator(tus_root, ec)) {
            if (!e.is_directory(ec)) continue;
            if (util::iequals_w(e.path().filename().wstring(), L"NPWR04428_00")) continue;
            if (util::safe_is_dir(e.path() / L"backups")) return e.path();
        }
        fs::path comm = tus_root / L"NPWR04428_00";
        if (util::safe_is_dir(comm)) {
            for (const auto& e : fs::directory_iterator(comm, ec)) {
                if (e.is_directory(ec)) return e.path();
            }
        }
    }
    return {};
}

// Prefer an already-staged non-empty <slot>.tdt.restore (so chained edits accumulate cleanly),
// otherwise pick the newest backup in backups\ (excluding .before-unlocks.json snapshot).
inline fs::path latest_slot_path(const fs::path& save_dir, int slot_num) {
    SlotMeta m{};
    if (!get_slot_meta(slot_num, m)) return {};
    std::wstring s20 = slot_20d(slot_num);

    fs::path staged = save_dir / (s20 + L".tdt.restore");
    std::error_code ec;
    if (fs::is_regular_file(staged, ec) && fs::file_size(staged, ec) == m.file_size) {
        return staged;
    }

    fs::path backups = save_dir / L"backups";
    if (!util::safe_is_dir(backups)) return {};
    std::wstring snap = util::to_lower_w(read_unlock_snapshot(save_dir));
    std::wstring suffix = L"_" + s20 + L".tdt";
    std::vector<fs::path> found;
    for (const auto& e : fs::directory_iterator(backups, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::wstring nm = e.path().filename().wstring();
        if (nm.size() > suffix.size() && util::iequals_w(nm.substr(nm.size() - suffix.size()), suffix)) {
            if (!snap.empty() && util::to_lower_w(e.path().wstring()) == snap) continue;
            found.push_back(e.path());
        }
    }
    if (found.empty()) return {};
    std::sort(found.begin(), found.end());
    return found.back();
}

inline int count_staged_restores(const fs::path& save_dir) {
    if (!util::safe_is_dir(save_dir)) return 0;
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(save_dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::wstring nm = e.path().filename().wstring();
        if (nm.size() > 12 && util::iequals_w(nm.substr(nm.size() - 12), L".tdt.restore")) n++;
    }
    return n;
}

inline int clear_staged_restores(const fs::path& save_dir) {
    if (!util::safe_is_dir(save_dir)) return 0;
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(save_dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::wstring nm = e.path().filename().wstring();
        if (nm.size() > 12 && util::iequals_w(nm.substr(nm.size() - 12), L".tdt.restore")) {
            if (fs::remove(e.path(), ec)) n++;
        }
    }
    return n;
}

struct BackupEntry {
    std::wstring account, date, time_s, slot;
    uint64_t size_kb = 0;
    fs::path file_path, slot_dir;
};

inline std::vector<BackupEntry> list_backups(const fs::path& tus_root) {
    std::vector<BackupEntry> out;
    if (!util::safe_is_dir(tus_root)) return out;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(tus_root, ec)) {
        if (!e.is_regular_file(ec)) continue;
        if (!util::iequals_w(e.path().extension().wstring(), L".tdt")) continue;
        if (e.path().parent_path().filename() != L"backups") continue;
        std::wstring stem = e.path().stem().wstring();
        size_t us = stem.rfind(L'_');
        if (us == std::wstring::npos) continue;
        std::wstring slot = stem.substr(us + 1);
        if (slot.size() != 20) continue;
        std::wstring date = stem.size() >= 10 ? stem.substr(0, 10) : L"";
        std::wstring tm_s = stem.size() >= 17 ? (stem.substr(11, 2) + L":" + stem.substr(13, 2) + L":" + stem.substr(15, 2)) : L"";
        uint64_t kb = std::max<uint64_t>(1, ((uint64_t)e.file_size(ec) + 1023) / 1024);
        fs::path sdir = e.path().parent_path().parent_path();
        std::wstring acct = sdir.filename().wstring();
        out.push_back({acct, date, tm_s, slot, kb, e.path(), sdir});
    }
    std::sort(out.begin(), out.end(), [](const BackupEntry& a, const BackupEntry& b) {
        return a.file_path.filename() > b.file_path.filename();
    });
    return out;
}

// Writes 0-byte <slot>.tdt.restore sentinels in <tus_root>\<npid> (ACI-CN-Recomp layout)
// or in an explicit target_dir if provided.
inline int stage_new_game(const fs::path& tus_root, const std::wstring& npid, const fs::path& explicit_dir = {}) {
    fs::path slot_dir = explicit_dir;
    if (slot_dir.empty()) {
        if (npid.empty()) return 0;
        fs::path legacy = tus_root / L"NPWR04428_00" / npid;
        fs::path direct = tus_root / npid;
        slot_dir = (!util::safe_is_dir(direct) && util::safe_is_dir(legacy)) ? legacy : direct;
    }
    std::error_code ec;
    fs::create_directories(slot_dir, ec);
    std::set<std::wstring> slots;
    fs::path backups = slot_dir / L"backups";
    if (util::safe_is_dir(backups)) {
        for (const auto& e : fs::directory_iterator(backups, ec)) {
            std::wstring stem = e.path().stem().wstring();
            size_t us = stem.rfind(L'_');
            if (us != std::wstring::npos && stem.size() - us - 1 == 20) slots.insert(stem.substr(us + 1));
        }
    }
    if (slots.empty()) {
        slots = {L"00000000000000000002", L"00000000000000000003", L"00000000000000000004", L"00000000000000000008"};
    }
    int n = 0;
    for (const auto& s : slots) {
        if (util::write_file_atomic(slot_dir / (s + L".tdt.restore"), "", 0)) n++;
    }
    return n;
}

} // namespace oel::saves
