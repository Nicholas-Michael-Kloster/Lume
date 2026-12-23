#include "lume/profiles.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace lume {
namespace {

std::string to_lower(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trim(std::string_view sv) {
    size_t s = 0;
    while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s]))) ++s;
    size_t e = sv.size();
    while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(s, e - s));
}

std::string read_file_utf8(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        throw std::runtime_error("Cannot read file: " + p.string());
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

void write_file_atomic(const std::filesystem::path& target, const std::string& content) {
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path());
    }
    std::filesystem::path tmp = target;
    tmp += ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            throw std::runtime_error("Cannot open temporary file for writing: " + tmp.string());
        }
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.flush();
        if (!ofs) {
            throw std::runtime_error("Failed writing temporary file: " + tmp.string());
        }
    }
    std::filesystem::rename(tmp, target);
}

const std::map<std::string, std::string>& male_shortcuts() {
    static const std::map<std::string, std::string> kMale{
        {"guy", "en-US-GuyNeural"},
        {"ryan", "en-GB-RyanNeural"},
        {"william", "en-AU-WilliamNeural"},
        {"connor", "en-IE-ConnorNeural"},
        {"alex", "en-US-BrianMultilingualNeural"},
        {"brian", "en-US-BrianNeural"},
        {"brian-ml", "en-US-BrianMultilingualNeural"},
        {"christopher", "en-US-ChristopherNeural"},
        {"eric", "en-US-EricNeural"},
        {"steffan", "en-US-SteffanNeural"},
        {"oliver", "en-GB-OliverNeural"},
    };
    return kMale;
}

size_t utf8_prev_boundary(std::string_view sv, size_t pos) noexcept {
    pos = std::min(pos, sv.size());
    while (pos > 0 && (static_cast<unsigned char>(sv[pos]) & 0xC0) == 0x80) {
        --pos;
    }
    return pos;
}

}  // namespace

const std::array<EqBandSpec, kNumEqBands>& canonical_eq_bands() {
    static const std::array<EqBandSpec, kNumEqBands> kBands{{
        {"warmth", 120.0, 1.0, "Warmth", "120 Hz"},
        {"body", 350.0, 1.0, "Body", "350 Hz"},
        {"mid", 1200.0, 1.0, "Mid", "1.2 kHz"},
        {"presence", 3200.0, 1.1, "Presence", "3.2 kHz"},
        {"air", 9000.0, 0.9, "Air", "9 kHz"},
    }};
    return kBands;
}

std::optional<size_t> eq_band_index(std::string_view key) noexcept {
    std::string k = to_lower(trim(key));
    const auto& bands = canonical_eq_bands();
    for (size_t i = 0; i < bands.size(); ++i) {
        if (bands[i].key == k) return i;
    }
    return std::nullopt;
}

double clamp_finite(double val, double lo, double hi, double fallback) {
    if (!std::isfinite(val)) {
        return std::clamp(fallback, lo, hi);
    }
    return std::clamp(val, lo, hi);
}

EqGains normalize_eq(const EqGains& raw) noexcept {
    EqGains out{};
    for (size_t i = 0; i < kNumEqBands; ++i) {
        double v = clamp_finite(raw[i], -12.0, 12.0, 0.0);
        out[i] = std::round(v * 100.0) / 100.0;
    }
    return out;
}

EqGains eq_from_json(const JsonValue& val) noexcept {
    EqGains out{0.0, 0.0, 0.0, 0.0, 0.0};
    if (!val.is_object()) return out;
    const auto& bands = canonical_eq_bands();
    for (size_t i = 0; i < bands.size(); ++i) {
        const auto& v = val.get(bands[i].key);
        if (v.is_number()) {
            out[i] = v.as_double(0.0);
        }
    }
    return normalize_eq(out);
}

JsonValue eq_to_json(const EqGains& eq) {
    EqGains clean = normalize_eq(eq);
    JsonValue::Object obj;
    const auto& bands = canonical_eq_bands();
    for (size_t i = 0; i < bands.size(); ++i) {
        obj[bands[i].key] = JsonValue(clean[i]);
    }
    return JsonValue(std::move(obj));
}

