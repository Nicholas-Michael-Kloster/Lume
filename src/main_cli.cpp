#include "lume/audio_engine.hpp"
#include "lume/cuda_dsp.hpp"
#include "lume/dsp.hpp"
#include "lume/header.hpp"
#include "lume/profiles.hpp"
#include "lume/tts.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace {

bool stdout_is_tty() {
#if defined(__linux__) || defined(__APPLE__)
    return ::isatty(STDOUT_FILENO) != 0;
#else
    return true;
#endif
}

bool stdin_is_tty() {
#if defined(__linux__) || defined(__APPLE__)
    return ::isatty(STDIN_FILENO) != 0;
#else
    return true;
#endif
}

void print_usage(const lume::ProfileStore& store) {
    std::cout
        << "usage: lume [options] [text ...]\n\n"
        << "Lume " << LUME_VERSION_STRING
        << " - native C++20 & CUDA neural TTS reader and 5-band equalizer studio\n\n"
        << "options:\n"
        << "  -h, --help               Show this help message and exit\n"
        << "  -v, --voice NAME         Voice shortcut, custom profile, or ShortName (default: "
        << store.default_voice() << ")\n"
        << "  -r, --rate RATE          Speed offset in % (e.g. +15%, -10%)\n"
        << "  -p, --pitch PITCH        Pitch offset in Hz (e.g. -4Hz, +6Hz)\n"
        << "  --volume VOL             Volume offset in % (e.g. +10%, -5%)\n"
        << "  -e, --effect PRESET      Studio effect preset (run --list-effects to view)\n"
        << "  --eq SPEC                5-band EQ in dB ('1.5,-1,0,2,3.5' or 'warmth=2,air=3')\n"
        << "  --raw                    Bypass voice fine-tuning, 5-band EQ, and studio FX\n"
        << "  -o, --output FILE        Save processed audio to MP3 or WAV instead of playing\n"
        << "  -l, --list               List all available voices\n"
        << "  --list-local             List all open-weight local voices (Kokoro, Pocket, Chatterbox, Qwen3, Orpheus)\n"
        << "  --models                 Show local open-weight model status and storage path\n"
        << "  --download-models [FAM]  Download open-weight local models (all, kokoro, pocket, chatterbox, qwen3, orpheus, refs)\n"
        << "  --list-female            List all calibrated female voice profiles & 5-band EQ\n"
        << "  --list-effects           List all studio effect presets, EQ curves, and custom profiles\n"
        << "  --gpu-info               Show active C++20 CUDA / AVX2 SIMD compute backend\n"
        << "  --save-profile NAME      Save active voice + prosody + EQ + FX as reusable profile\n"
        << "  --tune-voice             Save active settings as personal override for selected voice\n"
        << "  --set-default            Save selected voice as your personal default voice\n"
        << "  --header, --version      Show Lume GEM banner and version\n"
        << "  --no-header              Suppress terminal GEM banner on listings\n";
}

void print_female_profiles(const lume::ProfileStore& store) {
    auto profiles = store.list_female_profiles();
    std::printf(
        "%-12s %-34s %6s %6s  %-28s  %-14s  %s\n",
        "Shortcut", "Voice ID", "Pitch", "Rate", "EQ [W,B,M,P,A]", "Effect", "Note");
    std::cout << std::string(126, '-') << "\n";
    for (const auto& [vid, cfg] : profiles) {
        char eq_buf[64];
        std::snprintf(
            eq_buf, sizeof(eq_buf), "%+.1f,%+.1f,%+.1f,%+.1f,%+.1f",
            cfg.eq[0], cfg.eq[1], cfg.eq[2], cfg.eq[3], cfg.eq[4]);
        std::string sc = cfg.shortcut.empty() ? "-" : cfg.shortcut;
        char mark = (sc == store.default_voice()) ? '*' : ' ';
        std::string ps = lume::format_pitch(cfg.pitch_hz);
        std::string rs = lume::format_rate(cfg.rate_pct);
        std::printf(
            "%c%-11s %-34s %6s %6s  [%-26s]  %-14s  %s\n",
            mark, sc.c_str(), vid.c_str(), ps.c_str(), rs.c_str(),
            eq_buf, cfg.effect.c_str(), cfg.tagline.c_str());
    }
}

