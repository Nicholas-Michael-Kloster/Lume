#pragma once

#include "lume/dsp.hpp"
#include "lume/profiles.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume {

struct VoiceInfo {
    std::string short_name;
    std::string friendly_name;
    std::string gender;
    std::string locale;
    bool is_native = false;
};

struct ResolvedVoice {
    std::string voice_id;
    std::optional<VoiceProfile> custom_profile;
};

// Exact C++20 implementation of Edge Neural TTS Sec-MS-GEC v2 token (CS64 + custom SHA-256)
[[nodiscard]] std::string generate_sec_ms_gec_v2(double unix_timestamp_sec);

// Check whether voice_id targets one of the 5 open-weight local TTS engines
// (kokoro:, pocket:, chatterbox:, qwen3:, orpheus:)
[[nodiscard]] bool is_open_weight_local_voice(std::string_view voice_id) noexcept;

// Immediately interrupt any in-flight local TTS subprocess tree so Stop / voice switching never freezes UI
void cancel_active_tts() noexcept;

// Current global TTS cancellation epoch and predicate
[[nodiscard]] uint64_t current_tts_cancel_epoch() noexcept;
[[nodiscard]] bool is_tts_cancelled(uint64_t start_epoch) noexcept;

// Run lume_local_tts.py command (status, list-voices, download) directly from C++20 CLI
int run_local_model_hub_command(const std::vector<std::string>& args);

// List all available voices (Zoe x Natasha 3D, open-weight local models, Zoe Native 44.1kHz, Local Kokoro :8766, and Neural voices)
[[nodiscard]] std::vector<VoiceInfo> list_available_voices();

// Resolve shortcut ('zoe', 'helen', 'ava', 'zoe_noir') or ShortName prefix
[[nodiscard]] std::optional<ResolvedVoice> resolve_voice_name(
    std::string_view name,
    const ProfileStore& store,
    const std::vector<VoiceInfo>* cached_voices = nullptr);

// Decode arbitrary MP3 or WAV bytes into 44.1 kHz stereo float32 PCM
[[nodiscard]] StereoBuffer decode_audio_to_stereo_44k(const std::vector<uint8_t>& audio_bytes);

// Synthesize a single speech chunk into 44.1 kHz stereo float32 PCM with automatic multi-tier failover:
//   1. Native C++20 Rosenberg-Klatt 44.1 kHz 3D ('ZoeNative-3D' / 'ZoeNative-Mono')
//   2. Neural OpenSSL TLS 1.3 WebSocket ('ZoeNatasha-3D' fused with 3D DSP, or 24+ neural voices)
//   3. Local Kokoro-82M / Zoe-Voice Studio loopback (127.0.0.1:8766/api/perform)
//   4. Offline espeak-ng / C++20 ZoeNative-3D resilience fallback (never crashes offline)
[[nodiscard]] StereoBuffer synthesize_chunk_stereo(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct = 0,
    int pitch_hz = 0,
    int volume_pct = 0);

[[nodiscard]] StereoBuffer synthesize_chunk_stereo(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    const std::function<bool()>& should_cancel);

// Save processed audio (with 5-band C++ biquad EQ + Studio FX baked in) to .wav or .mp3
void save_synthesized_audio(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    bool apply_fx,
    const EqGains& eq,
    std::string_view effect_key,
    const std::filesystem::path& output_path);

}  // namespace lume