EqGains parse_eq_arg(std::string_view raw, const EqGains& base_eq) {
    std::string text = trim(raw);
    if (text.empty()) {
        throw std::invalid_argument("EQ specification cannot be empty.");
    }

    auto parse_strict_double = [](const std::string& token) -> double {
        std::string low = to_lower(token);
        if (low.find("nan") != std::string::npos || low.find("inf") != std::string::npos) {
            throw std::invalid_argument("Non-finite EQ gain: " + token);
        }
        char* end_ptr = nullptr;
        double val = std::strtod(token.c_str(), &end_ptr);
        if (!end_ptr || *end_ptr != '\0' || !std::isfinite(val)) {
            throw std::invalid_argument("Invalid numeric EQ gain: " + token);
        }
        return std::round(std::clamp(val, -12.0, 12.0) * 100.0) / 100.0;
    };

    std::vector<std::string> parts;
    std::stringstream ss(text);
    std::string item;
    while (std::getline(ss, item, ',')) {
        parts.push_back(trim(item));
    }
    if (!text.empty() && text.back() == ',') {
        parts.emplace_back("");
    }

    if (text.find('=') != std::string::npos) {
        EqGains out = normalize_eq(base_eq);
        for (const auto& part : parts) {
            if (part.empty()) continue;
            auto eq_pos = part.find('=');
            if (eq_pos == std::string::npos) {
                throw std::invalid_argument("Invalid key=value token in EQ spec: " + part);
            }
            std::string k = trim(std::string_view(part).substr(0, eq_pos));
            std::string v = trim(std::string_view(part).substr(eq_pos + 1));
            auto idx = eq_band_index(k);
            if (!idx) {
                throw std::invalid_argument(
                    "Unknown EQ band '" + k + "'. Valid bands: warmth, body, mid, presence, air");
            }
            out[*idx] = parse_strict_double(v);
        }
        return out;
    }

    if (parts.size() != kNumEqBands) {
        throw std::invalid_argument(
            "Positional EQ spec must have 5 comma-separated numbers (warmth, body, mid, presence, air)");
    }
    EqGains out{};
    for (size_t i = 0; i < kNumEqBands; ++i) {
        if (parts[i].empty()) {
            throw std::invalid_argument("Empty numeric gain in positional EQ spec");
        }
        out[i] = parse_strict_double(parts[i]);
    }
    return out;
}

std::string format_pitch(int hz) {
    int c = std::clamp(hz, -200, 200);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%+dHz", c);
    return buf;
}

std::string format_rate(int pct) {
    int c = std::clamp(pct, -100, 300);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%+d%%", c);
    return buf;
}

std::string format_volume(int pct) {
    int c = std::clamp(pct, -100, 200);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%+d%%", c);
    return buf;
}

int parse_signed_int(std::string_view raw, std::string_view unit) {
    std::string s = trim(raw);
    if (!unit.empty()) {
        std::string low_s = to_lower(s);
        std::string low_u = to_lower(unit);
        if (low_s.size() >= low_u.size() &&
            low_s.compare(low_s.size() - low_u.size(), low_u.size(), low_u) == 0) {
            s = trim(std::string_view(s).substr(0, s.size() - low_u.size()));
        }
    }
    std::string low_s = to_lower(s);
    if (low_s.size() >= 2 && low_s.substr(low_s.size() - 2) == "hz") {
        s = trim(std::string_view(s).substr(0, s.size() - 2));
    } else if (!low_s.empty() && low_s.back() == '%') {
        s = trim(std::string_view(s).substr(0, s.size() - 1));
    }
    if (s.empty()) {
        throw std::invalid_argument("Expected signed integer, got empty value");
    }
    size_t idx = (s[0] == '+' || s[0] == '-') ? 1 : 0;
    if (idx >= s.size()) {
        throw std::invalid_argument("Expected signed integer, got: " + std::string(raw));
    }
    for (size_t i = idx; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
            throw std::invalid_argument("Expected signed integer, got: " + std::string(raw));
        }
    }
    return std::stoi(s);
}

