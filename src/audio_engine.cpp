#include "lume/audio_engine.hpp"
#include "lume/tts.hpp"

#include <portaudio.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace lume {
namespace {

std::string make_chunk_preview(std::string_view sv) {
    std::string out;
    out.reserve(72);
    for (char c : sv) {
        if (c == '\n' || c == '\r' || c == '\t') {
            if (out.empty() || out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(c);
        }
        if (out.size() >= 64) break;
    }
    if (sv.size() > 64) out += "...";
    return out;
}

}  // namespace

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    shutting_down_.store(true, std::memory_order_release);
    stop();
    if (producer_thread_.joinable()) producer_thread_.join();
    if (monitor_thread_.joinable()) monitor_thread_.join();
    close_portaudio_stream();
    if (pa_initialized_) {
        Pa_Terminate();
        pa_initialized_ = false;
    }
}

void AudioEngine::set_callbacks(PlaybackCallbacks cb) {
    std::lock_guard<std::mutex> lk(mtx_);
    callbacks_ = std::move(cb);
}

bool AudioEngine::ensure_portaudio_stream() {
    if (!pa_initialized_) {
#if defined(__linux__) || defined(__APPLE__)
        int saved_err = ::dup(STDERR_FILENO);
        int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        PaError init_rc = Pa_Initialize();
        if (saved_err >= 0) {
            ::dup2(saved_err, STDERR_FILENO);
            ::close(saved_err);
        }
#else
        PaError init_rc = Pa_Initialize();
#endif
        if (init_rc != paNoError) {
            return false;
        }
        pa_initialized_ = true;
    }
    if (pa_stream_) {
        if (Pa_IsStreamActive(pa_stream_) == 1) return true;
        Pa_StopStream(pa_stream_);
        if (Pa_StartStream(pa_stream_) == paNoError) return true;
        Pa_CloseStream(pa_stream_);
        pa_stream_ = nullptr;
    }

    PaStream* raw = nullptr;
    PaError err = Pa_OpenDefaultStream(
        &raw,
        0,
        2,
        paFloat32,
        static_cast<double>(kStudioSampleRate),
        256,
        reinterpret_cast<PaStreamCallback*>(&AudioEngine::pa_stream_callback),
        this);
    if (err != paNoError || !raw) {
        return false;
    }
    if (Pa_StartStream(raw) != paNoError) {
        Pa_CloseStream(raw);
        return false;
    }
    pa_stream_ = raw;
    return true;
}

void AudioEngine::close_portaudio_stream() noexcept {
    if (pa_stream_) {
        Pa_AbortStream(pa_stream_);
        Pa_CloseStream(pa_stream_);
        pa_stream_ = nullptr;
    }
}

int AudioEngine::pa_stream_callback(
    const void* /*input*/,
    void* output,
    unsigned long frame_count,
    const void* /*time_info*/,
    unsigned long /*status_flags*/,
    void* user_data) {
    auto* self = static_cast<AudioEngine*>(user_data);
    return self->render_audio_callback(static_cast<float*>(output), static_cast<size_t>(frame_count));
}

