#include "lume/dsp.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace lume {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct EffectMapping {
    std::string_view key;
    EffectId id;
};

constexpr std::array<EffectMapping, 11> kEffectMappings{{
    {"flat", EffectId::Flat},
    {"zoe_3d_master", EffectId::Zoe3dMaster},
    {"zoe_velvet", EffectId::ZoeVelvet},
    {"podcast_pro", EffectId::PodcastPro},
    {"fireside", EffectId::Fireside},
    {"cathedral", EffectId::Cathedral},
    {"vintage_radio", EffectId::VintageRadio},
    {"cyber_holo", EffectId::CyberHolo},
    {"whisper_asmr", EffectId::WhisperAsmr},
    {"vinyl_lofi", EffectId::VinylLofi},
    {"stage_chorus", EffectId::StageChorus},
}};

struct OnePole {
    double b0 = 1.0, a1 = 0.0;
    double z = 0.0;
    void set_lowpass(double fc, double sr) noexcept {
        double x = std::exp(-2.0 * kPi * std::clamp(fc, 5.0, 0.45 * sr) / sr);
        b0 = 1.0 - x;
        a1 = -x;
    }
    double step(double x) noexcept {
        double y = b0 * x - a1 * z;
        z = y;
        return y;
    }
};

struct MonoBiquad {
    BiquadCoeffs c{};
    double z1 = 0.0, z2 = 0.0;
    double step(double x) noexcept {
        double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
};

struct Resonator2Pole {
    double b0 = 1.0, a1 = 0.0, a2 = 0.0;
    double y1 = 0.0, y2 = 0.0;
    void configure(double freq_hz, double bw_hz, double sr) noexcept {
        double f = std::clamp(freq_hz, 80.0, 0.44 * sr);
        double bw = std::clamp(bw_hz, 36.0, 3200.0);
        double r = std::clamp(std::exp(-kPi * bw / sr), 0.05, 0.997);
        double theta = 2.0 * kPi * f / sr;
        a1 = -2.0 * r * std::cos(theta);
        a2 = r * r;
        b0 = std::max(1e-5, 1.0 + a1 + a2);
    }
    double step(double x) noexcept {
        double y = b0 * x - a1 * y1 - a2 * y2;
        y2 = y1;
        y1 = y;
        return y;
    }
};

uint64_t xorshift64(uint64_t& state) noexcept {
    uint64_t x = state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    state = x;
    return x * 2685821657736338717ULL;
}

double rng_white(uint64_t& state) noexcept {
    auto u = [&]() {
        return static_cast<double>(xorshift64(state) >> 11) * (1.0 / 9007199254740992.0);
    };
    return (u() + u() + u() - 1.5) * 2.0;
}

void write_u16_le(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void write_u32_le(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

uint16_t read_u16_le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

struct PhonemeAcoustic {
    double f1, f2, f3, f4, f5;
    double bw1, bw2, bw3;
    double dur_sec;
    bool voiced;
    double noise_gain;
    double noise_hz;
    double nasal;
};

PhonemeAcoustic char_to_phoneme(char ch, char next_ch) noexcept {
    char c = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    char n = static_cast<char>(std::tolower(static_cast<unsigned char>(next_ch)));

    if (c == 't' && n == 'h') return {450, 1750, 2650, 3700, 4600, 90, 130, 180, 0.055, false, 0.16, 4200, 0.0};
    if (c == 's' && n == 'h') return {480, 1850, 2700, 3700, 4600, 90, 130, 180, 0.075, false, 0.28, 2800, 0.0};
    if (c == 'c' && n == 'h') return {480, 1850, 2700, 3700, 4600, 90, 130, 180, 0.070, false, 0.30, 3100, 0.0};

    switch (c) {
        case 'a': return {820, 1480, 2820, 3900, 4750, 75, 105, 150, 0.095, true, 0.0, 0, 0.0};
        case 'e': return {560, 2150, 2920, 3950, 4800, 70, 100, 145, 0.088, true, 0.0, 0, 0.0};
        case 'i': return {340, 2580, 3180, 4050, 4850, 65, 95, 140, 0.088, true, 0.0, 0, 0.0};
        case 'o': return {520, 980, 2740, 3820, 4700, 72, 100, 150, 0.095, true, 0.0, 0, 0.0};
        case 'u': return {370, 950, 2680, 3800, 4680, 68, 95, 145, 0.090, true, 0.0, 0, 0.0};
        case 'y': return {350, 2480, 3100, 4000, 4800, 68, 98, 145, 0.075, true, 0.0, 0, 0.0};
        case 'w': return {360, 780, 2620, 3750, 4650, 70, 95, 145, 0.068, true, 0.0, 0, 0.0};
        case 'r': return {490, 1420, 1820, 3650, 4600, 75, 110, 140, 0.068, true, 0.0, 0, 0.0};
        case 'l': return {430, 1620, 2850, 3850, 4700, 72, 105, 150, 0.068, true, 0.0, 0, 0.0};
        case 'm': return {310, 1150, 2580, 3750, 4650, 85, 130, 180, 0.070, true, 0.0, 0, 0.72};
        case 'n': return {320, 1680, 2720, 3800, 4680, 85, 130, 180, 0.066, true, 0.0, 0, 0.68};
        case 's': case 'z':
            return {420, 1780, 2780, 3850, 4750, 90, 130, 180, 0.072, c == 'z', 0.26, 5400, 0.0};
        case 'f': case 'v':
            return {440, 1520, 2680, 3800, 4700, 90, 130, 180, 0.062, c == 'v', 0.16, 3900, 0.0};
        case 'h':
            return {580, 1680, 2780, 3850, 4720, 110, 140, 190, 0.055, false, 0.15, 2200, 0.0};
        case 'p': case 'b':
            return {380, 1200, 2620, 3780, 4680, 85, 120, 170, 0.054, c == 'b', 0.14, 1400, 0.0};
        case 't': case 'd':
            return {390, 1750, 2780, 3860, 4720, 85, 120, 170, 0.052, c == 'd', 0.18, 3800, 0.0};
        case 'k': case 'g': case 'c': case 'q':
            return {410, 1580, 2550, 3800, 4700, 85, 120, 170, 0.055, c == 'g', 0.17, 2300, 0.0};
        case 'j':
            return {390, 2050, 2850, 3900, 4750, 85, 120, 170, 0.065, true, 0.20, 2900, 0.0};
        case 'x':
            return {410, 1720, 2750, 3850, 4750, 90, 130, 180, 0.075, false, 0.25, 4800, 0.0};
        case '.': case '!': case '?':
            return {550, 1500, 2750, 3850, 4700, 90, 120, 170, 0.180, false, 0.0, 0, 0.0};
        case ',': case ';': case ':':
            return {550, 1500, 2750, 3850, 4700, 90, 120, 170, 0.105, false, 0.0, 0, 0.0};
        default:
            return {550, 1500, 2750, 3850, 4700, 90, 120, 170, 0.042, false, 0.0, 0, 0.0};
    }
}

bool apply_schroeder_tail(
    std::vector<float>& left,
    std::vector<float>& right,
    int sr,
    float wet,
    const std::function<bool()>& should_cancel) {
    if (wet <= 0.001f || left.empty()) return true;
    const size_t n = left.size();
    const std::array<int, 4> delays_l{
        std::max(64, sr * 1313 / 44100),
        std::max(64, sr * 1487 / 44100),
        std::max(64, sr * 1699 / 44100),
        std::max(64, sr * 1879 / 44100),
    };
    const std::array<float, 4> gains{0.75f, 0.72f, 0.70f, 0.67f};

    auto run_channel = [&](std::vector<float>& ch, int offset) -> bool {
        std::vector<float> acc(n, 0.0f);
        for (size_t c = 0; c < 4; ++c) {
            size_t d = static_cast<size_t>(delays_l[c] + offset);
            std::vector<float> comb(n, 0.0f);
            float g = gains[c];
            for (size_t i = 0; i < n; ++i) {
                if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
                    return false;
                }
                comb[i] = ch[i] + (i >= d ? g * comb[i - d] : 0.0f);
                acc[i] += 0.25f * comb[i];
            }
        }
        for (auto [ap_base, ap_g] : std::array<std::pair<int, float>, 2>{{{225, 0.60f}, {341, 0.56f}}}) {
            size_t d = static_cast<size_t>(std::max(16, sr * ap_base / 44100));
            std::vector<float> y(n, 0.0f);
            for (size_t i = 0; i < n; ++i) {
                if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
                    return false;
                }
                float x_d = (i >= d) ? acc[i - d] : 0.0f;
                float y_d = (i >= d) ? y[i - d] : 0.0f;
                y[i] = -ap_g * acc[i] + x_d + ap_g * y_d;
            }
            acc.swap(y);
        }
        float mix = 0.45f * wet;
        for (size_t i = 0; i < n; ++i) {
            if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
                return false;
            }
            ch[i] += acc[i] * mix;
        }
        return true;
    };