std::vector<SpeechChunk> split_speech_chunks(
    std::string_view text,
    size_t first_max_chars,
    size_t max_chars) {
    std::vector<SpeechChunk> empty;
    if (trim(text).empty()) return empty;

    first_max_chars = std::max<size_t>(32, first_max_chars);
    max_chars = std::max<size_t>(first_max_chars, max_chars);

    // Step 1: Collect sentence or newline atoms with exact byte spans
    std::vector<SpeechChunk> atoms;
    size_t n = text.size();
    size_t seg_start = 0;

    auto push_trimmed_span = [&](size_t s, size_t e) {
        while (s < e && std::isspace(static_cast<unsigned char>(text[s]))) ++s;
        while (e > s && std::isspace(static_cast<unsigned char>(text[e - 1]))) --e;
        if (e > s) {
            atoms.push_back(SpeechChunk{std::string(text.substr(s, e - s)), s, e});
        }
    };

    size_t i = 0;
    while (i < n) {
        char c = text[i];
        if (c == '\n') {
            push_trimmed_span(seg_start, i);
            while (i < n && text[i] == '\n') ++i;
            seg_start = i;
            continue;
        }
        if (c == '.' || c == '!' || c == '?') {
            size_t j = i + 1;
            if (j >= n || std::isspace(static_cast<unsigned char>(text[j]))) {
                push_trimmed_span(seg_start, j);
                while (j < n && text[j] != '\n' && std::isspace(static_cast<unsigned char>(text[j]))) ++j;
                seg_start = j;
                i = j;
                continue;
            }
        }
        ++i;
    }
    if (seg_start < n) {
        push_trimmed_span(seg_start, n);
    }

    // Step 2: Subdivide oversized atoms at clause (, ; :) or UTF-8 word boundaries
    std::vector<SpeechChunk> refined;
    for (size_t a_idx = 0; a_idx < atoms.size(); ++a_idx) {
        const auto& atom = atoms[a_idx];
        size_t budget = (a_idx == 0 && refined.empty()) ? first_max_chars : max_chars;
        if (atom.text.size() <= budget) {
            refined.push_back(atom);
            continue;
        }
        std::string_view rem_view(text.substr(atom.start_byte, atom.end_byte - atom.start_byte));
        size_t cur_off = 0;
        while (cur_off < rem_view.size()) {
            size_t active_budget = refined.empty() ? first_max_chars : max_chars;
            std::string_view rem = rem_view.substr(cur_off);
            if (rem.size() <= active_budget) {
                size_t lead = 0;
                while (lead < rem.size() && std::isspace(static_cast<unsigned char>(rem[lead]))) ++lead;
                size_t tail = rem.size();
                while (tail > lead && std::isspace(static_cast<unsigned char>(rem[tail - 1]))) --tail;
                if (tail > lead) {
                    size_t s0 = atom.start_byte + cur_off + lead;
                    size_t e0 = atom.start_byte + cur_off + tail;
                    refined.push_back(SpeechChunk{std::string(text.substr(s0, e0 - s0)), s0, e0});
                }
                break;
            }
            size_t safe_lim = utf8_prev_boundary(rem, active_budget);
            if (safe_lim == 0) safe_lim = active_budget;
            std::string_view win = rem.substr(0, safe_lim);

            size_t cut = 0;
            size_t min_clause = std::max<size_t>(24, active_budget / 3);
            for (size_t k = min_clause; k + 1 < win.size(); ++k) {
                if ((win[k] == ',' || win[k] == ';' || win[k] == ':') &&
                    std::isspace(static_cast<unsigned char>(win[k + 1]))) {
                    cut = k + 2;
                }
            }
            if (cut == 0) {
                size_t ws = win.find_last_of(" \t\r");
                cut = (ws != std::string_view::npos && ws >= 16) ? (ws + 1) : safe_lim;
            }
            std::string_view piece = rem.substr(0, cut);
            size_t lead = 0;
            while (lead < piece.size() && std::isspace(static_cast<unsigned char>(piece[lead]))) ++lead;
            size_t tail = piece.size();
            while (tail > lead && std::isspace(static_cast<unsigned char>(piece[tail - 1]))) --tail;
            if (tail > lead) {
                size_t s0 = atom.start_byte + cur_off + lead;
                size_t e0 = atom.start_byte + cur_off + tail;
                refined.push_back(SpeechChunk{std::string(text.substr(s0, e0 - s0)), s0, e0});
            }
            cur_off += cut;
        }
    }

    // Step 3: Coalesce short adjacent sentences after Chunk 0 within the same paragraph
    if (refined.size() <= 2) {
        return refined;
    }
    std::vector<SpeechChunk> out;
    out.push_back(refined[0]);
    SpeechChunk cur = refined[1];
    for (size_t k = 2; k < refined.size(); ++k) {
        const auto& nxt = refined[k];
        std::string_view gap = text.substr(cur.end_byte, nxt.start_byte - cur.end_byte);
        if (gap.find("\n\n") == std::string_view::npos &&
            gap.find("\r\n\r\n") == std::string_view::npos &&
            (cur.text.size() + 1 + nxt.text.size()) <= max_chars) {
            cur.end_byte = nxt.end_byte;
            cur.text = trim(text.substr(cur.start_byte, cur.end_byte - cur.start_byte));
        } else {
            out.push_back(std::move(cur));
            cur = nxt;
        }
    }
    out.push_back(std::move(cur));
    return out;
}