int AudioEngine::render_audio_callback(float* out_lr, size_t frame_count) noexcept {
    std::memset(out_lr, 0, frame_count * 2 * sizeof(float));

    if (!playing_.load(std::memory_order_acquire) || paused_.load(std::memory_order_acquire)) {
        return paContinue;
    }

    const uint64_t active_gen = generation_.load(std::memory_order_acquire);
    size_t written = 0;
    PlaybackCallbacks cb_copy;
    bool emit_chunk_cb = false;
    ReadyChunk started_meta{};
    bool notify_finished = false;

    {
        std::unique_lock<std::mutex> lk(mtx_, std::try_to_lock);
        if (!lk.owns_lock()) {
            return paContinue;
        }

        while (written < frame_count) {
            if (!has_current_chunk_) {
                if (ready_queue_.empty()) {
                    break;
                }
                ReadyChunk nxt = std::move(ready_queue_.front());
                ready_queue_.pop_front();
                cv_producer_.notify_all();

                if (nxt.generation != active_gen) {
                    continue;
                }
                if (nxt.is_end_sentinel) {
                    stream_reached_end_ = true;
                    playing_.store(false, std::memory_order_release);
                    notify_finished = true;
                    cb_copy = callbacks_;
                    cv_done_.notify_all();
                    break;
                }
                current_playing_ = std::move(nxt);
                current_frame_cursor_ = 0;
                has_current_chunk_ = true;
                active_chunk_idx_.store(current_playing_.chunk_idx, std::memory_order_release);
                started_meta.chunk_idx = current_playing_.chunk_idx;
                started_meta.total_chunks = current_playing_.total_chunks;
                started_meta.abs_start = current_playing_.abs_start;
                started_meta.abs_end = current_playing_.abs_end;
                started_meta.preview = current_playing_.preview;
                cb_copy = callbacks_;
                emit_chunk_cb = true;
            }

            const size_t total_f = current_playing_.audio.frames();
            const size_t avail = (current_frame_cursor_ < total_f) ? (total_f - current_frame_cursor_) : 0;
            const size_t take = std::min(frame_count - written, avail);
            if (take > 0) {
                std::memcpy(
                    out_lr + written * 2,
                    current_playing_.audio.samples.data() + current_frame_cursor_ * 2,
                    take * 2 * sizeof(float));
                current_frame_cursor_ += take;
                written += take;
            }
            if (current_frame_cursor_ >= total_f) {
                has_current_chunk_ = false;
            }
        }
    }

    if (written > 0) {
        dsp_.process_interleaved_stereo(out_lr, frame_count);
    }

    if (emit_chunk_cb && cb_copy.on_chunk) {
        cb_copy.on_chunk(
            started_meta.chunk_idx + 1,
            started_meta.total_chunks,
            started_meta.preview,
            started_meta.abs_start,
            started_meta.abs_end);
    }
    if (notify_finished && cb_copy.on_done) {
        cb_copy.on_done();
    }
    return paContinue;
}

void AudioEngine::fallback_play_buffer_blocking(StereoBuffer buf, uint64_t gen) {
    if (buf.empty() || generation_.load(std::memory_order_acquire) != gen) return;
    dsp_.process_interleaved_stereo(buf.samples.data(), buf.frames());
    std::vector<uint8_t> wav = encode_wav_pcm16(buf);
#if defined(__linux__) || defined(__APPLE__)
    int pfd[2] = {-1, -1};
    if (::pipe(pfd) != 0) return;
    pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(pfd[0], STDIN_FILENO);
        int dn = ::open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            ::dup2(dn, STDOUT_FILENO);
            ::dup2(dn, STDERR_FILENO);
            ::close(dn);
        }
        ::close(pfd[0]);
        ::close(pfd[1]);
        ::execlp("mpv", "mpv", "--no-video", "--really-quiet", "--cache=no", "-", static_cast<char*>(nullptr));
        ::execlp("aplay", "aplay", "-q", "-", static_cast<char*>(nullptr));
        _exit(127);
    }
    ::close(pfd[0]);
    if (pid > 0) {
        size_t off = 0;
        while (off < wav.size() && generation_.load(std::memory_order_acquire) == gen &&
               !shutting_down_.load(std::memory_order_acquire)) {
            ssize_t n = ::write(pfd[1], wav.data() + off, std::min<size_t>(16384, wav.size() - off));
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
        ::close(pfd[1]);
        int st = 0;
        while (::waitpid(pid, &st, WNOHANG) == 0) {
            if (generation_.load(std::memory_order_acquire) != gen ||
                shutting_down_.load(std::memory_order_acquire)) {
                ::kill(pid, SIGTERM);
                bool reaped = false;
                for (int tries = 0; tries < 4; ++tries) {
                    if (::waitpid(pid, &st, WNOHANG) == pid) {
                        reaped = true;
                        break;
                    }
                    ::usleep(10000);
                }
                if (!reaped) {
                    ::kill(pid, SIGKILL);
                    ::waitpid(pid, &st, 0);
                }
                break;
            }
            ::usleep(15000);
        }
    } else {
        ::close(pfd[1]);
    }
#endif
}