    if (!run_channel(left, 0)) return false;
    if (!run_channel(right, 29)) return false;
    return true;
}

}  // namespace

EffectId effect_id_from_key(std::string_view key) noexcept {
    for (const auto& m : kEffectMappings) {
        if (m.key == key) return m.id;
    }
    return EffectId::Flat;
}

std::string_view effect_key_from_id(EffectId id) noexcept {
    for (const auto& m : kEffectMappings) {
        if (m.id == id) return m.key;
    }
    return "flat";
}

BiquadCoeffs make_peaking_eq(double freq_hz, double q, double gain_db, double sr) {
    double f = std::clamp(freq_hz, 20.0, 0.46 * sr);
    double clean_q = std::clamp(q, 0.15, 18.0);
    double db = clamp_finite(gain_db, -18.0, 18.0, 0.0);
    if (std::fabs(db) < 0.01) {
        return BiquadCoeffs{};
    }
    double A = std::pow(10.0, db / 40.0);
    double w0 = 2.0 * kPi * f / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * clean_q);

    double b0 = 1.0 + alpha * A;
    double b1 = -2.0 * cw;
    double b2 = 1.0 - alpha * A;
    double a0 = 1.0 + alpha / A;
    double a1 = -2.0 * cw;
    double a2 = 1.0 - alpha / A;
    return BiquadCoeffs{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

BiquadCoeffs make_lowpass(double freq_hz, double q, double sr) {
    double f = std::clamp(freq_hz, 40.0, 0.46 * sr);
    double clean_q = std::clamp(q, 0.2, 12.0);
    double w0 = 2.0 * kPi * f / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * clean_q);
    double a0 = 1.0 + alpha;
    double b1 = 1.0 - cw;
    double b0 = 0.5 * b1;
    return BiquadCoeffs{b0 / a0, b1 / a0, b0 / a0, (-2.0 * cw) / a0, (1.0 - alpha) / a0};
}

BiquadCoeffs make_highpass(double freq_hz, double q, double sr) {
    double f = std::clamp(freq_hz, 15.0, 0.46 * sr);
    double clean_q = std::clamp(q, 0.2, 12.0);
    double w0 = 2.0 * kPi * f / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * clean_q);
    double a0 = 1.0 + alpha;
    double b0 = 0.5 * (1.0 + cw);
    double b1 = -(1.0 + cw);
    return BiquadCoeffs{b0 / a0, b1 / a0, b0 / a0, (-2.0 * cw) / a0, (1.0 - alpha) / a0};
}

BiquadCoeffs make_notch(double freq_hz, double q, double sr) {
    double f = std::clamp(freq_hz, 40.0, 0.46 * sr);
    double clean_q = std::clamp(q, 0.3, 20.0);
    double w0 = 2.0 * kPi * f / sr;
    double cw = std::cos(w0);
    double sw = std::sin(w0);
    double alpha = sw / (2.0 * clean_q);
    double a0 = 1.0 + alpha;
    return BiquadCoeffs{1.0 / a0, (-2.0 * cw) / a0, 1.0 / a0, (-2.0 * cw) / a0, (1.0 - alpha) / a0};
}

RealtimeStudioDsp::RealtimeStudioDsp(int sample_rate) : sr_(std::max(8000, sample_rate)) {
    for (auto& a : target_eq_db_) a.store(0.0f, std::memory_order_relaxed);
    for (auto& b : live_spectrum_db_) b.store(-60.0f, std::memory_order_relaxed);

    size_t max_echo = static_cast<size_t>(sr_ / 4);  // 250 ms pre-allocated
    echo_buf_l_.assign(max_echo, 0.0f);
    echo_buf_r_.assign(max_echo, 0.0f);

    const std::array<int, 4> comb_base{1313, 1487, 1699, 1879};
    for (size_t i = 0; i < 4; ++i) {
        size_t len_l = static_cast<size_t>(std::max(64, sr_ * comb_base[i] / 44100));
        comb_l_[i].assign(len_l, 0.0f);
        comb_r_[i].assign(len_l + 29, 0.0f);
    }
    const std::array<int, 2> ap_base{225, 341};
    for (size_t i = 0; i < 2; ++i) {
        size_t len = static_cast<size_t>(std::max(16, sr_ * ap_base[i] / 44100));
        ap_l_[i].assign(len, 0.0f);
        ap_r_[i].assign(len, 0.0f);
    }
    size_t max_mod = static_cast<size_t>(std::max(256, sr_ / 20));  // 50 ms
    mod_buf_l_.assign(max_mod, 0.0f);
    mod_buf_r_.assign(max_mod, 0.0f);

    reset();
}

void RealtimeStudioDsp::reset() {
    for (auto& f : eq_filters_) f.reset();
    fx_hp_.reset();
    fx_lp_.reset();
    comp_env_ = 0.0;
    std::fill(echo_buf_l_.begin(), echo_buf_l_.end(), 0.0f);
    std::fill(echo_buf_r_.begin(), echo_buf_r_.end(), 0.0f);
    echo_write_ = 0;
    for (size_t i = 0; i < 4; ++i) {
        std::fill(comb_l_[i].begin(), comb_l_[i].end(), 0.0f);
        std::fill(comb_r_[i].begin(), comb_r_[i].end(), 0.0f);
        comb_idx_[i] = 0;
    }
    for (size_t i = 0; i < 2; ++i) {
        std::fill(ap_l_[i].begin(), ap_l_[i].end(), 0.0f);
        std::fill(ap_r_[i].begin(), ap_r_[i].end(), 0.0f);
        ap_idx_[i] = 0;
    }
    std::fill(mod_buf_l_.begin(), mod_buf_l_.end(), 0.0f);
    std::fill(mod_buf_r_.begin(), mod_buf_r_.end(), 0.0f);
    mod_write_ = 0;
    lfo_phase_ = 0.0;
    spec_ring_.fill(0.0f);
    update_smoothed_eq_coeffs();
    configure_effect_filters(effect());
}

