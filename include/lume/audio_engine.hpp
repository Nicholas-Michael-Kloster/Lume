#pragma once

#include "lume/dsp.hpp"
#include "lume/profiles.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace lume {

struct PlaybackCallbacks {
    std::function<void(size_t idx_1based, size_t total, std::string preview, size_t abs_start, size_t abs_end)> on_chunk;
    std::function<void()> on_done;
    std::function<void(std::string)> on_error;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] RealtimeStudioDsp& dsp() noexcept { return dsp_; }
    [[nodiscard]] const RealtimeStudioDsp& dsp() const noexcept { return dsp_; }

    void set_callbacks(PlaybackCallbacks cb);

    // Start low-latency chunked TTS streaming with 3-chunk async lookahead prefetch
    void play_text(
        std::string text,
        std::string voice_id,
        int rate_pct = 0,
        int pitch_hz = 0,
        int volume_pct = 0,
        size_t base_offset = 0,
        size_t start_chunk_index = 0);

    // Play a pre-synthesized stereo buffer (e.g., Zoe's 44.1 kHz soprano theme)
    void play_buffer(StereoBuffer buffer, std::string label = "Zoe Soprano Theme");

    // Synchronous blocking playback for CLI ('lume "text"')
    void play_text_blocking(
        std::string_view text,
        std::string_view voice_id,
        int rate_pct,
        int pitch_hz,
        int volume_pct);

    // True sample-exact pause and resume (never loses position in chapter!)
    void pause() noexcept;
    void resume() noexcept;
    [[nodiscard]] bool is_playing() const noexcept { return playing_.load(std::memory_order_acquire); }
    [[nodiscard]] bool is_paused() const noexcept { return paused_.load(std::memory_order_acquire); }

    // Seek immediately to any sentence index in the active text
    void seek_chunk(size_t chunk_index);
    [[nodiscard]] size_t current_chunk_index() const noexcept { return active_chunk_idx_.load(std::memory_order_acquire); }
    [[nodiscard]] size_t total_chunks() const noexcept { return total_chunks_.load(std::memory_order_acquire); }

    void stop() noexcept;

private:
    struct ReadyChunk {
        uint64_t generation = 0;
        size_t chunk_idx = 0;
        size_t total_chunks = 0;
        size_t abs_start = 0;
        size_t abs_end = 0;
        std::string preview;
        StereoBuffer audio;
        bool is_end_sentinel = false;
    };

    bool ensure_portaudio_stream();
    void close_portaudio_stream() noexcept;
    static int pa_stream_callback(
        const void* input,
        void* output,
        unsigned long frame_count,
        const void* time_info,
        unsigned long status_flags,
        void* user_data);
    int render_audio_callback(float* out_lr, size_t frame_count) noexcept;

    void start_session_locked(uint64_t gen, size_t start_chunk);
    void fallback_play_buffer_blocking(StereoBuffer buf, uint64_t gen);

    RealtimeStudioDsp dsp_{kStudioSampleRate};

    bool pa_initialized_ = false;
    void* pa_stream_ = nullptr;

    mutable std::mutex mtx_;
    std::condition_variable cv_producer_;
    std::condition_variable cv_done_;

    PlaybackCallbacks callbacks_{};

    std::atomic<uint64_t> generation_{0};
    std::atomic<bool> playing_{false};
    std::atomic<bool> paused_{false};
    std::atomic<size_t> active_chunk_idx_{0};
    std::atomic<size_t> total_chunks_{0};

    // Session parameters retained so seek_chunk() and resume() work seamlessly
    std::string session_text_;
    std::vector<SpeechChunk> session_chunks_;
    std::string session_voice_id_;
    int session_rate_pct_ = 0;
    int session_pitch_hz_ = 0;
    int session_vol_pct_ = 0;
    size_t session_base_offset_ = 0;

    std::deque<ReadyChunk> ready_queue_;
    ReadyChunk current_playing_{};
    size_t current_frame_cursor_ = 0;
    bool has_current_chunk_ = false;
    bool stream_reached_end_ = false;

    std::thread producer_thread_;
    std::thread monitor_thread_;
    std::atomic<bool> shutting_down_{false};
};

}  // namespace lume
