#pragma once

#include <cctype>
#include <cstdint>
#include <string>

namespace dst::config {

constexpr int kFpsLimitVsync = -1;
constexpr int kFpsLimitUnlimited = 0;

struct NativeSettingsData {
    bool has_batch_mode = false;
    std::string batch_mode;
    bool has_anim_interp = false;
    bool anim_interp = true;
    bool has_fps_limit = false;
    int fps_limit = 0;
};

namespace detail {

inline std::string TrimLowerAscii(const std::string& raw) {
    size_t b = 0;
    while (b < raw.size() && std::isspace(static_cast<unsigned char>(raw[b]))) ++b;
    size_t e = raw.size();
    while (e > b && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    std::string out;
    out.reserve(e - b);
    for (size_t i = b; i < e; ++i) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i]))));
    }
    return out;
}

inline void SkipWs(const std::string& s, size_t& pos) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
}

inline bool ParseJsonString(const std::string& s, size_t& pos, std::string& out) {
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= s.size()) return false;
            char esc = s[pos++];
            switch (esc) {
                case '"':
                case '\\':
                case '/':
                    out.push_back(esc);
                    break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default:
                    out.push_back(esc);
                    break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

inline bool SkipNestedValue(const std::string& s, size_t& pos, char open_ch, char close_ch) {
    int depth = 0;
    while (pos < s.size()) {
        char c = s[pos];
        if (c == '"') {
            std::string dummy;
            if (!ParseJsonString(s, pos, dummy)) return false;
            continue;
        }
        ++pos;
        if (c == open_ch) {
            ++depth;
        } else if (c == close_ch) {
            --depth;
            if (depth == 0) return true;
        }
    }
    return false;
}

} // namespace detail

inline bool ParseToggleString(const std::string& raw, bool& out_val) {
    const std::string s = detail::TrimLowerAscii(raw);
    if (s.empty()) return false;

    if (s == "on" || s == "1" || s == "true" || s == "yes") {
        out_val = true;
        return true;
    }
    if (s == "off" || s == "0" || s == "false" || s == "no") {
        out_val = false;
        return true;
    }
    return false;
}

inline bool ParseBatchModeToken(const std::string& raw, std::string& out_mode) {
    const std::string s = detail::TrimLowerAscii(raw);
    if (s.empty()) return false;

    size_t tok_end = 0;
    while (tok_end < s.size() && !std::isspace(static_cast<unsigned char>(s[tok_end]))) {
        ++tok_end;
    }
    const std::string tok = s.substr(0, tok_end);
    if (tok == "off" || tok == "0" || tok == "false" || tok == "no") {
        out_mode = "off";
        return true;
    }
    if (tok == "telemetry" || tok == "pigman" || tok == "all") {
        out_mode = tok;
        return true;
    }
    if (tok == "v3" || tok == "multi_tex" || tok == "on" || tok == "1" || tok == "true" || tok == "yes") {
        out_mode = "all";
        return true;
    }
    if (tok == "dxt5_atlas" || tok == "dxt5" || tok == "v4_dxt5") {
        out_mode = "dxt5_atlas";
        return true;
    }
    if (tok == "rt_atlas" || tok == "rt" || tok == "v4_rt") {
        out_mode = "rt_atlas";
        return true;
    }
    return false;
}

inline bool ParseFpsLimitToken(const std::string& raw, int& out_fps) {
    const std::string s = detail::TrimLowerAscii(raw);
    if (s.empty()) return false;

    size_t tok_end = 0;
    while (tok_end < s.size() && !std::isspace(static_cast<unsigned char>(s[tok_end]))) {
        ++tok_end;
    }
    const std::string tok = s.substr(0, tok_end);
    if (tok == "-1" || tok == "vsync" || tok == "v-sync" || tok == "sync") {
        out_fps = kFpsLimitVsync;
        return true;
    }
    if (tok == "0" || tok == "unlimited" || tok == "uncapped" || tok == "off" || tok == "none") {
        out_fps = kFpsLimitUnlimited;
        return true;
    }

    int val = 0;
    for (char c : tok) {
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
        if (val > 1000) return false;
    }
    if (val == 0) {
        out_fps = 0;
        return true;
    }
    if (val >= 30 && val <= 1000) {
        out_fps = val;
        return true;
    }
    return false;
}

inline bool ParseNativeSettingsJson(const std::string& raw, NativeSettingsData& out) {
    out = NativeSettingsData{};

    const size_t obj_start = raw.find('{');
    if (obj_start == std::string::npos) return false;

    size_t pos = obj_start + 1;
    while (pos < raw.size()) {
        detail::SkipWs(raw, pos);
        if (pos >= raw.size()) break;
        if (raw[pos] == '}') {
            return out.has_batch_mode || out.has_anim_interp || out.has_fps_limit;
        }
        if (raw[pos] == ',') {
            ++pos;
            continue;
        }

        std::string key;
        if (!detail::ParseJsonString(raw, pos, key)) return false;

        detail::SkipWs(raw, pos);
        if (pos >= raw.size() || raw[pos] != ':') return false;
        ++pos;
        detail::SkipWs(raw, pos);
        if (pos >= raw.size()) return false;

        std::string val_str;
        bool val_is_string = false;
        if (raw[pos] == '"') {
            if (!detail::ParseJsonString(raw, pos, val_str)) return false;
            val_is_string = true;
        } else if (raw[pos] == '{') {
            if (!detail::SkipNestedValue(raw, pos, '{', '}')) return false;
        } else if (raw[pos] == '[') {
            if (!detail::SkipNestedValue(raw, pos, '[', ']')) return false;
        } else {
            const size_t start = pos;
            while (pos < raw.size() && raw[pos] != ',' && raw[pos] != '}' &&
                   !std::isspace(static_cast<unsigned char>(raw[pos]))) {
                ++pos;
            }
            if (pos == start) return false;
            val_str = raw.substr(start, pos - start);
        }

        if (key == "batch_mode" && val_is_string) {
            std::string parsed_mode;
            if (ParseBatchModeToken(val_str, parsed_mode)) {
                out.has_batch_mode = true;
                out.batch_mode = parsed_mode;
            }
        } else if (key == "anim_interp" && !val_str.empty()) {
            bool parsed_toggle = false;
            if (ParseToggleString(val_str, parsed_toggle)) {
                out.has_anim_interp = true;
                out.anim_interp = parsed_toggle;
            }
        } else if (key == "fps_limit" && !val_str.empty()) {
            int parsed_fps = 0;
            if (ParseFpsLimitToken(val_str, parsed_fps)) {
                out.has_fps_limit = true;
                out.fps_limit = parsed_fps;
            }
        }

        detail::SkipWs(raw, pos);
        if (pos < raw.size() && raw[pos] == ',') {
            ++pos;
        }
    }

    return false;
}

template <typename T>
inline bool PickNewerSetting(bool has_mod, int64_t mod_mtime, const T& mod_val,
                             bool has_txt, int64_t txt_mtime, const T& txt_val,
                             T& out) {
    if (has_mod && has_txt) {
        out = (mod_mtime >= txt_mtime) ? mod_val : txt_val;
        return true;
    }
    if (has_mod) {
        out = mod_val;
        return true;
    }
    if (has_txt) {
        out = txt_val;
        return true;
    }
    return false;
}

} // namespace dst::config