void RealtimeStudioDsp::set_eq(const EqGains& gains_db) noexcept {
    EqGains clean = normalize_eq(gains_db);
    for (size_t i = 0; i < kNumEqBands; ++i) {
        target_eq_db_[i].store(static_cast<float>(clean[i]), std::memory_order_release);
    }
}

EqGains RealtimeStudioDsp::get_eq() const noexcept {
    EqGains out{};
    for (size_t i = 0; i < kNumEqBands; ++i) {
        out[i] = static_cast<double>(target_eq_db_[i].load(std::memory_order_acquire));
    }
    return out;
}

std::array<float, kernels::kSpectrumBins> RealtimeStudioDsp::current_spectrum_db() const noexcept {
    std::array<float, kernels::kSpectrumBins> out{};
    for (size_t i = 0; i < kernels::kSpectrumBins; ++i) {
        out[i] = live_spectrum_db_[i].load(std::memory_order_relaxed);
    }
    return out;
}

void RealtimeStudioDsp::update_smoothed_eq_coeffs() noexcept {
    const auto& bands = canonical_eq_bands();
    for (size_t i = 0; i < kNumEqBands; ++i) {
        double target = static_cast<double>(target_eq_db_[i].load(std::memory_order_acquire));
        double diff = target - smoothed_eq_db_[i];
        if (std::fabs(diff) > 1e-4) {
            smoothed_eq_db_[i] += 0.35 * diff;
            if (std::fabs(target - smoothed_eq_db_[i]) < 1e-3) {
                smoothed_eq_db_[i] = target;
            }
            eq_filters_[i].c = make_peaking_eq(bands[i].freq_hz, bands[i].q, smoothed_eq_db_[i], sr_);
        }
    }
}

void RealtimeStudioDsp::configure_effect_filters(EffectId id) noexcept {
    active_effect_ = id;
    fx_hp_.reset();
    fx_lp_.reset();
    fx_hp_.c = BiquadCoeffs{};
    fx_lp_.c = BiquadCoeffs{};
    switch (id) {
        case EffectId::Flat:
            break;
        case EffectId::Zoe3dMaster:
            fx_hp_.c = make_highpass(65.0, 0.707, sr_);
            break;
        case EffectId::ZoeVelvet:
            fx_hp_.c = make_highpass(70.0, 0.707, sr_);
            break;
        case EffectId::PodcastPro:
            fx_hp_.c = make_highpass(85.0, 0.75, sr_);
            break;
        case EffectId::Fireside:
            fx_hp_.c = make_highpass(65.0, 0.707, sr_);
            fx_lp_.c = make_lowpass(7500.0, 0.707, sr_);
            break;
        case EffectId::Cathedral:
            fx_hp_.c = make_highpass(80.0, 0.707, sr_);
            break;
        case EffectId::VintageRadio:
            fx_hp_.c = make_highpass(320.0, 0.85, sr_);
            fx_lp_.c = make_lowpass(3400.0, 0.85, sr_);
            break;
        case EffectId::CyberHolo:
            fx_hp_.c = make_highpass(120.0, 0.707, sr_);
            break;
        case EffectId::WhisperAsmr:
            fx_hp_.c = make_highpass(60.0, 0.707, sr_);
            break;
        case EffectId::VinylLofi:
            fx_hp_.c = make_highpass(90.0, 0.707, sr_);
            fx_lp_.c = make_lowpass(5600.0, 0.707, sr_);
            break;
        case EffectId::StageChorus:
            fx_hp_.c = make_highpass(75.0, 0.707, sr_);
            break;
    }
}