void AudioEngine::start_session_locked(uint64_t gen, size_t start_chunk) {
    ready_queue_.clear();
    has_current_chunk_ = false;
    current_frame_cursor_ = 0;
    stream_reached_end_ = false;
    paused_.store(false, std::memory_order_release);

    const bool use_pa = ensure_portaudio_stream();
    const auto chunks = session_chunks_;
    const std::string voice_id = session_voice_id_;
    const int rate = session_rate_pct_;
    const int pitch = session_pitch_hz_;
    const int vol = session_vol_pct_;
    const size_t base_off = session_base_offset_;
    const size_t total = chunks.size();

    total_chunks_.store(total, std::memory_order_release);
    active_chunk_idx_.store(start_chunk, std::memory_order_release);
    playing_.store(true, std::memory_order_release);

    producer_thread_ = std::thread([this, gen, chunks, start_chunk, total, voice_id, rate, pitch, vol, base_off, use_pa]() {
        try {
            for (size_t idx = start_chunk; idx < total; ++idx) {
                if (generation_.load(std::memory_order_acquire) != gen || shutting_down_.load()) {
                    return;
                }
                auto should_cancel = [this, gen]() -> bool {
                    return generation_.load(std::memory_order_acquire) != gen ||
                           shutting_down_.load(std::memory_order_acquire);
                };
                StereoBuffer pcm = synthesize_chunk_stereo(
                    chunks[idx].text, voice_id, rate, pitch, vol, should_cancel);
                if (generation_.load(std::memory_order_acquire) != gen || shutting_down_.load()) {
                    return;
                }
                if (pcm.empty()) continue;

                if (use_pa) {
                    ReadyChunk rc;
                    rc.generation = gen;
                    rc.chunk_idx = idx;
                    rc.total_chunks = total;
                    rc.abs_start = base_off + chunks[idx].start_byte;
                    rc.abs_end = base_off + chunks[idx].end_byte;
                    rc.preview = make_chunk_preview(chunks[idx].text);
                    rc.audio = std::move(pcm);

                    std::unique_lock<std::mutex> lk(mtx_);
                    cv_producer_.wait(lk, [&]() {
                        return ready_queue_.size() < 3 ||
                               generation_.load(std::memory_order_acquire) != gen ||
                               shutting_down_.load();
                    });
                    if (generation_.load(std::memory_order_acquire) != gen || shutting_down_.load()) {
                        return;
                    }
                    ready_queue_.push_back(std::move(rc));
                } else {
                    PlaybackCallbacks cb;
                    {
                        std::lock_guard<std::mutex> lk(mtx_);
                        cb = callbacks_;
                    }
                    if (cb.on_chunk) {
                        cb.on_chunk(
                            idx + 1, total, make_chunk_preview(chunks[idx].text),
                            base_off + chunks[idx].start_byte, base_off + chunks[idx].end_byte);
                    }
                    fallback_play_buffer_blocking(std::move(pcm), gen);
                }
            }

            if (generation_.load(std::memory_order_acquire) != gen || shutting_down_.load()) {
                return;
            }

            if (use_pa) {
                ReadyChunk sentinel;
                sentinel.generation = gen;
                sentinel.is_end_sentinel = true;
                std::lock_guard<std::mutex> lk(mtx_);
                ready_queue_.push_back(std::move(sentinel));
            } else {
                playing_.store(false, std::memory_order_release);
                PlaybackCallbacks cb;
                {
                    std::lock_guard<std::mutex> lk(mtx_);
                    stream_reached_end_ = true;
                    cb = callbacks_;
                }
                cv_done_.notify_all();
                if (cb.on_done) cb.on_done();
            }
        } catch (const std::exception& ex) {
            if (generation_.load(std::memory_order_acquire) == gen) {
                playing_.store(false, std::memory_order_release);
                PlaybackCallbacks cb;
                {
                    std::lock_guard<std::mutex> lk(mtx_);
                    stream_reached_end_ = true;
                    cb = callbacks_;
                }
                cv_done_.notify_all();
                if (cb.on_error) cb.on_error(ex.what());
            }
        }
    });
}