std::filesystem::path get_user_config_dir() {
    if (const char* ov = std::getenv("LUME_CONFIG_DIR"); ov && *ov) {
        return std::filesystem::path(ov);
    }
#if defined(_WIN32)
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        return std::filesystem::path(appdata) / "Lume";
    }
    if (const char* home = std::getenv("USERPROFILE"); home && *home) {
        return std::filesystem::path(home) / "AppData" / "Roaming" / "Lume";
    }
    return std::filesystem::current_path() / ".lume";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    std::filesystem::path base = (home && *home) ? std::filesystem::path(home) : std::filesystem::current_path();
    return base / "Library" / "Application Support" / "Lume";
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return std::filesystem::path(xdg) / "lume";
    }
    const char* home = std::getenv("HOME");
    std::filesystem::path base = (home && *home) ? std::filesystem::path(home) : std::filesystem::current_path();
    return base / ".config" / "lume";
#endif
}

std::filesystem::path find_repo_profiles_file() {
    if (const char* env_root = std::getenv("LUME_REPO_ROOT"); env_root && *env_root) {
        auto cand = std::filesystem::path(env_root) / "voice_profiles.json";
        if (std::filesystem::exists(cand)) return cand;
    }
    std::vector<std::filesystem::path> candidates;
    candidates.push_back(std::filesystem::current_path() / "voice_profiles.json");
#if defined(__linux__)
    char exe_buf[4096];
    ssize_t len = ::readlink("/proc/self/exe", exe_buf, sizeof(exe_buf) - 1);
    if (len > 0) {
        exe_buf[len] = '\0';
        std::filesystem::path exe_dir = std::filesystem::path(exe_buf).parent_path();
        candidates.push_back(exe_dir / "voice_profiles.json");
        candidates.push_back(exe_dir.parent_path() / "voice_profiles.json");
        candidates.push_back(exe_dir.parent_path() / "share" / "lume" / "voice_profiles.json");
    }
#endif
    candidates.emplace_back("/usr/share/lume/voice_profiles.json");
#ifdef LUME_DEFAULT_DATA_DIR
    candidates.push_back(std::filesystem::path(LUME_DEFAULT_DATA_DIR) / "voice_profiles.json");
#endif
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(c, ec)) {
            return c;
        }
    }
    return std::filesystem::path("voice_profiles.json");
}

ProfileStore::ProfileStore(std::filesystem::path repo_path, std::filesystem::path user_path)
    : repo_path_(std::move(repo_path)), user_path_(std::move(user_path)) {
    reload();
}

void ProfileStore::reload() {
    std::error_code ec;
    if (std::filesystem::is_regular_file(repo_path_, ec)) {
        repo_data_ = JsonValue::parse(read_file_utf8(repo_path_));
    } else {
        JsonValue::Object fallback;
        fallback["version"] = JsonValue(1);
        fallback["default_voice"] = JsonValue("zoe");
        fallback["preferred_voice_id"] = JsonValue("ZoeNatasha-3D");
        JsonValue::Object flat_fx;
        JsonValue::Object flat_entry;
        flat_entry["label"] = JsonValue("Clean / Dry");
        flat_entry["description"] = JsonValue("Unprocessed audio");
        flat_entry["filters"] = JsonValue(JsonValue::Array{});
        flat_fx["flat"] = JsonValue(std::move(flat_entry));
        fallback["effect_presets"] = JsonValue(std::move(flat_fx));
        fallback["eq_curves"] = JsonValue(JsonValue::Object{});
        fallback["female_profiles"] = JsonValue(JsonValue::Object{});
        fallback["custom_profiles"] = JsonValue(JsonValue::Object{});
        repo_data_ = JsonValue(std::move(fallback));
    }

    user_data_ = JsonValue(JsonValue::Object{});
    if (std::filesystem::is_regular_file(user_path_, ec)) {
        try {
            JsonValue parsed = JsonValue::parse(read_file_utf8(user_path_));
            if (parsed.is_object()) {
                user_data_ = std::move(parsed);
            }
        } catch (...) {
            user_data_ = JsonValue(JsonValue::Object{});
        }
    }
    merged_ = deep_merge_json(repo_data_, user_data_);
}