void RealtimeStudioDsp::process_interleaved_stereo(float* interleaved_lr, size_t num_frames) noexcept {
    if (!interleaved_lr || num_frames == 0) return;

    const bool is_on = enabled_.load(std::memory_order_acquire);
    const EffectId wanted_fx = effect();
    if (wanted_fx != active_effect_) {
        configure_effect_filters(wanted_fx);
    }
    update_smoothed_eq_coeffs();

    const double vol_pct = static_cast<double>(target_vol_pct_.load(std::memory_order_acquire));
    const double target_gain = std::clamp(1.0 + vol_pct / 100.0, 0.15, 2.0);

    // Compressor parameters per effect preset (Will Pirkle Ch. 13 log-domain feed-forward)
    double thresh_db = 0.0;
    double ratio = 1.0;
    double makeup = 1.0;
    int echo_ms_1 = 0;
    float echo_g_1 = 0.0f;
    float limit_ceil = 0.95f;

    if (is_on) {
        switch (active_effect_) {
            case EffectId::Flat:
                break;
            case EffectId::Zoe3dMaster:
                thresh_db = -18.0; ratio = 1.8; makeup = 1.18; break;
            case EffectId::ZoeVelvet:
                thresh_db = -18.0; ratio = 2.2; makeup = 1.32; echo_ms_1 = 18; echo_g_1 = 0.08f; break;
            case EffectId::PodcastPro:
                thresh_db = -20.0; ratio = 3.2; makeup = 1.65; break;
            case EffectId::Fireside:
                thresh_db = -18.0; ratio = 2.0; makeup = 1.25; echo_ms_1 = 22; echo_g_1 = 0.10f; break;
            case EffectId::Cathedral:
                thresh_db = -18.0; ratio = 2.0; makeup = 1.28; echo_ms_1 = 45; echo_g_1 = 0.22f; break;
            case EffectId::VintageRadio:
                thresh_db = -22.0; ratio = 4.0; makeup = 1.85; limit_ceil = 0.92f; break;
            case EffectId::CyberHolo:
                thresh_db = -19.0; ratio = 2.2; makeup = 1.25; echo_ms_1 = 16; echo_g_1 = 0.14f; break;
            case EffectId::WhisperAsmr:
                thresh_db = -24.0; ratio = 3.5; makeup = 1.65; echo_ms_1 = 12; echo_g_1 = 0.06f; limit_ceil = 0.92f; break;
            case EffectId::VinylLofi:
                thresh_db = -19.0; ratio = 2.5; makeup = 1.35; echo_ms_1 = 14; echo_g_1 = 0.07f; break;
            case EffectId::StageChorus:
                thresh_db = -19.0; ratio = 2.0; makeup = 1.22; echo_ms_1 = 28; echo_g_1 = 0.14f; break;
        }
    }

    const double atk_c = std::exp(-1.0 / (0.014 * sr_));
    const double rel_c = std::exp(-1.0 / (0.135 * sr_));
    const double thresh_lin = (ratio > 1.05) ? std::pow(10.0, thresh_db / 20.0) : 1e9;
    const double inv_ratio_comp = (ratio > 1.05) ? (1.0 - 1.0 / ratio) : 0.0;
    const size_t echo_len = echo_buf_l_.size();
    const size_t echo_d1 = (echo_ms_1 > 0)
        ? std::min(echo_len - 1, static_cast<size_t>(sr_ * echo_ms_1 / 1000))
        : 0;
    const size_t mod_len = mod_buf_l_.size();
    const bool use_mod = (active_effect_ == EffectId::StageChorus || active_effect_ == EffectId::CyberHolo);
    const double mod_speed_hz = (active_effect_ == EffectId::CyberHolo) ? 0.70 : 0.45;
    const double mod_base_samples = ((active_effect_ == EffectId::CyberHolo) ? 2.5 : 4.0) * 0.001 * static_cast<double>(sr_);
    const double mod_depth_samples = ((active_effect_ == EffectId::CyberHolo) ? 1.4 : 1.6) * 0.001 * static_cast<double>(sr_);
    const double mod_step_rad = 2.0 * kPi * mod_speed_hz / static_cast<double>(sr_);
    const double mod_step_cos = use_mod ? std::cos(mod_step_rad) : 1.0;
    const double mod_step_sin = use_mod ? std::sin(mod_step_rad) : 0.0;
    double mod_cos = use_mod ? std::cos(2.0 * kPi * lfo_phase_) : 1.0;
    double mod_sin = use_mod ? std::sin(2.0 * kPi * lfo_phase_) : 0.0;

    float prev_l = 0.0f, prev_r = 0.0f;
    size_t sw = spec_write_.load(std::memory_order_relaxed);

    for (size_t i = 0; i < num_frames; ++i) {
        smoothed_gain_ += 0.002 * (target_gain - smoothed_gain_);
        float l = static_cast<float>(interleaved_lr[2 * i] * smoothed_gain_);
        float r = static_cast<float>(interleaved_lr[2 * i + 1] * smoothed_gain_);

        if (is_on) {
            // 1. 5-Band Parametric Biquad Equalizer
            for (auto& bq : eq_filters_) {
                bq.process_frame(l, r);
            }

            // 2. Effect highpass / lowpass tone sculpting
            if (active_effect_ != EffectId::Flat) {
                fx_hp_.process_frame(l, r);
                if (active_effect_ == EffectId::Fireside ||
                    active_effect_ == EffectId::VintageRadio ||
                    active_effect_ == EffectId::VinylLofi) {
                    fx_lp_.process_frame(l, r);
                }
            }

            // 3. Harmonic character (Podcast crystalizer / Vintage tube / Lofi warmth)
            if (active_effect_ == EffectId::PodcastPro) {
                float dl = l - prev_l;
                float dr = r - prev_r;
                prev_l = l;
                prev_r = r;
                l += 0.32f * dl;
                r += 0.32f * dr;
            } else if (active_effect_ == EffectId::VintageRadio) {
                l = std::tanh(1.55f * l);
                r = std::tanh(1.55f * r);
            } else if (active_effect_ == EffectId::VinylLofi) {
                l = 0.85f * std::tanh(1.25f * l);
                r = 0.85f * std::tanh(1.25f * r);
            }

            // 4. LFO Modulation (CyberHolo phaser / StageChorus stereo flanger) via quadrature phasor
            if (use_mod) {
                mod_buf_l_[mod_write_] = l;
                mod_buf_r_[mod_write_] = r;
                double next_cos = mod_cos * mod_step_cos - mod_sin * mod_step_sin;
                double next_sin = mod_sin * mod_step_cos + mod_cos * mod_step_sin;
                mod_cos = next_cos;
                mod_sin = next_sin;

                double d_l = mod_base_samples + mod_depth_samples * mod_sin;
                double d_r = mod_base_samples + mod_depth_samples * mod_cos;

                auto read_frac = [&](const std::vector<float>& buf, double delay_s) -> float {
                    double pos = static_cast<double>(mod_write_) - delay_s;
                    while (pos < 0.0) pos += static_cast<double>(mod_len);
                    size_t i0 = static_cast<size_t>(pos) % mod_len;
                    size_t i1 = (i0 + 1) % mod_len;
                    float frac = static_cast<float>(pos - std::floor(pos));
                    return (1.0f - frac) * buf[i0] + frac * buf[i1];
                };
                float ml = read_frac(mod_buf_l_, d_l);
                float mr = read_frac(mod_buf_r_, d_r);
                l = 0.74f * l + 0.34f * ml;
                r = 0.74f * r + 0.34f * mr;
                mod_write_ = (mod_write_ + 1) % mod_len;
            }

            // 5. Room Air / Multi-Tap Echo & Cathedral Schroeder Reverb
            if (echo_d1 > 0) {
                size_t r1 = (echo_write_ + echo_len - echo_d1) % echo_len;
                float el = echo_buf_l_[r1];
                float er = echo_buf_r_[r1];
                echo_buf_l_[echo_write_] = l + 0.25f * el;
                echo_buf_r_[echo_write_] = r + 0.25f * er;
                echo_write_ = (echo_write_ + 1) % echo_len;
                l += echo_g_1 * el;
                r += echo_g_1 * er;
            }

            if (active_effect_ == EffectId::Cathedral) {
                const std::array<float, 4> cg{0.76f, 0.73f, 0.71f, 0.68f};
                float rev_l = 0.0f, rev_r = 0.0f;
                for (size_t c = 0; c < 4; ++c) {
                    float yl = comb_l_[c][comb_idx_[c]];
                    comb_l_[c][comb_idx_[c]] = l + cg[c] * yl;
                    rev_l += 0.25f * yl;

                    size_t idx_r = comb_idx_[c] % comb_r_[c].size();
                    float yr = comb_r_[c][idx_r];
                    comb_r_[c][idx_r] = r + cg[c] * yr;
                    rev_r += 0.25f * yr;

                    comb_idx_[c] = (comb_idx_[c] + 1) % comb_l_[c].size();
                }
                const std::array<float, 2> ag{0.60f, 0.56f};
                for (size_t a = 0; a < 2; ++a) {
                    float buf_l = ap_l_[a][ap_idx_[a]];
                    float out_l = -ag[a] * rev_l + buf_l;
                    ap_l_[a][ap_idx_[a]] = rev_l + ag[a] * out_l;
                    rev_l = out_l;

                    float buf_r = ap_r_[a][ap_idx_[a]];
                    float out_r = -ag[a] * rev_r + buf_r;
                    ap_r_[a][ap_idx_[a]] = rev_r + ag[a] * out_r;
                    rev_r = out_r;

                    ap_idx_[a] = (ap_idx_[a] + 1) % ap_l_[a].size();
                }
                l = 0.82f * l + 0.26f * rev_l;
                r = 0.82f * r + 0.26f * rev_r;
            }

            // 6. Log-Domain Feed-Forward Soft-Knee Compressor (skip log10/pow below threshold)
            if (ratio > 1.05) {
                double peak_in = std::max(std::fabs(static_cast<double>(l)), std::fabs(static_cast<double>(r)));
                if (peak_in > comp_env_) {
                    comp_env_ = atk_c * comp_env_ + (1.0 - atk_c) * peak_in;
                } else {
                    comp_env_ = rel_c * comp_env_ + (1.0 - rel_c) * peak_in;
                }
                double lin_gain = makeup;
                if (comp_env_ > thresh_lin) {
                    double env_db = 20.0 * std::log10(comp_env_ + 1e-7);
                    double gr_db = (thresh_db - env_db) * inv_ratio_comp;
                    lin_gain = std::pow(10.0, gr_db / 20.0) * makeup;
                }
                l = static_cast<float>(l * lin_gain);
                r = static_cast<float>(r * lin_gain);
            }

            // 7. Transparent Soft-Clip Brickwall Peak Limiter
            auto soft_limit = [limit_ceil](float s) noexcept -> float {
                if (!std::isfinite(s)) return 0.0f;
                float knee = limit_ceil * 0.88f;
                float a = std::fabs(s);
                if (a <= knee) return s;
                float span = std::max(0.02f, limit_ceil - knee);
                float compressed = knee + span * std::tanh((a - knee) / span);
                return std::copysign(std::min(limit_ceil, compressed), s);
            };
            l = soft_limit(l);
            r = soft_limit(r);
        } else {
            l = std::clamp(std::isfinite(l) ? l : 0.0f, -0.98f, 0.98f);
            r = std::clamp(std::isfinite(r) ? r : 0.0f, -0.98f, 0.98f);
        }

        interleaved_lr[2 * i] = l;
        interleaved_lr[2 * i + 1] = r;

        spec_ring_[sw] = 0.5f * (l + r);
        sw = (sw + 1) % kernels::kSpectrumWindow;
    }

    if (is_on && use_mod) {
        lfo_phase_ = std::fmod(lfo_phase_ + static_cast<double>(num_frames) * mod_speed_hz / static_cast<double>(sr_), 1.0);
    }

    spec_write_.store(sw, std::memory_order_release);
    frames_since_spec_ += num_frames;
    if (frames_since_spec_ >= 735) {  // ~60 Hz update @ 44.1 kHz
        frames_since_spec_ = 0;
        std::array<float, kernels::kSpectrumWindow> linear_win{};
        for (size_t i = 0; i < kernels::kSpectrumWindow; ++i) {
            linear_win[i] = spec_ring_[(sw + i) % kernels::kSpectrumWindow];
        }
        std::array<float, kernels::kSpectrumBins> fresh_bins{};
        accelerate_spectrum_64bins(linear_win.data(), kernels::kSpectrumWindow, static_cast<float>(sr_), fresh_bins);
        for (size_t b = 0; b < kernels::kSpectrumBins; ++b) {
            float prev = live_spectrum_db_[b].load(std::memory_order_relaxed);
            float smoothed = (fresh_bins[b] > prev)
                ? (0.45f * prev + 0.55f * fresh_bins[b])
                : (0.78f * prev + 0.22f * fresh_bins[b]);
            live_spectrum_db_[b].store(smoothed, std::memory_order_relaxed);
        }
    }
}

