#pragma once

#include "lume/json.hpp"

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume {

inline constexpr size_t kNumEqBands = 5;

struct EqBandSpec {
    std::string key;
    double freq_hz = 1000.0;
    double q = 1.0;
    std::string label;
    std::string hz_label;
};

using EqGains = std::array<double, kNumEqBands>;

struct VoiceProfile {
    std::string voice_id;
    std::string shortcut;
    std::string display_name;
    std::string tagline;
    int pitch_hz = 0;
    int rate_pct = 0;
    int volume_pct = 0;
    EqGains eq{0.0, 0.0, 0.0, 0.0, 0.0};
    std::string effect = "flat";
    bool is_tuned_default = false;
    bool is_custom = false;
    std::string custom_name;
};

struct EffectPreset {
    std::string key;
    std::string label;
    std::string description;
    std::vector<std::string> filters;
};

struct EqCurvePreset {
    std::string key;
    std::string label;
    EqGains eq{0.0, 0.0, 0.0, 0.0, 0.0};
};

struct SpeechChunk {
    std::string text;
    size_t start_byte = 0;
    size_t end_byte = 0;
};

struct TrustCue {
    double output_trust = 0.5;
    std::string clarity;
    double gain_scale = 1.0;
    double stereo_width = 1.0;
    double reverb_delay_ms = 90.0;
    double reverb_decay = 0.25;
    int reverb_iterations = 4;
    std::vector<std::string> trust_filters;
    std::string filtergraph;
};

[[nodiscard]] const std::array<EqBandSpec, kNumEqBands>& canonical_eq_bands();
[[nodiscard]] std::optional<size_t> eq_band_index(std::string_view key) noexcept;
[[nodiscard]] double clamp_finite(double val, double lo, double hi, double fallback);
[[nodiscard]] EqGains normalize_eq(const EqGains& raw) noexcept;
[[nodiscard]] EqGains eq_from_json(const JsonValue& val) noexcept;
[[nodiscard]] JsonValue eq_to_json(const EqGains& eq);
[[nodiscard]] EqGains parse_eq_arg(std::string_view raw, const EqGains& base_eq = {0, 0, 0, 0, 0});

[[nodiscard]] std::string format_pitch(int hz);
[[nodiscard]] std::string format_rate(int pct);
[[nodiscard]] std::string format_volume(int pct);
[[nodiscard]] int parse_signed_int(std::string_view raw, std::string_view unit = "");

[[nodiscard]] std::vector<SpeechChunk> split_speech_chunks(
    std::string_view text,
    size_t first_max_chars = 120,
    size_t max_chars = 300);

[[nodiscard]] std::filesystem::path get_user_config_dir();
[[nodiscard]] std::filesystem::path find_repo_profiles_file();

class ProfileStore {
public:
    explicit ProfileStore(
        std::filesystem::path repo_path = find_repo_profiles_file(),
        std::filesystem::path user_path = get_user_config_dir() / "voice_profiles.json");

    void reload();

    [[nodiscard]] std::string default_voice() const;
    [[nodiscard]] std::string preferred_voice_id() const;
    [[nodiscard]] std::vector<EqBandSpec> eq_bands() const;

    [[nodiscard]] std::map<std::string, VoiceProfile> list_female_profiles() const;
    [[nodiscard]] std::map<std::string, EffectPreset> list_effect_presets() const;
    [[nodiscard]] std::map<std::string, EqCurvePreset> list_eq_curves() const;
    [[nodiscard]] std::map<std::string, VoiceProfile> list_custom_profiles() const;
    [[nodiscard]] std::map<std::string, std::string> get_voice_shortcuts() const;
    [[nodiscard]] std::map<std::string, std::string> get_display_names() const;

    [[nodiscard]] VoiceProfile get_repo_voice_default(const std::string& voice_id) const;
    [[nodiscard]] VoiceProfile get_voice_profile(const std::string& voice_id, bool tuned = true) const;
    [[nodiscard]] std::optional<VoiceProfile> get_custom_profile(std::string_view name) const;

    std::filesystem::path save_default_voice(const std::string& voice_id, std::string_view shortcut = "");
    std::filesystem::path save_voice_override(const std::string& voice_id, const VoiceProfile& settings);
    void reset_voice_override(const std::string& voice_id);
    std::filesystem::path save_custom_profile(std::string_view name, const VoiceProfile& settings);

    void export_profile(const std::filesystem::path& path, const VoiceProfile& profile) const;
    [[nodiscard]] VoiceProfile import_profile(const std::filesystem::path& path) const;

private:
    std::filesystem::path save_user_data();
    [[nodiscard]] VoiceProfile normalize_profile_json(
        const std::string& voice_id,
        const JsonValue& raw,
        bool is_tuned) const;

    std::filesystem::path repo_path_;
    std::filesystem::path user_path_;
    JsonValue repo_data_;
    JsonValue user_data_;
    JsonValue merged_;
};

[[nodiscard]] std::string build_filtergraph(
    const EqGains& eq,
    const std::string& effect_key,
    const ProfileStore& store,
    const std::vector<std::string>& extra_filters = {});

[[nodiscard]] TrustCue build_trust_lume_cue(
    double output_trust,
    const EqGains& base_eq,
    const std::string& effect_key,
    const ProfileStore& store);

}  // namespace lume