std::filesystem::path ProfileStore::save_user_data() {
    write_file_atomic(user_path_, user_data_.dump(2) + "\n");
    merged_ = deep_merge_json(repo_data_, user_data_);
    return user_path_;
}

std::string ProfileStore::default_voice() const {
    return merged_.get("default_voice").as_string("zoe");
}

std::string ProfileStore::preferred_voice_id() const {
    return merged_.get("preferred_voice_id").as_string("ZoeNatasha-3D");
}

std::vector<EqBandSpec> ProfileStore::eq_bands() const {
    const auto& canon = canonical_eq_bands();
    return std::vector<EqBandSpec>(canon.begin(), canon.end());
}

VoiceProfile ProfileStore::normalize_profile_json(
    const std::string& voice_id,
    const JsonValue& raw,
    bool is_tuned) const {
    VoiceProfile p;
    p.voice_id = voice_id;
    p.shortcut = raw.get("shortcut").as_string("");
    p.display_name = raw.get("display_name").as_string("");
    p.tagline = raw.get("tagline").as_string(raw.get("description").as_string(""));
    p.pitch_hz = std::clamp(raw.get("pitch").as_int(0), -50, 50);
    p.rate_pct = std::clamp(raw.get("rate").as_int(0), -60, 120);
    p.volume_pct = std::clamp(raw.get("volume").as_int(0), -50, 50);
    p.eq = eq_from_json(raw.get("eq"));
    p.effect = raw.get("effect").as_string(is_tuned ? "zoe_velvet" : "flat");
    p.is_tuned_default = is_tuned;
    return p;
}

std::map<std::string, VoiceProfile> ProfileStore::list_female_profiles() const {
    std::map<std::string, VoiceProfile> out;
    for (const auto& [vid, cfg] : merged_.get("female_profiles").as_object()) {
        out[vid] = normalize_profile_json(vid, cfg, true);
    }
    return out;
}

std::map<std::string, EffectPreset> ProfileStore::list_effect_presets() const {
    std::map<std::string, EffectPreset> out;
    for (const auto& [key, cfg] : merged_.get("effect_presets").as_object()) {
        EffectPreset ep;
        ep.key = key;
        ep.label = cfg.get("label").as_string(key);
        ep.description = cfg.get("description").as_string("");
        for (const auto& f : cfg.get("filters").as_array()) {
            std::string fs = f.as_string("");
            if (!fs.empty()) ep.filters.push_back(std::move(fs));
        }
        out[key] = std::move(ep);
    }
    return out;
}

std::map<std::string, EqCurvePreset> ProfileStore::list_eq_curves() const {
    std::map<std::string, EqCurvePreset> out;
    for (const auto& [key, cfg] : merged_.get("eq_curves").as_object()) {
        EqCurvePreset c;
        c.key = key;
        c.label = cfg.get("label").as_string(key);
        c.eq = eq_from_json(cfg.get("eq"));
        out[key] = std::move(c);
    }
    return out;
}

std::map<std::string, VoiceProfile> ProfileStore::list_custom_profiles() const {
    std::map<std::string, VoiceProfile> out;
    std::string pref = preferred_voice_id();
    for (const auto& [cname, cfg] : merged_.get("custom_profiles").as_object()) {
        std::string vid = cfg.get("voice_id").as_string(pref);
        VoiceProfile p = normalize_profile_json(vid, cfg, true);
        p.is_custom = true;
        p.custom_name = cname;
        out[cname] = std::move(p);
    }
    return out;
}

