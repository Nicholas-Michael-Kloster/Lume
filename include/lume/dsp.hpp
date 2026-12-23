#pragma once

#include "lume/cuda_dsp.hpp"
#include "lume/profiles.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lume {

inline constexpr int kStudioSampleRate = 44100;

enum class EffectId : int {
    Flat = 0,
    Zoe3dMaster = 1,
    ZoeVelvet = 2,
    PodcastPro = 3,
    Fireside = 4,
    Cathedral = 5,
    VintageRadio = 6,
    CyberHolo = 7,
    WhisperAsmr = 8,
    VinylLofi = 9,
    StageChorus = 10,
};

[[nodiscard]] EffectId effect_id_from_key(std::string_view key) noexcept;
[[nodiscard]] std::string_view effect_key_from_id(EffectId id) noexcept;

struct BiquadCoeffs {
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
};

struct StereoBiquad {
    BiquadCoeffs c{};
    double z1_l = 0.0, z2_l = 0.0;
    double z1_r = 0.0, z2_r = 0.0;

    void reset() noexcept {
        z1_l = z2_l = z1_r = z2_r = 0.0;
    }

    inline void process_frame(float& l, float& r) noexcept {
        double xl = static_cast<double>(l);
        double yl = c.b0 * xl + z1_l;
        z1_l = c.b1 * xl - c.a1 * yl + z2_l;
        z2_l = c.b2 * xl - c.a2 * yl;

        double xr = static_cast<double>(r);
        double yr = c.b0 * xr + z1_r;
        z1_r = c.b1 * xr - c.a1 * yr + z2_r;
        z2_r = c.b2 * xr - c.a2 * yr;

        l = static_cast<float>(yl);
        r = static_cast<float>(yr);
    }
};

[[nodiscard]] BiquadCoeffs make_peaking_eq(double freq_hz, double q, double gain_db, double sr);
[[nodiscard]] BiquadCoeffs make_lowpass(double freq_hz, double q, double sr);
[[nodiscard]] BiquadCoeffs make_highpass(double freq_hz, double q, double sr);
[[nodiscard]] BiquadCoeffs make_notch(double freq_hz, double q, double sr);

// Real-time lock-free 5-Band Parametric Equalizer + 11 Studio FX Processor
// Zero heap allocations inside process_interleaved_stereo().
class RealtimeStudioDsp {
public:
    explicit RealtimeStudioDsp(int sample_rate = kStudioSampleRate);

    void reset();

    // Thread-safe real-time atomic updates from GUI sliders / curve canvas
    void set_enabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_release); }
    [[nodiscard]] bool enabled() const noexcept { return enabled_.load(std::memory_order_acquire); }

    void set_eq(const EqGains& gains_db) noexcept;
    [[nodiscard]] EqGains get_eq() const noexcept;

    void set_effect(EffectId id) noexcept { target_effect_.store(static_cast<int>(id), std::memory_order_release); }
    void set_effect(std::string_view key) noexcept { set_effect(effect_id_from_key(key)); }
    [[nodiscard]] EffectId effect() const noexcept {
        return static_cast<EffectId>(target_effect_.load(std::memory_order_acquire));
    }

    void set_volume_pct(int pct) noexcept {
        float clamped = static_cast<float>(std::clamp(pct, -80, 100));
        target_vol_pct_.store(clamped, std::memory_order_release);
    }

    void process_interleaved_stereo(float* interleaved_lr, size_t num_frames) noexcept;

    [[nodiscard]] std::array<float, kernels::kSpectrumBins> current_spectrum_db() const noexcept;

