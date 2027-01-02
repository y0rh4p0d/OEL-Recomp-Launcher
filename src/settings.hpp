#pragma once
#include "util.hpp"
#include <string>
#include <vector>

namespace oel {

// Comment-preserving UTF-8 INI reader/writer matching recomp gen/config.c rules:
// - Comments start with ';' or '#' on their own line
// - Values with leading/trailing whitespace are double-quoted
class IniFile {
public:
    fs::path path;
    std::vector<std::string> lines;
    std::string newline = "\r\n";

    explicit IniFile(const fs::path& p = {}) : path(p) {
        if (!p.empty()) load();
    }

    static std::string unquote(const std::string& raw) {
        std::string s = util::trim(raw);
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
            return s.substr(1, s.size() - 2);
        return s;
    }

    static std::string format_val(const std::string& val) {
        if (!val.empty() && ((unsigned char)val.front() <= ' ' || (unsigned char)val.back() <= ' '))
            return "\"" + val + "\"";
        return val;
    }

    void load() {
        lines.clear();
        newline = "\r\n";
        bool ok = false;
        std::string content = util::read_file_text(path, &ok);
        if (!ok) return;
        if (content.find("\r\n") != std::string::npos) newline = "\r\n";
        else if (content.find('\n') != std::string::npos) newline = "\n";

        size_t pos = 0;
        while (pos <= content.size()) {
            size_t nl = content.find('\n', pos);
            std::string line = (nl == std::string::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (nl == std::string::npos) {
                if (!line.empty() || !lines.empty()) lines.push_back(line);
                break;
            }
            lines.push_back(line);
            pos = nl + 1;
        }
    }

    std::string get(const std::string& section, const std::string& key, const std::string& def = "") const {
        std::string cur;
        std::string found = def;
        for (const auto& line : lines) {
            std::string t = util::trim(line);
            if (t.empty() || t[0] == ';' || t[0] == '#') continue;
            if (t.front() == '[' && t.back() == ']') {
                cur = util::trim(t.substr(1, t.size() - 2));
                continue;
            }
            size_t eq = line.find('=');
            if (eq != std::string::npos && !cur.empty()) {
                std::string k = util::trim(line.substr(0, eq));
                if (util::iequals(cur, section) && util::iequals(k, key)) {
                    found = unquote(line.substr(eq + 1));
                }
            }
        }
        return found;
    }

    void set(const std::string& section, const std::string& key, const std::string& value) {
        std::string fv = format_val(value);
        std::string newline_entry = fv.empty() ? (key + " =") : (key + " = " + fv);

        // 1. Replace last matching key in place
        int match = -1;
        std::string cur;
        for (size_t i = 0; i < lines.size(); i++) {
            std::string t = util::trim(lines[i]);
            if (t.empty() || t[0] == ';' || t[0] == '#') continue;
            if (t.front() == '[' && t.back() == ']') {
                cur = util::trim(t.substr(1, t.size() - 2));
                continue;
            }
            size_t eq = lines[i].find('=');
            if (eq != std::string::npos && util::iequals(cur, section)) {
                std::string k = util::trim(lines[i].substr(0, eq));
                if (util::iequals(k, key)) match = (int)i;
            }
        }
        if (match >= 0) {
            lines[(size_t)match] = newline_entry;
            return;
        }

        // 2. Append to existing section
        bool in_sec = false;
        size_t insert_at = lines.size();
        bool found_sec = false;
        for (size_t i = 0; i < lines.size(); i++) {
            std::string t = util::trim(lines[i]);
            if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
                if (in_sec) {
                    insert_at = i;
                    break;
                }
                std::string sname = util::trim(t.substr(1, t.size() - 2));
                if (util::iequals(sname, section)) {
                    in_sec = true;
                    found_sec = true;
                }
            }
        }
        if (found_sec) {
            while (insert_at > 0 && util::trim(lines[insert_at - 1]).empty()) insert_at--;
            lines.insert(lines.begin() + (ptrdiff_t)insert_at, newline_entry);
            return;
        }

        // 3. Create new section
        if (!lines.empty() && !util::trim(lines.back()).empty()) lines.emplace_back("");
        lines.push_back("[" + section + "]");
        lines.push_back(newline_entry);
    }

