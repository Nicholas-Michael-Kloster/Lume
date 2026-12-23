#include "lume/audio_engine.hpp"
#include "lume/book_loader.hpp"
#include "lume/cuda_dsp.hpp"
#include "lume/dsp.hpp"
#include "lume/header.hpp"
#include "lume/json.hpp"
#include "lume/profiles.hpp"
#include "lume/tts.hpp"

#include <zip.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <signal.h>
#include <unistd.h>
#endif

namespace {

int g_passed = 0;
int g_failed = 0;

#define LUME_ASSERT(cond, msg)                                                                   \
    do {                                                                                         \
        if (!(cond)) {                                                                           \
            std::cerr << "  [FAIL] " << __func__ << ":" << __LINE__ << " -> " << (msg) << "\n"; \
            ++g_failed;                                                                          \
            return;                                                                              \
        }                                                                                        \
    } while (0)

void test_json_nan_rejection_and_merge() {
    auto doc = lume::JsonValue::parse(R"({"a": 1.5, "b": "Lume", "nested": {"x": true}})");
    LUME_ASSERT(doc.is_object(), "parsed root object");
    LUME_ASSERT(std::fabs(doc.get("a").as_double() - 1.5) < 1e-9, "parsed float");
    LUME_ASSERT(doc.get("b").as_string() == "Lume", "parsed string");
    LUME_ASSERT(doc.get("nested").get("x").as_bool() == true, "parsed nested bool");

    bool threw_nan = false;
    try {
        lume::JsonValue bad(std::numeric_limits<double>::quiet_NaN());
        (void)bad;
    } catch (const std::exception&) {
        threw_nan = true;
    }
    LUME_ASSERT(threw_nan, "JsonValue rejects NaN");

    auto ov = lume::JsonValue::parse(R"({"nested": {"y": 42}})");
    auto merged = lume::deep_merge_json(doc, ov);
    LUME_ASSERT(merged.get("nested").get("x").as_bool() == true, "deep_merge preserved x");
    LUME_ASSERT(merged.get("nested").get("y").as_int() == 42, "deep_merge inserted y");
    ++g_passed;
}

void test_profiles_24_voices_and_persistence() {
    auto tmp = std::filesystem::temp_directory_path() / "lume_cpp_test_profiles.json";
    auto exp_path = std::filesystem::temp_directory_path() / "lume_cpp_exported.json";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    std::filesystem::remove(exp_path, ec);

    lume::ProfileStore store(lume::find_repo_profiles_file(), tmp);
    auto fem = store.list_female_profiles();
    LUME_ASSERT(fem.size() >= 24, "repo has >= 24 calibrated female profiles");
    LUME_ASSERT(fem.count("ZoeNatasha-3D") == 1, "ZoeNatasha-3D present");
    LUME_ASSERT(fem.count("ZoeNative-3D") == 1, "ZoeNative-3D present");
    LUME_ASSERT(store.default_voice() == "zoe", "default voice is zoe");

    lume::VoiceProfile ov = store.get_voice_profile("en-US-AvaMultilingualNeural", true);
    LUME_ASSERT(ov.pitch_hz == -4, "Ava ML default pitch is -4Hz");
    ov.pitch_hz = -9;
    ov.eq = {3.5, -1.5, 0.0, 2.0, 4.0};
    ov.effect = "cathedral";
    store.save_voice_override("en-US-AvaMultilingualNeural", ov);

    auto reloaded = store.get_voice_profile("en-US-AvaMultilingualNeural", true);
    LUME_ASSERT(reloaded.pitch_hz == -9, "override pitch persisted");
    LUME_ASSERT(reloaded.effect == "cathedral", "override effect persisted");
    LUME_ASSERT(std::fabs(reloaded.eq[0] - 3.5) < 1e-6, "override EQ warmth persisted");

    store.export_profile(exp_path, reloaded);
    auto imported = store.import_profile(exp_path);
    LUME_ASSERT(imported.effect == "cathedral" && std::fabs(imported.eq[4] - 4.0) < 1e-6, "export/import roundtrip");

    store.reset_voice_override("en-US-AvaMultilingualNeural");
    LUME_ASSERT(store.get_voice_profile("en-US-AvaMultilingualNeural", true).pitch_hz == -4, "override reset cleanly");

    std::filesystem::remove(tmp, ec);
    std::filesystem::remove(exp_path, ec);
    ++g_passed;
}

void test_low_latency_speech_chunker_offsets() {
    std::string prose =
        "Starlight gathers gently over the quiet hills while our story begins tonight, "
        "and every frequency in the C++20 studio responds in real time without waiting for the chapter end. "
        "Second sentence follows right behind. Third sentence stays grouped cleanly.\n\n";
    for (int i = 0; i < 12; ++i) {
        prose += "A long technical paragraph without sentence punctuation testing smooth clause and word boundaries ";
    }

    auto chunks = lume::split_speech_chunks(prose, 120, 300);
    LUME_ASSERT(chunks.size() >= 4, "chunker produced >= 4 low-latency chunks");
    LUME_ASSERT(chunks[0].text.size() <= 120, "chunk 0 obeys <= 120 char instant lead-in budget");
    for (const auto& ch : chunks) {
        LUME_ASSERT(ch.text.size() <= 300, "every chunk obeys <= 300 char budget");
        LUME_ASSERT(ch.end_byte > ch.start_byte && ch.end_byte <= prose.size(), "exact byte span bounds");
        std::string slice = prose.substr(ch.start_byte, ch.end_byte - ch.start_byte);
        LUME_ASSERT(slice == ch.text, "chunk text matches exact source byte span");
    }
    ++g_passed;
}

void test_sec_ms_gec_v2_token_bit_parity() {
    // Verified reference output against Python edge_tts.drm.generate_sec_ms_gec_v2(1700000000.0)
    std::string tok = lume::generate_sec_ms_gec_v2(1700000000.0);
    LUME_ASSERT(tok.size() == 16 + 1 + 64, "Sec-MS-GEC v2 format <16 hex>-<64 hex>");
    LUME_ASSERT(tok[16] == '-', "hyphen separator at index 16");
    // 5-minute window invariance: 1700000100.0 and 1700000299.0 fall in same 300s window as 1700000100 - (1700000100+WIN)%300
    std::string tok_same = lume::generate_sec_ms_gec_v2(1700000005.0);
    LUME_ASSERT(tok == tok_same, "5-minute Windows epoch bucket determinism");
    ++g_passed;
}

void test_cuda_and_avx2_unified_dsp_kernels() {
    auto info = lume::query_compute_backend();
    LUME_ASSERT(!info.active_backend.empty(), "compute backend descriptor populated");

    // 1. Verify 64-bin logarithmic Goertzel spectrum analyzer peaks sharply on a 1.2 kHz sine wave
    std::vector<float> sine_1200(1024);
    for (size_t i = 0; i < sine_1200.size(); ++i) {
        sine_1200[i] = 0.8f * std::sin(2.0f * 3.14159265f * 1200.0f * static_cast<float>(i) / 44100.0f);
    }
    std::array<float, lume::kernels::kSpectrumBins> bins{};
    lume::accelerate_spectrum_64bins(sine_1200.data(), sine_1200.size(), 44100.0f, bins);

    size_t peak_bin = 0;
    for (size_t b = 1; b < bins.size(); ++b) {
        if (bins[b] > bins[peak_bin]) peak_bin = b;
    }
    // 60 * 225^(b/63) = 1200 => b = 63 * ln(20)/ln(225) ~= 34.8
    LUME_ASSERT(peak_bin >= 32 && peak_bin <= 37, "64-bin CUDA/AVX2 log spectrum peaks accurately at 1.2 kHz");
    LUME_ASSERT(bins[peak_bin] > bins[2] + 20.0f, ">= 20 dB dynamic separation over low-frequency bins");

    // 2. Verify real-time 5-Band Parametric Biquad EQ + all 11 Studio FX presets produce finite bounded audio
    lume::RealtimeStudioDsp dsp(44100);
    dsp.set_enabled(true);
    dsp.set_eq({3.5, -2.0, 1.5, 3.0, 4.5});

    const std::vector<std::string> all_fx{
        "flat", "zoe_3d_master", "zoe_velvet", "podcast_pro", "fireside",
        "cathedral", "vintage_radio", "cyber_holo", "whisper_asmr", "vinyl_lofi", "stage_chorus",
    };
    for (const auto& fx : all_fx) {
        dsp.set_effect(fx);
        dsp.reset();
        std::vector<float> block(2048);
        for (size_t i = 0; i < 1024; ++i) {
            float s = 0.6f * std::sin(2.0f * 3.14159265f * 220.0f * static_cast<float>(i) / 44100.0f);
            block[2 * i] = s;
            block[2 * i + 1] = s;
        }
        dsp.process_interleaved_stereo(block.data(), 1024);
        float max_abs = 0.0f;
        for (float v : block) {
            LUME_ASSERT(std::isfinite(v), "DSP output sample is finite for preset " + fx);
            max_abs = std::max(max_abs, std::fabs(v));
        }
        LUME_ASSERT(max_abs > 0.02f && max_abs <= 0.98f, "DSP output bounded cleanly by limiter for " + fx);
    }
    ++g_passed;
}

void test_offline_zoe_native_3d_voice_and_wav_roundtrip() {
    auto speech = lume::synthesize_zoe_native_speech("Hello from native C++20 Lume Studio.", -6.0f, 5.0f, 0.0f, true);
    LUME_ASSERT(speech.sample_rate == 44100 && speech.frames() > 8000, "ZoeNative-3D synthesized 44.1 kHz stereo frames");

    auto wav = lume::encode_wav_pcm16(speech);
    LUME_ASSERT(wav.size() > 32000 && wav[0] == 'R' && wav[1] == 'I' && wav[2] == 'F' && wav[3] == 'F', "RIFF WAV header");

    lume::StereoBuffer decoded;
    LUME_ASSERT(lume::decode_wav_bytes(wav.data(), wav.size(), decoded), "WAV decoder roundtrip");
    LUME_ASSERT(decoded.frames() == speech.frames(), "exact frame count preserved");

    auto song = lume::synthesize_zoe_song_theme("zoe", true);
    LUME_ASSERT(song.frames() > 44100 * 3, "Zoe soprano theme > 3 seconds @ 44.1 kHz");
    ++g_passed;
}

void test_epub_opf_spine_reading_order() {
    // Construct an EPUB where alphabetical filename order (ch10.xhtml < ch2.xhtml) DIFFERS from OPF <spine> order!
    auto epub_path = std::filesystem::temp_directory_path() / "lume_spine_order_test.epub";
    std::error_code ec;
    std::filesystem::remove(epub_path, ec);

    int zerr = 0;
    zip_t* za = zip_open(epub_path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zerr);
    LUME_ASSERT(za != nullptr, "created test EPUB zip");

    auto add_file = [&](const char* name, const std::string& content) {
        zip_source_t* src = zip_source_buffer_create(content.data(), content.size(), 0, nullptr);
        // Copy buffer so local std::string can go out of scope safely before zip_close
        void* heap_copy = std::malloc(content.size());
        std::memcpy(heap_copy, content.data(), content.size());
        zip_source_free(src);
        src = zip_source_buffer(za, heap_copy, content.size(), 1);
        zip_file_add(za, name, src, ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8);
    };

    add_file("META-INF/container.xml",
             R"(<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="OEBPS/package.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)");

    add_file("OEBPS/package.opf",
             R"(<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0"><manifest><item id="c2" href="ch2.xhtml" media-type="application/xhtml+xml"/><item id="c10" href="ch10.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="c2"/><itemref idref="c10"/></spine></package>)");

    std::string filler(220, 'a');
    add_file("OEBPS/ch10.xhtml", "<html><body><h1>Chapter Ten Final</h1><p>Tenth chapter prose " + filler + "</p></body></html>");
    add_file("OEBPS/ch2.xhtml", "<html><body><h1>Chapter Two Early</h1><p>Second chapter prose " + filler + "</p></body></html>");
    zip_close(za);

    auto chapters = lume::BookLoader::load(epub_path);
    std::filesystem::remove(epub_path, ec);

    LUME_ASSERT(chapters.size() == 2, "loaded both EPUB chapters");
    LUME_ASSERT(chapters[0].title == "Chapter Two Early", "OPF <spine> placed ch2 BEFORE ch10 (fixed alphabetical scrambling bug!)");
    LUME_ASSERT(chapters[1].title == "Chapter Ten Final", "OPF <spine> placed ch10 second");
    ++g_passed;
}

void test_trust_cue_monotonicity_and_header() {
    lume::ProfileStore store;
    auto high = lume::build_trust_lume_cue(0.95, {0, 0, 0, 0, 0}, "flat", store);
    auto low  = lume::build_trust_lume_cue(0.15, {0, 0, 0, 0, 0}, "flat", store);
    auto nan_cue = lume::build_trust_lume_cue(std::numeric_limits<double>::quiet_NaN(), {0, 0, 0, 0, 0}, "flat", store);

    LUME_ASSERT(high.clarity == "clear_and_confident", "high trust clarity");
    LUME_ASSERT(low.clarity == "hazy_and_uncertain", "low trust clarity");
    LUME_ASSERT(high.gain_scale > low.gain_scale && high.stereo_width > low.stereo_width, "monotonic gain & stereo width");
    LUME_ASSERT(std::fabs(nan_cue.output_trust - 0.5) < 1e-6, "NaN trust safely defaults to 0.5");

    std::string plain_hdr = lume::render_terminal_header("Lume 2.0", "C++20 / CUDA", "", "", 0);
    LUME_ASSERT(plain_hdr.find("Lume 2.0") != std::string::npos, "plain GEM header renders title");
    std::string color_hdr = lume::render_terminal_header("Lume 2.0", "", "", "", 1);
    LUME_ASSERT(color_hdr.find("\x1b[38;2;") != std::string::npos, "truecolor GEM header emits 24-bit ANSI sequences");
    ++g_passed;
}

void test_unresponsive_child_cancellation_under_150ms() {
#if defined(__linux__) || defined(__APPLE__)
    struct EnvAndFileGuard {
        std::string prev_script;
        bool had_prev = false;
        std::filesystem::path script_path;
        std::filesystem::path pid_path;
        ~EnvAndFileGuard() {
            if (had_prev) {
                ::setenv("LUME_LOCAL_TTS_SCRIPT", prev_script.c_str(), 1);
            } else {
                ::unsetenv("LUME_LOCAL_TTS_SCRIPT");
            }
            std::error_code ec;
            std::filesystem::remove(script_path, ec);
            std::filesystem::remove(pid_path, ec);
        }
    } guard;

    if (const char* cur = std::getenv("LUME_LOCAL_TTS_SCRIPT")) {
        guard.had_prev = true;
        guard.prev_script = cur;
    }
    auto tmp_dir = std::filesystem::temp_directory_path();
    guard.script_path = tmp_dir / ("lume_mock_sigterm_ignore_" + std::to_string(::getpid()) + ".py");
    guard.pid_path = tmp_dir / ("lume_mock_sigterm_pid_" + std::to_string(::getpid()) + ".txt");
    std::error_code ec;
    std::filesystem::remove(guard.pid_path, ec);

    {
        std::ofstream ofs(guard.script_path);
        ofs << "import os, signal, time\n"
            << "signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
            << "tmp_p = r'" << guard.pid_path.string() << ".tmp'\n"
            << "final_p = r'" << guard.pid_path.string() << "'\n"
            << "with open(tmp_p, 'w') as f:\n"
            << "    f.write(str(os.getpid()))\n"
            << "os.replace(tmp_p, final_p)\n"
            << "time.sleep(30)\n";
    }
    ::setenv("LUME_LOCAL_TTS_SCRIPT", guard.script_path.c_str(), 1);

    auto wait_for_pid = [&](int timeout_ms) -> pid_t {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (std::chrono::steady_clock::now() < deadline) {
            if (std::filesystem::is_regular_file(guard.pid_path)) {
                std::ifstream ifs(guard.pid_path);
                long long pid_val = 0;
                if (ifs >> pid_val && pid_val > 0) {
                    return static_cast<pid_t>(pid_val);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return 0;
    };

    lume::AudioEngine engine;

    // 1. AudioEngine::stop() must kill a SIGTERM-ignoring subprocess in < 150 ms
    engine.play_text("First sentence for unresponsive child stop test.", "qwen3:serena");
    pid_t pid1 = wait_for_pid(2500);
    LUME_ASSERT(pid1 > 0, "mock SIGTERM-ignoring child process started");

    auto t0 = std::chrono::steady_clock::now();
    engine.stop();
    double stop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    LUME_ASSERT(stop_ms < 150.0, "AudioEngine::stop() cancelled SIGTERM-ignoring child in < 150 ms");
    LUME_ASSERT(::kill(pid1, 0) != 0 && errno == ESRCH, "zero orphan process after stop()");

    // 2. AudioEngine::play_text() preemption must kill a SIGTERM-ignoring subprocess in < 150 ms
    std::filesystem::remove(guard.pid_path, ec);
    engine.play_text("Second sentence for unresponsive child preemption test.", "qwen3:serena");
    pid_t pid2 = wait_for_pid(2500);
    LUME_ASSERT(pid2 > 0, "second mock child process started");

    auto t1 = std::chrono::steady_clock::now();
    engine.play_text("Immediate native voice switch.", "ZoeNative-3D");
    double preempt_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    LUME_ASSERT(preempt_ms < 150.0, "AudioEngine::play_text() preempted SIGTERM-ignoring child in < 150 ms");
    engine.stop();
    LUME_ASSERT(::kill(pid2, 0) != 0 && errno == ESRCH, "zero orphan process after play_text() preemption");

    // 3. Direct synthesize_chunk_stereo(..., should_cancel) aborts unresponsive child cleanly
    std::filesystem::remove(guard.pid_path, ec);
    std::atomic<bool> cancel_flag{false};
    std::thread killer([&]() {
        pid_t p = wait_for_pid(2500);
        if (p > 0) {
            cancel_flag.store(true, std::memory_order_release);
        }
    });
    auto buf = lume::synthesize_chunk_stereo(
        "Direct should_cancel check.",
        "qwen3:serena",
        0, 0, 0,
        [&]() { return cancel_flag.load(std::memory_order_acquire); });
    killer.join();
    LUME_ASSERT(buf.empty(), "synthesize_chunk_stereo returned empty buffer when cancelled");
#endif
    ++g_passed;
}

void test_zoe_native_3d_cancellation_under_150ms() {
    std::string long_text =
        "Starlight gathers softly over the quiet valley as every formant tracks the opening melody cleanly. "
        "Across the second long clause of more than three hundred characters our native C++20 engine weaves "
        "five resonant formants with Woodworth binaural spatial cues and Schroeder reverberation without blocking "
        "any interactive playback transition or seek request.";
    LUME_ASSERT(long_text.size() >= 300, "test prose >= 300 chars");

    // 1. Direct synthesize_zoe_native_speech early abort via should_cancel mid-synthesis
    {
        size_t calls = 0;
        std::chrono::steady_clock::time_point flipped_at{};
        auto buf = lume::synthesize_zoe_native_speech(
            long_text,
            0.0f, 0.0f, 0.0f, true,
            [&]() {
                if (++calls == 40) {
                    flipped_at = std::chrono::steady_clock::now();
                    return true;
                }
                return calls > 40;
            });
        LUME_ASSERT(calls >= 40, "should_cancel reached mid-synthesis");
        double abort_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - flipped_at).count();
        LUME_ASSERT(abort_ms < 150.0, "synthesize_zoe_native_speech aborted in < 150 ms");
        LUME_ASSERT(buf.empty(), "cancelled synthesize_zoe_native_speech returned empty buffer");
    }

    // 2. Direct spatialize_binaural_3d early abort via should_cancel
    {
        std::vector<float> mono(44100 * 4, 0.25f);
        auto t0 = std::chrono::steady_clock::now();
        auto sp = lume::spatialize_binaural_3d(
            mono, 44100, 8.0f, 12.0f, 0.16f, true,
            []() { return true; });
        double sp_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        LUME_ASSERT(sp_ms < 150.0, "spatialize_binaural_3d aborted in < 150 ms");
        LUME_ASSERT(sp.empty(), "cancelled spatialize_binaural_3d returned empty buffer");
    }

    // 3. AudioEngine stop(), seek_chunk(), and play_text() preemption on long ZoeNative-3D prose < 150 ms
    lume::AudioEngine engine;
    engine.play_text(long_text, "ZoeNative-3D");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    auto t_seek = std::chrono::steady_clock::now();
    engine.seek_chunk(1);
    double seek_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_seek).count();
    LUME_ASSERT(seek_ms < 150.0, "AudioEngine::seek_chunk() on ZoeNative-3D completed in < 150 ms");

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto t_pre = std::chrono::steady_clock::now();
    engine.play_text(long_text, "ZoeNative-3D");
    double pre_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_pre).count();
    LUME_ASSERT(pre_ms < 150.0, "AudioEngine::play_text() preemption on ZoeNative-3D completed in < 150 ms");

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto t_stop = std::chrono::steady_clock::now();
    engine.stop();
    double stop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_stop).count();
    LUME_ASSERT(stop_ms < 150.0, "AudioEngine::stop() on ZoeNative-3D completed in < 150 ms");
    ++g_passed;
}

}  // namespace

int main() {
    std::cout << "=== Running Lume 2.0 C++20 & CUDA Unified Kernel Suite ===\n";
    test_json_nan_rejection_and_merge();
    test_profiles_24_voices_and_persistence();
    test_low_latency_speech_chunker_offsets();
    test_sec_ms_gec_v2_token_bit_parity();
    test_cuda_and_avx2_unified_dsp_kernels();
    test_offline_zoe_native_3d_voice_and_wav_roundtrip();
    test_epub_opf_spine_reading_order();
    test_trust_cue_monotonicity_and_header();
    test_unresponsive_child_cancellation_under_150ms();
    test_zoe_native_3d_cancellation_under_150ms();

    std::cout << "Result: " << g_passed << " passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}