private:
    void update_smoothed_eq_coeffs() noexcept;
    void configure_effect_filters(EffectId id) noexcept;

    int sr_ = kStudioSampleRate;
    std::atomic<bool> enabled_{true};
    std::array<std::atomic<float>, kNumEqBands> target_eq_db_{};
    std::atomic<int> target_effect_{static_cast<int>(EffectId::ZoeVelvet)};
    std::atomic<float> target_vol_pct_{0.0f};

    std::array<double, kNumEqBands> smoothed_eq_db_{0.0, 0.0, 0.0, 0.0, 0.0};
    double smoothed_gain_ = 1.0;
    EffectId active_effect_ = EffectId::Flat;

    std::array<StereoBiquad, kNumEqBands> eq_filters_{};
    StereoBiquad fx_hp_{};
    StereoBiquad fx_lp_{};

    // Dynamics envelope follower (log-domain feed-forward soft-knee compressor)
    double comp_env_ = 0.0;

    // Pre-allocated stereo delay/reverb/modulation buffers (zero alloc in audio callback)
    std::vector<float> echo_buf_l_;
    std::vector<float> echo_buf_r_;
    size_t echo_write_ = 0;

    std::array<std::vector<float>, 4> comb_l_;
    std::array<std::vector<float>, 4> comb_r_;
    std::array<size_t, 4> comb_idx_{0, 0, 0, 0};
    std::array<std::vector<float>, 2> ap_l_;
    std::array<std::vector<float>, 2> ap_r_;
    std::array<size_t, 2> ap_idx_{0, 0};

    std::vector<float> mod_buf_l_;
    std::vector<float> mod_buf_r_;
    size_t mod_write_ = 0;
    double lfo_phase_ = 0.0;

    // Lock-free rolling mono ring buffer for live 60 FPS 64-bin spectrum visualization
    std::array<float, kernels::kSpectrumWindow> spec_ring_{};
    std::atomic<size_t> spec_write_{0};
    std::array<std::atomic<float>, kernels::kSpectrumBins> live_spectrum_db_{};
    size_t frames_since_spec_ = 0;
};

struct StereoBuffer {
    int sample_rate = kStudioSampleRate;
    std::vector<float> samples;  // Interleaved L, R, L, R

    [[nodiscard]] size_t frames() const noexcept { return samples.size() / 2; }
    [[nodiscard]] bool empty() const noexcept { return samples.empty(); }
};

[[nodiscard]] std::vector<uint8_t> encode_wav_pcm16(const StereoBuffer& buf);
[[nodiscard]] bool decode_wav_bytes(const uint8_t* data, size_t len, StereoBuffer& out);
[[nodiscard]] StereoBuffer resample_stereo_linear(const StereoBuffer& in, int target_sr);

// Woodworth 3D Binaural Spatializer + Schroeder Reverb (CUDA/AVX2 accelerated)
[[nodiscard]] StereoBuffer spatialize_binaural_3d(
    const std::vector<float>& mono,
    int sample_rate = kStudioSampleRate,
    float azimuth_deg = 8.0f,
    float elevation_deg = 12.0f,
    float wet = 0.16f,
    bool spatial_3d = true);

[[nodiscard]] StereoBuffer spatialize_binaural_3d(
    const std::vector<float>& mono,
    int sample_rate,
    float azimuth_deg,
    float elevation_deg,
    float wet,
    bool spatial_3d,
    const std::function<bool()>& should_cancel);

// Zoe x Natasha 44.1 kHz 3D Formant Glow & Binaural Fusion (CUDA/AVX2 accelerated)
[[nodiscard]] StereoBuffer fuse_with_zoe_native_3d_dsp(
    const std::vector<float>& mono_44k,
    int sample_rate = kStudioSampleRate,
    float volume_pct = 0.0f);

[[nodiscard]] StereoBuffer fuse_with_zoe_native_3d_dsp(
    const std::vector<float>& mono_44k,
    int sample_rate,
    float volume_pct,
    const std::function<bool()>& should_cancel);

// Pure C++20 Offline Zoe Native 44.1 kHz Rosenberg-Klatt + 5-Formant Speech & Singing Engine
[[nodiscard]] StereoBuffer synthesize_zoe_native_speech(
    std::string_view text,
    float pitch_offset_hz = 0.0f,
    float rate_offset_pct = 0.0f,
    float volume_offset_pct = 0.0f,
    bool spatial_3d = true);

[[nodiscard]] StereoBuffer synthesize_zoe_native_speech(
    std::string_view text,
    float pitch_offset_hz,
    float rate_offset_pct,
    float volume_offset_pct,
    bool spatial_3d,
    const std::function<bool()>& should_cancel);

[[nodiscard]] StereoBuffer synthesize_zoe_song_theme(
    std::string_view song = "zoe",
    bool spatial_3d = true);

}  // namespace lume