std::vector<uint8_t> encode_wav_pcm16(const StereoBuffer& buf) {
    const int sr = std::max(8000, buf.sample_rate);
    const size_t num_samples = buf.samples.size() & ~static_cast<size_t>(1);
    const uint32_t data_bytes = static_cast<uint32_t>(num_samples * sizeof(int16_t));

    float peak = 0.0f;
    for (size_t i = 0; i < num_samples; ++i) {
        float a = std::fabs(buf.samples[i]);
        if (std::isfinite(a) && a > peak) peak = a;
    }
    float norm = (peak > 0.96f) ? (0.95f / peak) : 1.0f;

    std::vector<uint8_t> out;
    out.reserve(44 + data_bytes);
    out.insert(out.end(), {'R', 'I', 'F', 'F'});
    write_u32_le(out, 36 + data_bytes);
    out.insert(out.end(), {'W', 'A', 'V', 'E'});
    out.insert(out.end(), {'f', 'm', 't', ' '});
    write_u32_le(out, 16);
    write_u16_le(out, 1);  // PCM
    write_u16_le(out, 2);  // Stereo
    write_u32_le(out, static_cast<uint32_t>(sr));
    write_u32_le(out, static_cast<uint32_t>(sr * 4));
    write_u16_le(out, 4);
    write_u16_le(out, 16);
    out.insert(out.end(), {'d', 'a', 't', 'a'});
    write_u32_le(out, data_bytes);

    for (size_t i = 0; i < num_samples; ++i) {
        float v = std::isfinite(buf.samples[i]) ? (buf.samples[i] * norm) : 0.0f;
        int32_t iv = static_cast<int32_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
        auto s16 = static_cast<uint16_t>(static_cast<int16_t>(std::clamp(iv, -32768, 32767)));
        write_u16_le(out, s16);
    }
    return out;
}

bool decode_wav_bytes(const uint8_t* data, size_t len, StereoBuffer& out) {
    if (!data || len < 44) return false;
    if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) {
        return false;
    }

    uint16_t audio_fmt = 0;
    uint16_t channels = 0;
    uint32_t sr = 0;
    uint16_t bits = 0;
    const uint8_t* pcm_ptr = nullptr;
    uint32_t pcm_bytes = 0;

    size_t pos = 12;
    while (pos + 8 <= len) {
        uint32_t chunk_sz = read_u32_le(data + pos + 4);
        size_t body = pos + 8;
        if (body > len) break;
        size_t avail = std::min<size_t>(chunk_sz, len - body);

        if (std::memcmp(data + pos, "fmt ", 4) == 0 && avail >= 16) {
            audio_fmt = read_u16_le(data + body);
            channels = read_u16_le(data + body + 2);
            sr = read_u32_le(data + body + 4);
            bits = read_u16_le(data + body + 14);
        } else if (std::memcmp(data + pos, "data", 4) == 0) {
            pcm_ptr = data + body;
            pcm_bytes = static_cast<uint32_t>(avail);
            break;
        }
        pos = body + chunk_sz + (chunk_sz & 1U);
    }

    if (!pcm_ptr || channels == 0 || channels > 8 || sr == 0) return false;
    if (!((audio_fmt == 1 && (bits == 16 || bits == 24 || bits == 32)) || (audio_fmt == 3 && bits == 32))) {
        return false;
    }

    size_t bytes_per_sample = bits / 8;
    size_t frame_stride = bytes_per_sample * channels;
    size_t frames = pcm_bytes / frame_stride;

    out.sample_rate = static_cast<int>(sr);
    out.samples.resize(frames * 2);

    auto decode_one = [&](const uint8_t* p) noexcept -> float {
        if (audio_fmt == 3 && bits == 32) {
            float fv = 0.0f;
            std::memcpy(&fv, p, sizeof(float));
            return std::isfinite(fv) ? std::clamp(fv, -1.5f, 1.5f) : 0.0f;
        }
        if (bits == 16) {
            int16_t sv = static_cast<int16_t>(read_u16_le(p));
            return static_cast<float>(sv) / 32768.0f;
        }
        if (bits == 24) {
            int32_t v = static_cast<int32_t>(p[0]) |
                        (static_cast<int32_t>(p[1]) << 8) |
                        (static_cast<int32_t>(static_cast<int8_t>(p[2])) << 16);
            return static_cast<float>(v) / 8388608.0f;
        }
        int32_t iv = static_cast<int32_t>(read_u32_le(p));
        return static_cast<float>(static_cast<double>(iv) / 2147483648.0);
    };

    for (size_t f = 0; f < frames; ++f) {
        const uint8_t* base = pcm_ptr + f * frame_stride;
        float l = decode_one(base);
        float r = (channels >= 2) ? decode_one(base + bytes_per_sample) : l;
        out.samples[2 * f] = l;
        out.samples[2 * f + 1] = r;
    }
    return true;
}