    bool save(const fs::path& dest = {}) const {
        fs::path target = dest.empty() ? path : dest;
        std::string out;
        for (size_t i = 0; i < lines.size(); i++) {
            out += lines[i];
            out += newline;
        }
        return util::write_file_text_atomic(target, out);
    }
};

struct LauncherSettings {
    std::wstring game_dir;
    std::wstring save_tus_root;
    std::wstring save_editor_folder;
    bool offline_mode = false;
    int window_scale_pct = 60; // 40..90, default 60% of monitor resolution
    std::wstring update_channel = L"main";

    static inline const wchar_t* VERSION = L"1.2.0-native";
    static inline const wchar_t* COMM_ID = L"NPWR04428_00";

    static fs::path file_path() {
        return util::exe_dir() / L"launcher.ini";
    }

    static std::wstring detect_default_game_dir() {
        fs::path local = util::exe_dir();
        if (util::safe_is_file(local / L"game.exe")) return local.wstring();
        return LR"(D:\Games\Operation-eternal-liberation-recomp-win64)";
    }

    fs::path game_exe() const { return fs::path(game_dir) / L"game.exe"; }
    fs::path config_ini() const { return fs::path(game_dir) / L"config.ini"; }
    fs::path log_path() const { return fs::path(game_dir) / L"logs" / L"run.txt"; }

    fs::path resolve_eboot(const IniFile& cfg) const {
        std::string v = cfg.get("Game", "Eboot");
        if (!v.empty()) {
            fs::path p = util::to_wide(v);
            return p.is_absolute() ? p : (fs::path(game_dir) / p);
        }
        for (auto name : {L"EBOOT.ELF", L"EBOOT.elf"}) {
            fs::path cand = fs::path(game_dir) / L"game" / name;
            if (util::safe_is_file(cand)) return cand;
        }
        return fs::path(game_dir) / L"game" / L"EBOOT.ELF";
    }

    fs::path resolve_usrdir(const IniFile& cfg) const {
        std::string v = cfg.get("Game", "UsrDir");
        if (!v.empty()) {
            fs::path p = util::to_wide(v);
            return p.is_absolute() ? p : (fs::path(game_dir) / p);
        }
        return fs::path(game_dir) / L"game" / L"USRDIR";
    }

    fs::path resolve_tss_dir(const IniFile& cfg) const {
        std::string v = cfg.get("Game", "TssDir");
        if (!v.empty()) {
            fs::path p = util::to_wide(v);
            return p.is_absolute() ? p : (fs::path(game_dir) / p);
        }
        return fs::path(game_dir) / L"game" / L"tss";
    }

    fs::path tus_root() const {
        if (!save_tus_root.empty()) return fs::path(save_tus_root);
        return fs::path(game_dir) / L"tus";
    }

    void load() {
        if (game_dir.empty()) game_dir = detect_default_game_dir();
        IniFile ini(file_path());
        if (ini.lines.empty()) return;
        auto getw = [&](const char* sec, const char* key, const std::wstring& def) {
            std::string v = ini.get(sec, key);
            return v.empty() ? def : util::to_wide(v);
        };
        auto getb = [&](const char* sec, const char* key, bool def) {
            std::string v = ini.get(sec, key);
            if (v.empty()) return def;
            return v == "1" || util::iequals(v, "true");
        };
        auto geti = [&](const char* sec, const char* key, int def) {
            std::string v = ini.get(sec, key);
            if (v.empty()) return def;
            try { return std::stoi(v); } catch (...) { return def; }
        };
        game_dir = getw("Paths", "GameDir", game_dir);
        save_tus_root = util::to_wide(ini.get("Paths", "SaveTusRoot"));
        save_editor_folder = util::to_wide(ini.get("Paths", "SaveEditorFolder"));
        offline_mode = getb("Launch", "OfflineMode", offline_mode);
        window_scale_pct = std::clamp(geti("UI", "WindowScalePct", window_scale_pct), 40, 90);
        update_channel = getw("Misc", "UpdateChannel", update_channel);
    }

    bool save() const {
        IniFile ini;
        ini.path = file_path();
        ini.set("Paths", "GameDir", util::to_utf8(game_dir));
        ini.set("Paths", "SaveTusRoot", util::to_utf8(save_tus_root));
        ini.set("Paths", "SaveEditorFolder", util::to_utf8(save_editor_folder));
        ini.set("Launch", "OfflineMode", offline_mode ? "1" : "0");
        ini.set("UI", "WindowScalePct", std::to_string(window_scale_pct));
        ini.set("Misc", "UpdateChannel", util::to_utf8(update_channel));
        return ini.save();
    }
};

} // namespace oel