std::map<std::string, std::string> ProfileStore::get_voice_shortcuts() const {
    std::map<std::string, std::string> shortcuts = male_shortcuts();
    for (const auto& [vid, cfg] : merged_.get("female_profiles").as_object()) {
        std::string sc = to_lower(cfg.get("shortcut").as_string(""));
        if (!sc.empty()) {
            shortcuts[sc] = vid;
        }
    }
    {
        std::error_code lec;
        auto local_manifest = get_user_config_dir() / "local_voices.json";
        if (std::filesystem::is_regular_file(local_manifest, lec)) {
            try {
                JsonValue doc = JsonValue::parse(read_file_utf8(local_manifest));
                for (const auto& item : doc.get("voices").as_array()) {
                    std::string sc = to_lower(item.get("shortcut").as_string(""));
                    std::string vid = item.get("id").as_string("");
                    if (!sc.empty() && !vid.empty()) {
                        shortcuts[sc] = vid;
                    }
                }
            } catch (...) {
            }
        }
    }
    if (shortcuts.find("zoe") == shortcuts.end()) {
        shortcuts["zoe"] = preferred_voice_id();
    }
    if (shortcuts.find("ava-ml") == shortcuts.end()) {
        shortcuts["ava-ml"] = "en-US-AvaMultilingualNeural";
    }
    return shortcuts;
}

std::map<std::string, std::string> ProfileStore::get_display_names() const {
    std::map<std::string, std::string> names{
        {"en-US-BrianMultilingualNeural", "Brian (ML)"},
        {"en-US-ChristopherNeural", "Christopher"},
    };
    for (const auto& [vid, cfg] : merged_.get("female_profiles").as_object()) {
        std::string dn = cfg.get("display_name").as_string("");
        if (!dn.empty()) {
            names[vid] = dn;
            if (vid == "en-IE-EmilyNeural") {
                names["EmilyNeural"] = dn;
            }
        }
    }
    {
        std::error_code lec;
        auto local_manifest = get_user_config_dir() / "local_voices.json";
        if (std::filesystem::is_regular_file(local_manifest, lec)) {
            try {
                JsonValue doc = JsonValue::parse(read_file_utf8(local_manifest));
                for (const auto& item : doc.get("voices").as_array()) {
                    std::string vid = item.get("id").as_string("");
                    std::string dn = item.get("display_name").as_string("");
                    if (!vid.empty() && !dn.empty()) {
                        names[vid] = dn;
                    }
                }
            } catch (...) {
            }
        }
    }
    return names;
}

VoiceProfile ProfileStore::get_repo_voice_default(const std::string& voice_id) const {
    const auto& fem = repo_data_.get("female_profiles");
    if (fem.contains(voice_id)) {
        return normalize_profile_json(voice_id, fem.get(voice_id), true);
    }
    return normalize_profile_json(voice_id, JsonValue(), false);
}

VoiceProfile ProfileStore::get_voice_profile(const std::string& voice_id, bool tuned) const {
    if (!tuned) {
        VoiceProfile raw;
        raw.voice_id = voice_id;
        raw.tagline = "Raw unprocessed voice";
        raw.effect = "flat";
        raw.is_tuned_default = false;
        return raw;
    }
    const auto& fem = merged_.get("female_profiles");
    const auto& ov = merged_.get("voice_overrides");
    bool is_tuned = fem.contains(voice_id) || ov.contains(voice_id);
    JsonValue base = fem.contains(voice_id) ? fem.get(voice_id) : JsonValue(JsonValue::Object{});
    if (!fem.contains(voice_id)) {
        // Also inspect optional machine-local exclusive voices manifest (~/.config/lume/local_voices.json)
        std::error_code lec;
        auto local_manifest = get_user_config_dir() / "local_voices.json";
        if (std::filesystem::is_regular_file(local_manifest, lec)) {
            try {
                JsonValue doc = JsonValue::parse(read_file_utf8(local_manifest));
                for (const auto& item : doc.get("voices").as_array()) {
                    if (item.get("id").as_string("") == voice_id) {
                        base = item;
                        is_tuned = true;
                        break;
                    }
                }
            } catch (...) {
            }
        }
    }
    if (ov.contains(voice_id) && ov.get(voice_id).is_object()) {
        base = deep_merge_json(base, ov.get(voice_id));
    }
    if (!is_tuned) {
        return normalize_profile_json(voice_id, JsonValue(), false);
    }
    return normalize_profile_json(voice_id, base, true);
}