void print_effects(const lume::ProfileStore& store) {
    std::cout << "Effect Presets:\n";
    for (const auto& [key, ep] : store.list_effect_presets()) {
        std::printf("  %-16s %-26s - %s\n", key.c_str(), ep.label.c_str(), ep.description.c_str());
    }
    std::cout << "\nEQ Curves:\n";
    const auto& bands = lume::canonical_eq_bands();
    for (const auto& [key, curve] : store.list_eq_curves()) {
        std::ostringstream eq_ss;
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            if (i > 0) eq_ss << ", ";
            char b[32];
            std::snprintf(b, sizeof(b), "%s=%+.1f", bands[i].key.c_str(), curve.eq[i]);
            eq_ss << b;
        }
        std::printf("  %-16s %-26s (%s)\n", key.c_str(), curve.label.c_str(), eq_ss.str().c_str());
    }
    auto customs = store.list_custom_profiles();
    if (!customs.empty()) {
        std::cout << "\nCustom Profiles (usable with -v NAME):\n";
        for (const auto& [key, cp] : customs) {
            std::printf(
                "  %-16s %-32s effect=%s - %s\n",
                key.c_str(), cp.voice_id.c_str(), cp.effect.c_str(), cp.tagline.c_str());
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        lume::ProfileStore store;

        std::string voice_arg = store.default_voice();
        std::optional<std::string> rate_arg;
        std::optional<std::string> pitch_arg;
        std::optional<std::string> vol_arg;
        std::optional<std::string> effect_arg;
        std::optional<std::string> eq_arg;
        std::optional<std::string> output_arg;
        std::optional<std::string> save_profile_arg;

        bool raw_mode = false;
        bool list_all = false;
        bool list_local = false;
        bool show_models = false;
        std::optional<std::string> download_models_arg;
        bool list_female = false;
        bool list_effects = false;
        bool gpu_info = false;
        bool tune_voice = false;
        bool set_default = false;
        bool show_header = false;
        bool no_header = false;

        std::vector<std::string> text_parts;

        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            auto need_val = [&](const char* flag) -> std::string {
                if (i + 1 >= argc) {
                    throw std::invalid_argument(std::string("Missing value for ") + flag);
                }
                return argv[++i];
            };

            if (a == "-h" || a == "--help") {
                if (stdout_is_tty() && !no_header) {
                    auto pref = store.get_voice_profile(store.preferred_voice_id(), true);
                    lume::print_terminal_header(
                        std::cout,
                        "Lume " LUME_VERSION_STRING " (C++20 / CUDA)",
                        "Default Voice: " + store.default_voice() + " | FX: " + pref.effect);
                }
                print_usage(store);
                return 0;
            } else if (a == "-v" || a == "--voice") {
                voice_arg = need_val("-v/--voice");
            } else if (a == "-r" || a == "--rate") {
                rate_arg = need_val("-r/--rate");
            } else if (a.rfind("-r=", 0) == 0) {
                rate_arg = a.substr(3);
            } else if (a.rfind("--rate=", 0) == 0) {
                rate_arg = a.substr(7);
            } else if (a == "-p" || a == "--pitch") {
                pitch_arg = need_val("-p/--pitch");
            } else if (a.rfind("-p=", 0) == 0) {
                pitch_arg = a.substr(3);
            } else if (a.rfind("--pitch=", 0) == 0) {
                pitch_arg = a.substr(8);
            } else if (a == "--volume") {
                vol_arg = need_val("--volume");
            } else if (a.rfind("--volume=", 0) == 0) {
                vol_arg = a.substr(9);
            } else if (a == "-e" || a == "--effect") {
                effect_arg = need_val("-e/--effect");
            } else if (a == "--eq") {
                eq_arg = need_val("--eq");
            } else if (a.rfind("--eq=", 0) == 0) {
                eq_arg = a.substr(5);
            } else if (a == "--raw") {
                raw_mode = true;
            } else if (a == "-o" || a == "--output") {
                output_arg = need_val("-o/--output");
            } else if (a == "-l" || a == "--list") {
                list_all = true;
            } else if (a == "--list-local") {
                list_local = true;
            } else if (a == "--models") {
                show_models = true;
            } else if (a == "--download-models") {
                if (i + 1 < argc && argv[i + 1][0] != '-') {
                    download_models_arg = argv[++i];
                } else {
                    download_models_arg = "all";
                }
            } else if (a == "--list-female") {
                list_female = true;
            } else if (a == "--list-effects") {
                list_effects = true;
            } else if (a == "--gpu-info") {
                gpu_info = true;
            } else if (a == "--save-profile") {
                save_profile_arg = need_val("--save-profile");
            } else if (a == "--tune-voice") {
                tune_voice = true;
            } else if (a == "--set-default") {
                set_default = true;
            } else if (a == "--header" || a == "--version") {
                show_header = true;
            } else if (a == "--no-header") {
                no_header = true;
            } else if (a == "--") {
                for (int j = i + 1; j < argc; ++j) text_parts.emplace_back(argv[j]);
                break;
            } else if (!a.empty() && a[0] == '-' && a.size() > 1 && !std::isdigit(static_cast<unsigned char>(a[1]))) {
                throw std::invalid_argument("Unknown option: " + a);
            } else {
                text_parts.push_back(std::move(a));
            }
        }

        auto maybe_header = [&](bool force = false) {
            if (force || (stdout_is_tty() && !no_header)) {
                auto pref = store.get_voice_profile(store.preferred_voice_id(), true);
                auto backend = lume::query_compute_backend();
                lume::print_terminal_header(
                    std::cout,
                    "Lume " LUME_VERSION_STRING " (C++20 / CUDA)",
                    "Default Voice: " + store.default_voice() + " | FX: " + pref.effect,
                    "Compute: " + backend.active_backend);
            }
        };

        if (gpu_info) {
            auto info = lume::query_compute_backend();
            std::cout << "Lume " << LUME_VERSION_STRING << " Compute Backend\n"
                      << "  Active Backend     : " << info.active_backend << "\n"
                      << "  CUDA Compiled (nvcc): " << (info.cuda_compiled ? "yes" : "no") << "\n"
                      << "  CUDA Driver Present: " << (info.cuda_driver_present ? "yes" : "no") << "\n"
                      << "  CUDA Device Active : " << (info.cuda_device_active ? "yes" : "no") << "\n"
                      << "  CUDA Device Count  : " << info.cuda_device_count << "\n"
                      << "  AVX2/FMA CPU SIMD  : " << (info.avx2_simd_active ? "yes" : "no") << "\n";
            if (!info.device_name.empty()) {
                std::cout << "  GPU Device Name    : " << info.device_name << "\n";
            }
            return 0;
        }

        if (show_models) {
            return lume::run_local_model_hub_command({"status"});
        }

        if (list_local) {
            return lume::run_local_model_hub_command({"list-voices"});
        }

        if (download_models_arg) {
            std::vector<std::string> hub_args{"download"};
            std::stringstream ss(*download_models_arg);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                if (!tok.empty()) hub_args.push_back(tok);
            }
            return lume::run_local_model_hub_command(hub_args);
        }

        if (list_all) {
            auto voices = lume::list_available_voices();
            for (const auto& v : voices) {
                std::printf("%-44s %-8s %-8s %s\n", v.short_name.c_str(), v.gender.c_str(), v.locale.c_str(), v.friendly_name.c_str());
            }
            return 0;
        }

        if (list_female) {
            maybe_header();
            print_female_profiles(store);
            return 0;
        }

        if (list_effects) {
            maybe_header();
            print_effects(store);
            return 0;
        }

        if (show_header && text_parts.empty() && stdin_is_tty() &&
            !save_profile_arg && !tune_voice && !set_default) {
            maybe_header(true);
            return 0;
        }

        auto resolved = lume::resolve_voice_name(voice_arg, store);
        if (!resolved) {
            std::cerr << "lume: unknown voice '" << voice_arg << "'. Run 'lume --list' to see options.\n";
            return 1;
        }

        std::string voice_id = resolved->voice_id;
        int pitch_int = 0;
        int rate_int = 0;
        int vol_int = 0;
        lume::EqGains eq{0, 0, 0, 0, 0};
        std::string effect = "flat";

        if (!raw_mode) {
            lume::VoiceProfile prof = resolved->custom_profile
                ? *(resolved->custom_profile)
                : store.get_voice_profile(voice_id, true);
            pitch_int = prof.pitch_hz;
            rate_int = prof.rate_pct;
            vol_int = prof.volume_pct;
            eq = prof.eq;
            effect = prof.effect;

            if (pitch_arg) pitch_int = lume::parse_signed_int(*pitch_arg, "Hz");
            if (vol_arg) vol_int = lume::parse_signed_int(*vol_arg, "%");
            if (effect_arg) {
                auto presets = store.list_effect_presets();
                if (presets.find(*effect_arg) == presets.end()) {
                    throw std::invalid_argument(
                        "Unknown effect '" + *effect_arg + "'. Run 'lume --list-effects' to see options.");
                }
                effect = *effect_arg;
            }
            if (eq_arg) {
                eq = lume::parse_eq_arg(*eq_arg, eq);
            }
        }
        if (rate_arg) {
            rate_int = lume::parse_signed_int(*rate_arg, "%");
        }

        pitch_int = std::clamp(pitch_int, -50, 50);
        rate_int = std::clamp(rate_int, -60, 120);
        vol_int = std::clamp(vol_int, -50, 50);

        bool saved_something = false;
        lume::VoiceProfile active_prof;
        active_prof.voice_id = voice_id;
        active_prof.pitch_hz = pitch_int;
        active_prof.rate_pct = rate_int;
        active_prof.volume_pct = vol_int;
        active_prof.eq = eq;
        active_prof.effect = effect;

        if (save_profile_arg) {
            auto p = store.save_custom_profile(*save_profile_arg, active_prof);
            std::cout << "lume: saved custom profile '" << *save_profile_arg << "' to " << p.string() << "\n";
            saved_something = true;
        }
        if (tune_voice) {
            auto p = store.save_voice_override(voice_id, active_prof);
            std::cout << "lume: saved voice override for " << voice_id << " to " << p.string() << "\n";
            saved_something = true;
        }
        if (set_default) {
            auto p = store.save_default_voice(voice_id);
            std::cout << "lume: set personal default voice to " << voice_id << " in " << p.string() << "\n";
            saved_something = true;
        }

        std::string text;
        if (!text_parts.empty()) {
            for (size_t i = 0; i < text_parts.size(); ++i) {
                if (i > 0) text.push_back(' ');
                text += text_parts[i];
            }
        } else if (!stdin_is_tty()) {
            std::ostringstream ss;
            ss << std::cin.rdbuf();
            text = ss.str();
        } else {
            if (saved_something) return 0;
            maybe_header();
            print_usage(store);
            return 0;
        }

        if (show_header) {
            maybe_header(true);
        }

        bool all_ws = std::all_of(text.begin(), text.end(), [](unsigned char c) {
            return std::isspace(c) != 0;
        });
        if (all_ws) {
            if (saved_something) return 0;
            std::cerr << "lume: no text provided.\n";
            return 1;
        }

        if (output_arg) {
            lume::save_synthesized_audio(
                text, voice_id, rate_int, pitch_int, vol_int,
                !raw_mode, eq, effect, *output_arg);
            std::cout << "lume: saved to " << *output_arg << "\n";
        } else {
            lume::AudioEngine engine;
            engine.dsp().set_enabled(!raw_mode);
            engine.dsp().set_eq(eq);
            engine.dsp().set_effect(effect);
            engine.play_text_blocking(text, voice_id, rate_int, pitch_int, vol_int);
        }
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "lume: error: " << ex.what() << "\n";
        return 2;
    }
}