StereoBuffer resample_stereo_linear(const StereoBuffer& in, int target_sr) {
    if (in.empty() || in.sample_rate <= 0 || target_sr <= 0 || in.sample_rate == target_sr) {
        return in;
    }
    const size_t in_frames = in.frames();
    const double ratio = static_cast<double>(in.sample_rate) / static_cast<double>(target_sr);
    const size_t out_frames = std::max<size_t>(1, static_cast<size_t>(std::llround(in_frames / ratio)));

    StereoBuffer out;
    out.sample_rate = target_sr;
    out.samples.resize(out_frames * 2);

    for (size_t i = 0; i < out_frames; ++i) {
        double src = static_cast<double>(i) * ratio;
        size_t i0 = std::min(in_frames - 1, static_cast<size_t>(src));
        size_t i1 = std::min(in_frames - 1, i0 + 1);
        float frac = static_cast<float>(src - static_cast<double>(i0));
        out.samples[2 * i] = (1.0f - frac) * in.samples[2 * i0] + frac * in.samples[2 * i1];
        out.samples[2 * i + 1] = (1.0f - frac) * in.samples[2 * i0 + 1] + frac * in.samples[2 * i1 + 1];
    }
    return out;
}

StereoBuffer spatialize_binaural_3d(
    const std::vector<float>& mono,
    int sample_rate,
    float azimuth_deg,
    float elevation_deg,
    float wet,
    bool spatial_3d) {
    return spatialize_binaural_3d(
        mono, sample_rate, azimuth_deg, elevation_deg, wet, spatial_3d, {});
}

StereoBuffer spatialize_binaural_3d(
    const std::vector<float>& mono,
    int sample_rate,
    float azimuth_deg,
    float elevation_deg,
    float wet,
    bool spatial_3d,
    const std::function<bool()>& should_cancel) {
    StereoBuffer out;
    out.sample_rate = std::max(8000, sample_rate);
    const size_t n = mono.size();
    if (n == 0 || (should_cancel && should_cancel())) return out;
    out.samples.resize(n * 2);

    if (!spatial_3d) {
        for (size_t i = 0; i < n; ++i) {
            if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
                out.samples.clear();
                return out;
            }
            out.samples[2 * i] = mono[i];
            out.samples[2 * i + 1] = mono[i];
        }
        return out;
    }

    const double az = std::clamp(static_cast<double>(azimuth_deg), -85.0, 85.0);
    const double el = std::clamp(static_cast<double>(elevation_deg), -35.0, 65.0);
    const double theta = az * kPi / 180.0;
    const double itd_sec = (0.0875 / 343.0) * (std::fabs(theta) + std::sin(std::fabs(theta)));
    const float itd_samples = static_cast<float>(itd_sec * out.sample_rate);

    const double notch_hz = std::clamp(
        7600.0 + 2200.0 * std::sin(el * kPi / 180.0),
        5500.0,
        std::min(11000.0, 0.44 * out.sample_rate));

    MonoBiquad pinna_bq;
    pinna_bq.c = make_notch(notch_hz, 4.5, out.sample_rate);

    const double shadow_mix = std::fabs(std::sin(theta));
    const double shadow_fc = std::clamp(4800.0 - 2400.0 * shadow_mix, 1800.0, 6000.0);
    OnePole shadow_lp;
    shadow_lp.set_lowpass(shadow_fc, out.sample_rate);

    const float far_gain = static_cast<float>(std::pow(10.0, -2.6 * shadow_mix / 20.0));
    const float near_gain = static_cast<float>(std::pow(10.0, 0.8 * shadow_mix / 20.0));

    std::vector<float> pinna(n);
    std::vector<float> near_ch(n);
    std::vector<float> far_ch(n);
    for (size_t i = 0; i < n; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            out.samples.clear();
            return out;
        }
        double p = pinna_bq.step(static_cast<double>(mono[i]));
        double lp = shadow_lp.step(p);
        pinna[i] = static_cast<float>(p);
        near_ch[i] = static_cast<float>(p) * near_gain;
        far_ch[i] = static_cast<float>((1.0 - shadow_mix) * p + shadow_mix * lp) * far_gain;
    }

    if (should_cancel && should_cancel()) {
        out.samples.clear();
        return out;
    }

    const kernels::ReflectionTap taps[5] = {
        {static_cast<int>(0.011 * out.sample_rate), 0.24f, 0.14f},
        {static_cast<int>(0.017 * out.sample_rate), 0.12f, 0.22f},
        {static_cast<int>(0.024 * out.sample_rate), 0.17f, 0.10f},
        {static_cast<int>(0.033 * out.sample_rate), 0.08f, 0.15f},
        {static_cast<int>(0.043 * out.sample_rate), 0.11f, 0.07f},
    };

    std::vector<float> left(n, 0.0f);
    std::vector<float> right(n, 0.0f);
    accelerate_woodworth_3d_reflections(
        near_ch.data(), far_ch.data(), pinna.data(), n,
        itd_samples, az >= 0.0, wet, taps, left.data(), right.data());

    if ((should_cancel && should_cancel()) ||
        !apply_schroeder_tail(left, right, out.sample_rate, wet, should_cancel)) {
        out.samples.clear();
        return out;
    }

    float peak = 1e-6f;
    for (size_t i = 0; i < n; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            out.samples.clear();
            return out;
        }
        peak = std::max(peak, std::max(std::fabs(left[i]), std::fabs(right[i])));
    }
    float scale = (peak > 0.90f) ? (0.90f / peak) : 1.0f;
    for (size_t i = 0; i < n; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            out.samples.clear();
            return out;
        }
        out.samples[2 * i] = left[i] * scale;
        out.samples[2 * i + 1] = right[i] * scale;
    }
    return out;
}

StereoBuffer fuse_with_zoe_native_3d_dsp(
    const std::vector<float>& mono_44k,
    int sample_rate,
    float volume_pct) {
    return fuse_with_zoe_native_3d_dsp(mono_44k, sample_rate, volume_pct, {});
}