std::optional<VoiceProfile> ProfileStore::get_custom_profile(std::string_view name) const {
    std::string needle = to_lower(trim(name));
    if (needle.empty()) return std::nullopt;
    std::string pref = preferred_voice_id();
    for (const auto& [k, cfg] : merged_.get("custom_profiles").as_object()) {
        if (to_lower(k) == needle) {
            std::string vid = cfg.get("voice_id").as_string(pref);
            VoiceProfile p = normalize_profile_json(vid, cfg, true);
            p.is_custom = true;
            p.custom_name = k;
            return p;
        }
    }
    return std::nullopt;
}

std::filesystem::path ProfileStore::save_default_voice(
    const std::string& voice_id,
    std::string_view shortcut) {
    user_data_["preferred_voice_id"] = JsonValue(voice_id);
    if (!shortcut.empty()) {
        user_data_["default_voice"] = JsonValue(shortcut);
    } else {
        std::string found;
        for (const auto& [sc, vid] : get_voice_shortcuts()) {
            if (vid == voice_id) {
                found = sc;
                break;
            }
        }
        user_data_["default_voice"] = JsonValue(found.empty() ? voice_id : found);
    }
    return save_user_data();
}

std::filesystem::path ProfileStore::save_voice_override(
    const std::string& voice_id,
    const VoiceProfile& settings) {
    JsonValue::Object entry;
    entry["pitch"] = JsonValue(std::clamp(settings.pitch_hz, -50, 50));
    entry["rate"] = JsonValue(std::clamp(settings.rate_pct, -60, 120));
    entry["volume"] = JsonValue(std::clamp(settings.volume_pct, -50, 50));
    entry["eq"] = eq_to_json(settings.eq);
    entry["effect"] = JsonValue(settings.effect.empty() ? "flat" : settings.effect);
    user_data_["voice_overrides"][voice_id] = JsonValue(std::move(entry));
    return save_user_data();
}

void ProfileStore::reset_voice_override(const std::string& voice_id) {
    if (!user_data_.contains("voice_overrides")) return;
    auto& ov = user_data_["voice_overrides"].as_object_mut();
    auto it = ov.find(voice_id);
    if (it != ov.end()) {
        ov.erase(it);
        if (ov.empty()) {
            user_data_.as_object_mut().erase("voice_overrides");
        }
        save_user_data();
    }
}

std::filesystem::path ProfileStore::save_custom_profile(
    std::string_view name,
    const VoiceProfile& settings) {
    std::string clean;
    for (char c : trim(name)) {
        clean.push_back(std::isspace(static_cast<unsigned char>(c)) ? '_' : c);
    }
    if (clean.empty()) {
        throw std::invalid_argument("Profile name cannot be empty.");
    }
    JsonValue::Object entry;
    entry["voice_id"] = JsonValue(settings.voice_id.empty() ? preferred_voice_id() : settings.voice_id);
    entry["pitch"] = JsonValue(std::clamp(settings.pitch_hz, -50, 50));
    entry["rate"] = JsonValue(std::clamp(settings.rate_pct, -60, 120));
    entry["volume"] = JsonValue(std::clamp(settings.volume_pct, -50, 50));
    entry["eq"] = eq_to_json(settings.eq);
    entry["effect"] = JsonValue(settings.effect.empty() ? "zoe_velvet" : settings.effect);
    entry["description"] = JsonValue(
        settings.tagline.empty() ? ("Custom profile '" + clean + "'") : settings.tagline);
    user_data_["custom_profiles"][clean] = JsonValue(std::move(entry));
    return save_user_data();
}

void ProfileStore::export_profile(
    const std::filesystem::path& path,
    const VoiceProfile& profile) const {
    JsonValue::Object clean;
    clean["voice_id"] = JsonValue(profile.voice_id.empty() ? preferred_voice_id() : profile.voice_id);
    clean["pitch"] = JsonValue(std::clamp(profile.pitch_hz, -50, 50));
    clean["rate"] = JsonValue(std::clamp(profile.rate_pct, -60, 120));
    clean["volume"] = JsonValue(std::clamp(profile.volume_pct, -50, 50));
    clean["eq"] = eq_to_json(profile.eq);
    clean["effect"] = JsonValue(profile.effect.empty() ? "zoe_velvet" : profile.effect);
    if (!profile.custom_name.empty()) {
        clean["name"] = JsonValue(profile.custom_name);
    }
    if (!profile.tagline.empty()) {
        clean["description"] = JsonValue(profile.tagline);
    }
    write_file_atomic(path, JsonValue(std::move(clean)).dump(2) + "\n");
}

