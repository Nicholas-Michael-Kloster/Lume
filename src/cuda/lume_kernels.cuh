#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#if defined(__CUDACC__)
#define LUME_HD __host__ __device__
#else
#define LUME_HD inline
#endif

namespace lume::kernels {

inline constexpr size_t kSpectrumBins = 64;
inline constexpr size_t kSpectrumWindow = 1024;
inline constexpr float kPiF = 3.14159265358979323846f;

struct ReflectionTap {
    int delay_samples;
    float gain_l;
    float gain_r;
};

LUME_HD float clamp_f(float x, float lo, float hi) noexcept {
    if (!(x == x)) return lo;
    return x < lo ? lo : (x > hi ? hi : x);
}

// Unified __host__ __device__ per-frame Woodworth 3D binaural fractional ITD + 5-tap early reflections
LUME_HD void woodworth_binaural_frame(
    const float* near_ch,
    const float* far_ch,
    const float* pinna_ch,
    size_t num_frames,
    size_t idx,
    float itd_samples,
    bool right_ear_closer,
    float wet,
    const ReflectionTap taps[5],
    float& out_l,
    float& out_r) noexcept {
    float near_s = near_ch[idx];

    float delayed_pos = static_cast<float>(idx) - itd_samples;
    float far_s = 0.0f;
    if (delayed_pos >= 0.0f) {
        size_t i0 = static_cast<size_t>(delayed_pos);
        float frac = delayed_pos - static_cast<float>(i0);
        float s0 = (i0 < num_frames) ? far_ch[i0] : 0.0f;
        float s1 = (i0 + 1 < num_frames) ? far_ch[i0 + 1] : 0.0f;
        far_s = (1.0f - frac) * s0 + frac * s1;
    }

    float dry_l = right_ear_closer ? far_s : near_s;
    float dry_r = right_ear_closer ? near_s : far_s;

    if (wet <= 0.001f) {
        out_l = dry_l;
        out_r = dry_r;
        return;
    }

    float refl_l = 0.0f;
    float refl_r = 0.0f;
    for (int t = 0; t < 5; ++t) {
        int d = taps[t].delay_samples;
        if (d > 0 && idx >= static_cast<size_t>(d)) {
            float ps = pinna_ch[idx - static_cast<size_t>(d)];
            refl_l += taps[t].gain_l * ps;
            refl_r += taps[t].gain_r * ps;
        }
    }

    float dry_mix = 1.0f - 0.18f * wet;
    out_l = dry_l * dry_mix + refl_l * (0.55f * wet);
    out_r = dry_r * dry_mix + refl_r * (0.55f * wet);
}

// Unified __host__ __device__ Hann-windowed logarithmic DFT bin power (60 Hz .. 13.5 kHz)
// Executed across 64 parallel GPU blocks (or 64 SIMD CPU tasks) for the live 60 FPS EQ spectrum view.
LUME_HD float compute_log_spectrum_bin_db(
    const float* windowed_mono,
    size_t window_len,
    float sample_rate,
    size_t bin_idx) noexcept {
    float frac = static_cast<float>(bin_idx) / static_cast<float>(kSpectrumBins - 1);
    // Logarithmic frequency spacing from 60 Hz to 13,500 Hz matching human auditory & 5-band EQ scale
    float freq_hz = 60.0f * std::pow(225.0f, frac);
    float omega = 2.0f * kPiF * freq_hz / sample_rate;
    float coeff = 2.0f * std::cos(omega);

    // Goertzel second-order recursion (O(N) multiply-adds, exact single-frequency DFT energy)
    float s_prev = 0.0f;
    float s_prev2 = 0.0f;
    for (size_t n = 0; n < window_len; ++n) {
        float s = windowed_mono[n] + coeff * s_prev - s_prev2;
        s_prev2 = s_prev;
        s_prev = s;
    }
    float power = s_prev2 * s_prev2 + s_prev * s_prev - coeff * s_prev * s_prev2;
    float norm_mag = std::sqrt(power > 0.0f ? power : 0.0f) / (0.25f * static_cast<float>(window_len));
    float db = 20.0f * std::log10(norm_mag + 1e-5f);
    return clamp_f(db, -60.0f, 6.0f);
}

// Unified __host__ __device__ Zoe Native harmonic shimmer & soft formant fusion step
LUME_HD float zoe_shimmer_fuse_sample(
    float dry_x,
    float tract_reson,
    float voiced_gate,
    size_t sample_idx,
    float sample_rate) noexcept {
    float t = static_cast<float>(sample_idx) / sample_rate;
    float shimmer = 1.0f + 0.030f * voiced_gate * std::sin(2.0f * kPiF * 5.3f * t);
    return (dry_x * 0.88f + tract_reson * 0.18f * voiced_gate) * shimmer;
}

}  // namespace lume::kernels