StereoBuffer fuse_with_zoe_native_3d_dsp(
    const std::vector<float>& mono_44k,
    int sample_rate,
    float volume_pct,
    const std::function<bool()>& should_cancel) {
    if (should_cancel && should_cancel()) {
        return {};
    }
    const size_t n = mono_44k.size();
    if (n < 64) {
        StereoBuffer silence;
        silence.sample_rate = sample_rate;
        silence.samples.assign(128, 0.0f);
        return silence;
    }

    OnePole env_lp;
    env_lp.set_lowpass(18.0, sample_rate);
    std::vector<float> env(n);
    float max_env = 1e-6f;
    for (size_t i = 0; i < n; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            return {};
        }
        float e = static_cast<float>(std::max(0.0, env_lp.step(std::fabs(static_cast<double>(mono_44k[i])))));
        env[i] = e;
        if (e > max_env) max_env = e;
    }
    float ref_p95 = std::max(1e-5f, max_env * 0.72f);

    std::vector<float> voiced_gate(n);
    for (size_t i = 0; i < n; ++i) {
        float norm = env[i] / ref_p95;
        voiced_gate[i] = std::clamp((norm - 0.12f) / 0.35f, 0.0f, 1.0f);
    }

    MonoBiquad f1, f2, f3;
    f1.c = make_peaking_eq(520.0, 3.2, 4.5, sample_rate);
    f2.c = make_peaking_eq(1850.0, 4.2, 4.0, sample_rate);
    f3.c = make_peaking_eq(2850.0, 4.8, 3.6, sample_rate);

    std::vector<float> tract_reson(n);
    for (size_t i = 0; i < n; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            return {};
        }
        double x = static_cast<double>(mono_44k[i]);
        double warm_harm = std::tanh(1.65 * x) - x;
        double exc = x + 0.35 * warm_harm;
        double tr = 0.34 * (f1.step(exc) - exc) + 0.32 * (f2.step(exc) - exc) + 0.28 * (f3.step(exc) - exc);
        tract_reson[i] = static_cast<float>(tr);
    }

    if (should_cancel && should_cancel()) {
        return {};
    }

    std::vector<float> fused(n);
    accelerate_zoe_shimmer_fuse(
        mono_44k.data(), tract_reson.data(), voiced_gate.data(),
        n, static_cast<float>(sample_rate), fused.data());

    if (should_cancel && should_cancel()) {
        return {};
    }

    float peak = 1e-6f;
    for (float s : fused) peak = std::max(peak, std::fabs(s));
    float gain = std::clamp(1.0f + volume_pct / 100.0f, 0.25f, 1.75f) * (0.85f / peak);
    for (float& s : fused) s *= gain;

    return spatialize_binaural_3d(fused, sample_rate, 8.0f, 12.0f, 0.14f, true, should_cancel);
}

StereoBuffer synthesize_zoe_native_speech(
    std::string_view text,
    float pitch_offset_hz,
    float rate_offset_pct,
    float volume_offset_pct,
    bool spatial_3d) {
    return synthesize_zoe_native_speech(
        text, pitch_offset_hz, rate_offset_pct, volume_offset_pct, spatial_3d, {});
}

StereoBuffer synthesize_zoe_native_speech(
    std::string_view text,
    float pitch_offset_hz,
    float rate_offset_pct,
    float volume_offset_pct,
    bool spatial_3d,
    const std::function<bool()>& should_cancel) {
    const int sr = kStudioSampleRate;
    if (should_cancel && should_cancel()) {
        return {};
    }
    const double base_f0 = std::clamp(232.0 + static_cast<double>(pitch_offset_hz), 130.0, 380.0);
    const double rate_mul = std::clamp(1.0 + static_cast<double>(rate_offset_pct) / 100.0, 0.55, 1.95);
    const float vol_gain = std::clamp(1.0f + volume_offset_pct / 100.0f, 0.25f, 1.75f);

    std::vector<PhonemeAcoustic> seq;
    seq.reserve(text.size() + 4);
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        char nxt = (i + 1 < text.size()) ? text[i + 1] : '\0';
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (seq.empty() || seq.back().voiced || seq.back().noise_gain > 0.0) {
                seq.push_back({550, 1500, 2750, 3850, 4700, 90, 120, 170, 0.048 / rate_mul, false, 0.0, 0, 0.0});
            }
            continue;
        }
        PhonemeAcoustic ph = char_to_phoneme(c, nxt);
        ph.dur_sec /= rate_mul;
        seq.push_back(ph);
        char cl = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        char nl = static_cast<char>(std::tolower(static_cast<unsigned char>(nxt)));
        if ((cl == 't' && nl == 'h') || (cl == 's' && nl == 'h') || (cl == 'c' && nl == 'h')) {
            ++i;
        }
    }
    if (seq.empty()) {
        StereoBuffer empty;
        empty.sample_rate = sr;
        empty.samples.assign(256, 0.0f);
        return empty;
    }

    size_t total_samples = static_cast<size_t>(0.04 * sr);
    for (const auto& ph : seq) {
        total_samples += std::max<size_t>(32, static_cast<size_t>(ph.dur_sec * sr));
    }
    total_samples += static_cast<size_t>(0.08 * sr);

    std::vector<float> mono(total_samples, 0.0f);
    std::array<Resonator2Pole, 5> formants{};
    Resonator2Pole nasal_res{};
    nasal_res.configure(280.0, 95.0, sr);
    MonoBiquad noise_bp{};
    MonoBiquad dc_hp{};
    dc_hp.c = make_highpass(55.0, 0.707, sr);

    double cur_f1 = 550.0, cur_f2 = 1500.0, cur_f3 = 2750.0;
    double glottal_phase = 0.0;
    double prev_glottal = 0.0;
    double sm_voicing = 0.0;
    uint64_t rng = 0x2026CAFE5EEDULL;

    size_t cursor = static_cast<size_t>(0.02 * sr);
    for (size_t idx = 0; idx < seq.size(); ++idx) {
        if (should_cancel && should_cancel()) {
            return {};
        }
        const auto& ph = seq[idx];
        size_t len = std::max<size_t>(32, static_cast<size_t>(ph.dur_sec * sr));
        if (ph.noise_gain > 0.0 && ph.noise_hz > 100.0) {
            noise_bp.c = make_peaking_eq(ph.noise_hz, 2.2, 9.0, sr);
        }
        double phrase_frac = static_cast<double>(idx) / static_cast<double>(std::max<size_t>(1, seq.size() - 1));
        double prosody_f0 = base_f0 * (1.05 - 0.12 * phrase_frac);

        for (size_t s = 0; s < len && (cursor + s) < total_samples; ++s) {
            if ((s & 2047U) == 0 && should_cancel && should_cancel()) {
                return {};
            }
            cur_f1 += 0.003 * (ph.f1 - cur_f1);
            cur_f2 += 0.003 * (ph.f2 - cur_f2);
            cur_f3 += 0.003 * (ph.f3 - cur_f3);
            if ((s & 63U) == 0) {
                formants[0].configure(cur_f1, ph.bw1, sr);
                formants[1].configure(cur_f2, ph.bw2, sr);
                formants[2].configure(cur_f3, ph.bw3, sr);
                formants[3].configure(ph.f4, 220.0, sr);
                formants[4].configure(ph.f5, 280.0, sr);
            }

            double target_v = ph.voiced ? 1.0 : 0.0;
            sm_voicing += 0.004 * (target_v - sm_voicing);

            double t = static_cast<double>(cursor + s) / sr;
            double f0_inst = prosody_f0 * (1.0 + 0.008 * std::sin(2.0 * kPi * 5.2 * t));
            glottal_phase += f0_inst / sr;
            if (glottal_phase >= 1.0) glottal_phase -= 1.0;

            // Rosenberg-Klatt feminine glottal flow pulse (open_quotient = 0.62, speed_ratio = 0.72)
            constexpr double oq = 0.62;
            constexpr double tp = 0.62 * 0.72;
            double g = 0.0;
            if (glottal_phase < tp) {
                g = 0.5 * (1.0 - std::cos(kPi * glottal_phase / tp));
            } else if (glottal_phase < oq) {
                g = std::cos(0.5 * kPi * (glottal_phase - tp) / (oq - tp));
            }
            double breath = rng_white(rng) * 0.015 * (0.3 + g);
            double g_raw = g + breath;
            double g_deriv = (g_raw - 0.94 * prev_glottal) * sm_voicing;
            prev_glottal = g_raw;

            double sig = g_deriv;
            for (auto& res : formants) {
                sig = res.step(sig);
            }
            if (ph.nasal > 0.01) {
                sig = sig * (1.0 - 0.45 * ph.nasal) + 0.75 * ph.nasal * nasal_res.step(g_deriv);
            }
            if (ph.noise_gain > 0.0) {
                double n_sig = noise_bp.step(rng_white(rng) * 0.25);
                sig += ph.noise_gain * n_sig;
            }
            mono[cursor + s] = static_cast<float>(dc_hp.step(sig));
        }
        cursor += len;
    }

    if (should_cancel && should_cancel()) {
        return {};
    }

    float peak = 1e-6f;
    for (size_t i = 0; i < total_samples; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            return {};
        }
        peak = std::max(peak, std::fabs(mono[i]));
    }
    for (size_t i = 0; i < total_samples; ++i) {
        if ((i & 4095U) == 0 && should_cancel && should_cancel()) {
            return {};
        }
        mono[i] = std::tanh((mono[i] / peak) * 1.15f) * 0.78f * vol_gain;
    }
    return spatialize_binaural_3d(mono, sr, 8.0f, 12.0f, 0.16f, spatial_3d, should_cancel);
}