void AudioEngine::play_text(
    std::string text,
    std::string voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    size_t base_offset,
    size_t start_chunk_index) {
    uint64_t gen = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    cancel_active_tts();
    cv_producer_.notify_all();
    if (producer_thread_.joinable()) {
        producer_thread_.join();
    }

    auto chunks = split_speech_chunks(text, 120, 300);
    if (chunks.empty()) {
        playing_.store(false, std::memory_order_release);
        paused_.store(false, std::memory_order_release);
        PlaybackCallbacks cb;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            cb = callbacks_;
        }
        if (cb.on_done) cb.on_done();
        return;
    }

    start_chunk_index = std::min(start_chunk_index, chunks.size() - 1);
    std::lock_guard<std::mutex> lk(mtx_);
    session_text_ = std::move(text);
    session_chunks_ = std::move(chunks);
    session_voice_id_ = std::move(voice_id);
    session_rate_pct_ = rate_pct;
    session_pitch_hz_ = pitch_hz;
    session_vol_pct_ = volume_pct;
    session_base_offset_ = base_offset;

    start_session_locked(gen, start_chunk_index);
}

void AudioEngine::play_buffer(StereoBuffer buffer, std::string label) {
    uint64_t gen = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    cancel_active_tts();
    cv_producer_.notify_all();
    if (producer_thread_.joinable()) {
        producer_thread_.join();
    }
    if (buffer.empty()) return;

    std::lock_guard<std::mutex> lk(mtx_);
    ready_queue_.clear();
    has_current_chunk_ = false;
    current_frame_cursor_ = 0;
    stream_reached_end_ = false;
    paused_.store(false, std::memory_order_release);
    playing_.store(true, std::memory_order_release);
    total_chunks_.store(1, std::memory_order_release);
    active_chunk_idx_.store(0, std::memory_order_release);

    const bool use_pa = ensure_portaudio_stream();
    if (use_pa) {
        ReadyChunk rc;
        rc.generation = gen;
        rc.chunk_idx = 0;
        rc.total_chunks = 1;
        rc.preview = std::move(label);
        rc.audio = resample_stereo_linear(buffer, kStudioSampleRate);
        ready_queue_.push_back(std::move(rc));

        ReadyChunk sentinel;
        sentinel.generation = gen;
        sentinel.is_end_sentinel = true;
        ready_queue_.push_back(std::move(sentinel));
    } else {
        producer_thread_ = std::thread([this, gen, buf = std::move(buffer)]() mutable {
            fallback_play_buffer_blocking(std::move(buf), gen);
            if (generation_.load(std::memory_order_acquire) == gen) {
                playing_.store(false, std::memory_order_release);
                PlaybackCallbacks cb;
                {
                    std::lock_guard<std::mutex> lk2(mtx_);
                    stream_reached_end_ = true;
                    cb = callbacks_;
                }
                cv_done_.notify_all();
                if (cb.on_done) cb.on_done();
            }
        });
    }
}

void AudioEngine::play_text_blocking(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct) {
    play_text(std::string(text), std::string(voice_id), rate_pct, pitch_hz, volume_pct, 0, 0);
    std::unique_lock<std::mutex> lk(mtx_);
    cv_done_.wait(lk, [&]() {
        return stream_reached_end_ || !playing_.load(std::memory_order_acquire) || shutting_down_.load();
    });
    lk.unlock();
    if (producer_thread_.joinable()) {
        producer_thread_.join();
    }
}

void AudioEngine::pause() noexcept {
    if (playing_.load(std::memory_order_acquire)) {
        paused_.store(true, std::memory_order_release);
    }
}

void AudioEngine::resume() noexcept {
    if (playing_.load(std::memory_order_acquire) && paused_.load(std::memory_order_acquire)) {
        paused_.store(false, std::memory_order_release);
    }
}

void AudioEngine::seek_chunk(size_t chunk_index) {
    uint64_t gen = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    cancel_active_tts();
    cv_producer_.notify_all();
    if (producer_thread_.joinable()) {
        producer_thread_.join();
    }
    std::lock_guard<std::mutex> lk(mtx_);
    if (session_chunks_.empty()) return;
    size_t clamped = std::min(chunk_index, session_chunks_.size() - 1);
    start_session_locked(gen, clamped);
}

void AudioEngine::stop() noexcept {
    generation_.fetch_add(1, std::memory_order_acq_rel);
    cancel_active_tts();
    playing_.store(false, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
    cv_producer_.notify_all();
    if (producer_thread_.joinable()) {
        producer_thread_.join();
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ready_queue_.clear();
        has_current_chunk_ = false;
        current_frame_cursor_ = 0;
        stream_reached_end_ = true;
    }
    cv_done_.notify_all();
}

}  // namespace lume