VoiceProfile ProfileStore::import_profile(const std::filesystem::path& path) const {
    JsonValue raw = JsonValue::parse(read_file_utf8(path));
    if (!raw.is_object()) {
        throw std::runtime_error("Profile JSON must be an object.");
    }
    std::string vid = raw.get("voice_id").as_string(preferred_voice_id());
    VoiceProfile p = normalize_profile_json(vid, raw, true);
    p.custom_name = raw.get("name").as_string("");
    return p;
}

std::string build_filtergraph(
    const EqGains& eq,
    const std::string& effect_key,
    const ProfileStore& store,
    const std::vector<std::string>& extra_filters) {
    EqGains clean_eq = normalize_eq(eq);
    const auto& bands = canonical_eq_bands();
    std::vector<std::string> filters;
    bool has_positive_boost = false;

    for (size_t i = 0; i < kNumEqBands; ++i) {
        double g = clean_eq[i];
        if (std::fabs(g) >= 0.05) {
            if (g > 0.0) has_positive_boost = true;
            char buf[128];
            std::snprintf(
                buf, sizeof(buf), "equalizer=f=%.0f:t=q:w=%.2g:g=%.2f",
                bands[i].freq_hz, bands[i].q, g);
            filters.emplace_back(buf);
        }
    }

    auto presets = store.list_effect_presets();
    auto it = presets.find(effect_key);
    if (it == presets.end()) it = presets.find("flat");
    if (it != presets.end()) {
        for (const auto& f : it->second.filters) {
            if (!f.empty()) filters.push_back(f);
        }
    }
    for (const auto& f : extra_filters) {
        if (!f.empty()) filters.push_back(f);
    }

    bool has_limiter = std::any_of(filters.begin(), filters.end(), [](const std::string& f) {
        return f.rfind("alimiter", 0) == 0;
    });
    if (has_positive_boost && !has_limiter) {
        filters.emplace_back("alimiter=limit=0.95");
    }

    std::string joined;
    for (size_t i = 0; i < filters.size(); ++i) {
        if (i > 0) joined.push_back(',');
        joined += filters[i];
    }
    return joined;
}

TrustCue build_trust_lume_cue(
    double output_trust,
    const EqGains& base_eq,
    const std::string& effect_key,
    const ProfileStore& store) {
    double trust = clamp_finite(output_trust, 0.0, 1.0, 0.5);
    double uncertainty = 1.0 - trust;
    double delay_ms = std::round((30.0 + uncertainty * 120.0) * 100.0) / 100.0;
    double decay = std::round((0.1 + uncertainty * 0.3) * 10000.0) / 10000.0;
    int iterations = 2 + static_cast<int>(uncertainty * 4.0);
    double stereo_width = std::round((0.3 + trust * 0.7) * 10000.0) / 10000.0;
    double gain_scale = std::round((0.45 + 0.55 * trust) * 10000.0) / 10000.0;
    double extra_m = std::round((0.25 + trust * 0.95) * 1000.0) / 1000.0;

    std::vector<std::string> tf;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "volume=%.3f", gain_scale);
    tf.emplace_back(buf);
    std::snprintf(buf, sizeof(buf), "extrastereo=m=%.3f", extra_m);
    tf.emplace_back(buf);
    if (trust < 0.75) {
        std::snprintf(buf, sizeof(buf), "aecho=0.8:0.88:%d:%.3f", static_cast<int>(std::llround(delay_ms)), decay);
        tf.emplace_back(buf);
    }

    TrustCue cue;
    cue.output_trust = std::round(trust * 10000.0) / 10000.0;
    cue.clarity = (trust > 0.7) ? "clear_and_confident" : (trust < 0.4 ? "hazy_and_uncertain" : "moderate_clarity");
    cue.gain_scale = gain_scale;
    cue.stereo_width = stereo_width;
    cue.reverb_delay_ms = delay_ms;
    cue.reverb_decay = decay;
    cue.reverb_iterations = iterations;
    cue.trust_filters = tf;
    cue.filtergraph = build_filtergraph(base_eq, effect_key, store, tf);
    return cue;
}

}  // namespace lume