StereoBuffer synthesize_zoe_song_theme(std::string_view /*song*/, bool spatial_3d) {
    // Zoe's soprano pentatonic/lyrical theme ("Starlight gathers over quiet hills")
    struct Note {
        int midi;
        double dur;
        double f1, f2, f3;
    };
    constexpr std::array<Note, 10> kMelody{{
        {64, 0.38, 780, 1420, 2800},  // E4 "Star-"
        {67, 0.38, 420, 2320, 2980},  // G4 "-light"
        {69, 0.52, 800, 1480, 2820},  // A4 "ga-"
        {71, 0.36, 540, 2050, 2880},  // B4 "-thers"
        {72, 0.56, 510, 990, 2740},   // C5 "o-"
        {71, 0.36, 550, 1950, 2840},  // B4 "-ver"
        {69, 0.44, 760, 1520, 2800},  // A4 "qui-"
        {67, 0.42, 540, 2100, 2900},  // G4 "-et"
        {64, 0.72, 360, 2450, 3080},  // E4 "hills"
        {60, 0.18, 500, 1500, 2750},  // Rest tail
    }};

    const int sr = kStudioSampleRate;
    size_t total = static_cast<size_t>(0.15 * sr);
    for (const auto& n : kMelody) total += static_cast<size_t>(n.dur * sr);
    std::vector<float> mono(total, 0.0f);

    std::array<Resonator2Pole, 5> formants{};
    double phase = 0.0, prev_g = 0.0;
    double cur_f0 = 329.63, cur_f1 = 780.0, cur_f2 = 1420.0, cur_f3 = 2800.0;
    uint64_t rng = 0x70E5096ULL;

    size_t pos = static_cast<size_t>(0.04 * sr);
    for (size_t ni = 0; ni < kMelody.size(); ++ni) {
        const auto& note = kMelody[ni];
        size_t len = static_cast<size_t>(note.dur * sr);
        double target_f0 = 440.0 * std::pow(2.0, (note.midi - 69.0) / 12.0);
        bool is_rest = (ni + 1 == kMelody.size());

        for (size_t s = 0; s < len && (pos + s) < total; ++s) {
            cur_f0 += 0.0018 * (target_f0 - cur_f0);
            cur_f1 += 0.0025 * (note.f1 - cur_f1);
            cur_f2 += 0.0025 * (note.f2 - cur_f2);
            cur_f3 += 0.0025 * (note.f3 - cur_f3);
            if ((s & 63U) == 0) {
                formants[0].configure(cur_f1, 70.0, sr);
                formants[1].configure(cur_f2, 100.0, sr);
                formants[2].configure(cur_f3, 145.0, sr);
                formants[3].configure(3920.0, 210.0, sr);
                formants[4].configure(4780.0, 260.0, sr);
            }

            double ts = static_cast<double>(s) / sr;
            double vib_ramp = std::clamp((ts - 0.10) / 0.15, 0.0, 1.0);
            double vib = std::pow(2.0, (18.0 * vib_ramp * std::sin(2.0 * kPi * 5.3 * ts)) / 1200.0);
            phase += (cur_f0 * vib) / sr;
            if (phase >= 1.0) phase -= 1.0;

            constexpr double oq = 0.64, tp = 0.64 * 0.72;
            double g = (phase < tp)
                ? 0.5 * (1.0 - std::cos(kPi * phase / tp))
                : (phase < oq ? std::cos(0.5 * kPi * (phase - tp) / (oq - tp)) : 0.0);
            double g_raw = g + rng_white(rng) * 0.012 * (0.25 + g);
            double env = is_rest ? 0.0 : std::min(1.0, ts / 0.035) * std::min(1.0, (note.dur - ts) / 0.045);
            double gd = (g_raw - 0.94 * prev_g) * env;
            prev_g = g_raw;

            double sig = gd;
            for (auto& r : formants) sig = r.step(sig);
            mono[pos + s] = static_cast<float>(sig);
        }
        pos += len;
    }

    float peak = 1e-6f;
    for (float s : mono) peak = std::max(peak, std::fabs(s));
    for (float& s : mono) s = std::tanh((s / peak) * 1.1f) * 0.78f;

    StereoBuffer stereo = spatialize_binaural_3d(mono, sr, 6.0f, 14.0f, 0.24f, spatial_3d);
    // Layer gentle Rhodes stereo chord pad beneath soprano voice
    const std::array<int, 3> chord{48, 52, 55};  // C3 - E3 - G3
    const size_t frames = stereo.frames();
    for (size_t i = 0; i < frames; ++i) {
        double t = static_cast<double>(i) / sr;
        double dur = static_cast<double>(frames) / sr;
        double env = std::min(1.0, t / 0.08) * std::exp(-0.42 * t) * std::min(1.0, (dur - t) / 0.18);
        double pad_l = 0.0, pad_r = 0.0;
        for (size_t ci = 0; ci < chord.size(); ++ci) {
            double hz = 440.0 * std::pow(2.0, (chord[ci] - 69.0) / 12.0);
            double tone = (0.78 * std::sin(2.0 * kPi * hz * t) + 0.22 * std::sin(4.0 * kPi * hz * t)) * env * 0.055;
            double pan = 0.28 + 0.22 * ci;
            pad_l += tone * std::cos(pan * kPi * 0.5);
            pad_r += tone * std::sin(pan * kPi * 0.5);
        }
        stereo.samples[2 * i] = std::clamp(stereo.samples[2 * i] + static_cast<float>(pad_l), -0.95f, 0.95f);
        stereo.samples[2 * i + 1] = std::clamp(stereo.samples[2 * i + 1] + static_cast<float>(pad_r), -0.95f, 0.95f);
    }
    return stereo;
}

}  // namespace lume
