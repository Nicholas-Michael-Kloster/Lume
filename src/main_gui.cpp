#include "lume/audio_engine.hpp"
#include "lume/book_loader.hpp"
#include "lume/cuda_dsp.hpp"
#include "lume/dsp.hpp"
#include "lume/profiles.hpp"
#include "lume/tts.hpp"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#ifdef None
#undef None
#endif
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

// ── Dynamic Cairo + Pango-Cairo C ABI Table (zero compile-time -dev header dependency) ──

struct cairo_surface_t;
struct cairo_t;
struct cairo_pattern_t;
struct PangoLayout;
struct PangoFontDescription;

constexpr int CAIRO_FORMAT_ARGB32 = 0;
constexpr int CAIRO_LINE_CAP_ROUND = 1;
constexpr int CAIRO_LINE_JOIN_ROUND = 1;
constexpr int PANGO_SCALE = 1024;
constexpr int PANGO_WRAP_WORD_CHAR = 2;
constexpr int PANGO_ELLIPSIZE_END = 3;

struct CairoPangoApi {
    void* cairo_lib = nullptr;
    void* pango_lib = nullptr;
    void* pangocairo_lib = nullptr;
    void* gobj_lib = nullptr;

    cairo_surface_t* (*cairo_xlib_surface_create)(Display*, Drawable, Visual*, int, int) = nullptr;
    void (*cairo_xlib_surface_set_size)(cairo_surface_t*, int, int) = nullptr;
    cairo_surface_t* (*cairo_image_surface_create)(int, int, int) = nullptr;
    int (*cairo_surface_write_to_png)(cairo_surface_t*, const char*) = nullptr;
    void (*cairo_surface_destroy)(cairo_surface_t*) = nullptr;
    void (*cairo_surface_flush)(cairo_surface_t*) = nullptr;

    cairo_t* (*cairo_create)(cairo_surface_t*) = nullptr;
    void (*cairo_destroy)(cairo_t*) = nullptr;
    void (*cairo_save)(cairo_t*) = nullptr;
    void (*cairo_restore)(cairo_t*) = nullptr;
    void (*cairo_set_source_rgb)(cairo_t*, double, double, double) = nullptr;
    void (*cairo_set_source_rgba)(cairo_t*, double, double, double, double) = nullptr;
    void (*cairo_set_source_surface)(cairo_t*, cairo_surface_t*, double, double) = nullptr;
    void (*cairo_set_source)(cairo_t*, cairo_pattern_t*) = nullptr;
    void (*cairo_rectangle)(cairo_t*, double, double, double, double) = nullptr;
    void (*cairo_arc)(cairo_t*, double, double, double, double, double) = nullptr;
    void (*cairo_move_to)(cairo_t*, double, double) = nullptr;
    void (*cairo_line_to)(cairo_t*, double, double) = nullptr;
    void (*cairo_curve_to)(cairo_t*, double, double, double, double, double, double) = nullptr;
    void (*cairo_close_path)(cairo_t*) = nullptr;
    void (*cairo_new_path)(cairo_t*) = nullptr;
    void (*cairo_fill)(cairo_t*) = nullptr;
    void (*cairo_fill_preserve)(cairo_t*) = nullptr;
    void (*cairo_stroke)(cairo_t*) = nullptr;
    void (*cairo_clip)(cairo_t*) = nullptr;
    void (*cairo_paint)(cairo_t*) = nullptr;
    void (*cairo_set_line_width)(cairo_t*, double) = nullptr;
    void (*cairo_set_line_cap)(cairo_t*, int) = nullptr;
    void (*cairo_set_line_join)(cairo_t*, int) = nullptr;
    void (*cairo_set_dash)(cairo_t*, const double*, int, double) = nullptr;

    cairo_pattern_t* (*cairo_pattern_create_linear)(double, double, double, double) = nullptr;
    void (*cairo_pattern_add_color_stop_rgba)(cairo_pattern_t*, double, double, double, double, double) = nullptr;
    void (*cairo_pattern_destroy)(cairo_pattern_t*) = nullptr;

    PangoFontDescription* (*pango_font_description_from_string)(const char*) = nullptr;
    void (*pango_font_description_free)(PangoFontDescription*) = nullptr;
    void (*pango_layout_set_text)(PangoLayout*, const char*, int) = nullptr;
    void (*pango_layout_set_font_description)(PangoLayout*, const PangoFontDescription*) = nullptr;
    void (*pango_layout_set_width)(PangoLayout*, int) = nullptr;
    void (*pango_layout_set_wrap)(PangoLayout*, int) = nullptr;
    void (*pango_layout_set_ellipsize)(PangoLayout*, int) = nullptr;
    void (*pango_layout_set_spacing)(PangoLayout*, int) = nullptr;
    void (*pango_layout_get_pixel_size)(PangoLayout*, int*, int*) = nullptr;

    PangoLayout* (*pango_cairo_create_layout)(cairo_t*) = nullptr;
    void (*pango_cairo_show_layout)(cairo_t*, PangoLayout*) = nullptr;
    void (*g_object_unref)(void*) = nullptr;

    bool load() {
        cairo_lib = ::dlopen("libcairo.so.2", RTLD_LAZY | RTLD_LOCAL);
        pango_lib = ::dlopen("libpango-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
        pangocairo_lib = ::dlopen("libpangocairo-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
        gobj_lib = ::dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (!cairo_lib || !pango_lib || !pangocairo_lib || !gobj_lib) return false;

        auto sym = [](void* h, const char* name, auto& dst) -> bool {
            void* p = ::dlsym(h, name);
            if (!p) return false;
            dst = reinterpret_cast<std::decay_t<decltype(dst)>>(p);
            return true;
        };

        return sym(cairo_lib, "cairo_xlib_surface_create", cairo_xlib_surface_create) &&
               sym(cairo_lib, "cairo_xlib_surface_set_size", cairo_xlib_surface_set_size) &&
               sym(cairo_lib, "cairo_image_surface_create", cairo_image_surface_create) &&
               sym(cairo_lib, "cairo_surface_write_to_png", cairo_surface_write_to_png) &&
               sym(cairo_lib, "cairo_surface_destroy", cairo_surface_destroy) &&
               sym(cairo_lib, "cairo_surface_flush", cairo_surface_flush) &&
               sym(cairo_lib, "cairo_create", cairo_create) &&
               sym(cairo_lib, "cairo_destroy", cairo_destroy) &&
               sym(cairo_lib, "cairo_save", cairo_save) &&
               sym(cairo_lib, "cairo_restore", cairo_restore) &&
               sym(cairo_lib, "cairo_set_source_rgb", cairo_set_source_rgb) &&
               sym(cairo_lib, "cairo_set_source_rgba", cairo_set_source_rgba) &&
               sym(cairo_lib, "cairo_set_source_surface", cairo_set_source_surface) &&
               sym(cairo_lib, "cairo_set_source", cairo_set_source) &&
               sym(cairo_lib, "cairo_rectangle", cairo_rectangle) &&
               sym(cairo_lib, "cairo_arc", cairo_arc) &&
               sym(cairo_lib, "cairo_move_to", cairo_move_to) &&
               sym(cairo_lib, "cairo_line_to", cairo_line_to) &&
               sym(cairo_lib, "cairo_curve_to", cairo_curve_to) &&
               sym(cairo_lib, "cairo_close_path", cairo_close_path) &&
               sym(cairo_lib, "cairo_new_path", cairo_new_path) &&
               sym(cairo_lib, "cairo_fill", cairo_fill) &&
               sym(cairo_lib, "cairo_fill_preserve", cairo_fill_preserve) &&
               sym(cairo_lib, "cairo_stroke", cairo_stroke) &&
               sym(cairo_lib, "cairo_clip", cairo_clip) &&
               sym(cairo_lib, "cairo_paint", cairo_paint) &&
               sym(cairo_lib, "cairo_set_line_width", cairo_set_line_width) &&
               sym(cairo_lib, "cairo_set_line_cap", cairo_set_line_cap) &&
               sym(cairo_lib, "cairo_set_line_join", cairo_set_line_join) &&
               sym(cairo_lib, "cairo_set_dash", cairo_set_dash) &&
               sym(cairo_lib, "cairo_pattern_create_linear", cairo_pattern_create_linear) &&
               sym(cairo_lib, "cairo_pattern_add_color_stop_rgba", cairo_pattern_add_color_stop_rgba) &&
               sym(cairo_lib, "cairo_pattern_destroy", cairo_pattern_destroy) &&
               sym(pango_lib, "pango_font_description_from_string", pango_font_description_from_string) &&
               sym(pango_lib, "pango_font_description_free", pango_font_description_free) &&
               sym(pango_lib, "pango_layout_set_text", pango_layout_set_text) &&
               sym(pango_lib, "pango_layout_set_font_description", pango_layout_set_font_description) &&
               sym(pango_lib, "pango_layout_set_width", pango_layout_set_width) &&
               sym(pango_lib, "pango_layout_set_wrap", pango_layout_set_wrap) &&
               sym(pango_lib, "pango_layout_set_ellipsize", pango_layout_set_ellipsize) &&
               sym(pango_lib, "pango_layout_set_spacing", pango_layout_set_spacing) &&
               sym(pango_lib, "pango_layout_get_pixel_size", pango_layout_get_pixel_size) &&
               sym(pangocairo_lib, "pango_cairo_create_layout", pango_cairo_create_layout) &&
               sym(pangocairo_lib, "pango_cairo_show_layout", pango_cairo_show_layout) &&
               sym(gobj_lib, "g_object_unref", g_object_unref);
    }
};

struct Color {
    double r, g, b, a;
};

constexpr Color hex_rgb(uint32_t hex, double alpha = 1.0) noexcept {
    return {
        ((hex >> 16U) & 0xFFU) / 255.0,
        ((hex >> 8U) & 0xFFU) / 255.0,
        (hex & 0xFFU) / 255.0,
        alpha,
    };
}

// Studio Midnight-Ruby WCAG >= 4.5:1 Palette
constexpr Color kBg        = hex_rgb(0x111322);
constexpr Color kBgHeader  = hex_rgb(0x0c0e1a);
constexpr Color kBgCard    = hex_rgb(0x191c30);
constexpr Color kBgInput   = hex_rgb(0x222640);
constexpr Color kBgHover   = hex_rgb(0x2d3354);
constexpr Color kBgPlot    = hex_rgb(0x0d0f1c);
constexpr Color kBorder    = hex_rgb(0x2a3050);
constexpr Color kFg        = hex_rgb(0xf2f4fc);
constexpr Color kFgMuted   = hex_rgb(0x9ba3c7);
constexpr Color kAccent    = hex_rgb(0xf35670);
constexpr Color kAccentHov = hex_rgb(0xff6b84);
constexpr Color kIndigo    = hex_rgb(0x6c8cff);
constexpr Color kPurple    = hex_rgb(0xc084fc);
constexpr Color kEmerald   = hex_rgb(0x1f6f54);
constexpr Color kSpeakHl   = hex_rgb(0x28325e);
constexpr Color kWhite     = hex_rgb(0xffffff);

constexpr const char* kPlaceholderText =
    "Paste or type text here, or click Open Book (.txt, .md, .epub, .pdf) to begin reading aloud with sub-second startup and real-time 5-band equalization.";

constexpr std::array<const char*, 4> kAuditionLines{{
    "Good evening. Starlight gathers gently over the quiet hills while our story begins.",
    "Precision and warmth together turn plain text into an effortless midnight broadcast.",
    "Notice the velvet room air, the crisp articulation, and the smooth studio presence.",
    "Every voice can be sculpted, saved, and shared right inside Lume Studio.",
}};

struct Rect {
    double x = 0, y = 0, w = 0, h = 0;
    [[nodiscard]] bool contains(double px, double py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

std::string run_cmd_capture(const std::vector<std::string>& argv) {
    int pfd[2] = {-1, -1};
    if (::pipe(pfd) != 0) return {};
    pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(pfd[1], STDOUT_FILENO);
        int dn = ::open("/dev/null", O_WRONLY);
        if (dn >= 0) { ::dup2(dn, STDERR_FILENO); ::close(dn); }
        ::close(pfd[0]); ::close(pfd[1]);
        std::vector<char*> args;
        for (const auto& s : argv) args.push_back(const_cast<char*>(s.c_str()));
        args.push_back(nullptr);
        ::execvp(args[0], args.data());
        _exit(127);
    }
    ::close(pfd[1]);
    std::string out;
    if (pid > 0) {
        char buf[4096];
        while (true) {
            ssize_t n = ::read(pfd[0], buf, sizeof(buf));
            if (n <= 0) break;
            out.append(buf, static_cast<size_t>(n));
        }
        ::close(pfd[0]);
        int st = 0;
        ::waitpid(pid, &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return {};
    } else {
        ::close(pfd[0]);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::string read_system_clipboard() {
    for (const auto& cmd : std::vector<std::vector<std::string>>{
             {"xclip", "-o", "-selection", "clipboard"},
             {"wl-paste", "--no-newline"},
             {"xsel", "--clipboard", "--output"},
             {"xclip", "-o", "-selection", "primary"},
         }) {
        std::string s = run_cmd_capture(cmd);
        if (!s.empty()) return s;
    }
    return {};
}

std::string to_lower_gui(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

void utf8_pop_back(std::string& s) {
    if (s.empty()) return;
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0U) == 0x80U) {
        s.pop_back();
    }
    if (!s.empty()) s.pop_back();
}

// ── Native C++20 Lume Studio Application ─────────────────────────────────────

class LumeStudioGui {
public:
    LumeStudioGui() {
        if (!api_.load()) {
            throw std::runtime_error("Could not load libcairo.so.2 / libpangocairo-1.0.so.0");
        }
        wakeup_fd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        backend_info_ = lume::query_compute_backend();

        init_voices_and_state();
        wire_audio_callbacks();
    }

    ~LumeStudioGui() {
        engine_.stop();
        preview_engine_.stop();
        close_x11();
        if (wakeup_fd_ >= 0) ::close(wakeup_fd_);
    }

    void open_book_on_start(const std::string& path) {
        load_book_path(path);
    }

    void set_mode(bool studio) {
        studio_mode_ = studio;
        dropdown_open_ = DropdownKind::None;
    }

    // Render offscreen PNGs for deterministic verification & screenshot testing
    bool render_headless_screenshots(const std::string& reader_png, const std::string& studio_png) {
        width_ = 1040;
        height_ = 720;
        if (!has_user_text_) {
            set_editor_text(
                "Chapter 1. The Geometry of Low-Latency Voice\n\n"
                "Starlight gathers gently over the quiet hills while Lume 2.0 synthesizes the opening sentence "
                "in under four hundred milliseconds. Subsequent sentences stream ahead through a lock-free C++20 "
                "prefetch queue while the real-time five-band biquad equalizer shapes warmth, body, presence, and air.\n\n"
                "Click any sentence while listening to jump directly to that thought, or pause and resume at the exact syllable.");
            rebuild_reader_chunks();
            active_speak_chunk_ = 0;
            progress_pct_ = 34.0;
            status_text_ = "Speaking 1/3 · Starlight gathers gently over the quiet hills...";
        }

        auto save_view = [&](bool studio, const std::string& out_path) -> bool {
            studio_mode_ = studio;
            cairo_surface_t* surf = api_.cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width_, height_);
            if (!surf) return false;
            cairo_t* cr = api_.cairo_create(surf);
            draw_frame(cr);
            api_.cairo_surface_flush(surf);
            int rc = api_.cairo_surface_write_to_png(surf, out_path.c_str());
            api_.cairo_destroy(cr);
            api_.cairo_surface_destroy(surf);
            return rc == 0;
        };

        bool ok1 = reader_png.empty() || save_view(false, reader_png);
        bool ok2 = studio_png.empty() || save_view(true, studio_png);
        return ok1 && ok2;
    }

    int run_x11_loop(int auto_quit_ms = 0) {
        display_ = XOpenDisplay(nullptr);
        if (!display_) {
            std::cerr << "lume-gui: cannot connect to X11 display (check DISPLAY).\n";
            return 1;
        }
        screen_ = DefaultScreen(display_);
        Window root = RootWindow(display_, screen_);
        width_ = 1040;
        height_ = 720;

        XSetWindowAttributes swa{};
        swa.background_pixel = 0x111322;
        swa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                         PointerMotionMask | StructureNotifyMask | FocusChangeMask;

        window_ = XCreateWindow(
            display_, root, 120, 80,
            static_cast<unsigned int>(width_), static_cast<unsigned int>(height_),
            0, CopyFromParent, InputOutput, CopyFromParent,
            CWBackPixel | CWEventMask, &swa);

        setup_x11_window_metadata();
        XMapWindow(display_, window_);

        win_surface_ = api_.cairo_xlib_surface_create(
            display_, window_, DefaultVisual(display_, screen_), width_, height_);
        XFlush(display_);

        bool running = true;
        int x11_fd = ConnectionNumber(display_);
        int elapsed_ms = 0;

        while (running) {
            drain_ui_events();

            while (XPending(display_) > 0) {
                XEvent ev;
                XNextEvent(display_, &ev);
                if (!handle_x11_event(ev)) {
                    running = false;
                    break;
                }
            }
            if (!running) break;

            if (needs_redraw_) {
                paint_x11();
                needs_redraw_ = false;
            }

            bool animating = engine_.is_playing() || preview_engine_.is_playing();
            int timeout_ms = animating ? 16 : (auto_quit_ms > 0 ? 40 : -1);
            if (auto_quit_ms > 0 && elapsed_ms >= auto_quit_ms) {
                break;
            }

            struct pollfd pfds[2] = {
                {x11_fd, POLLIN, 0},
                {wakeup_fd_, POLLIN, 0},
            };
            int rc = ::poll(pfds, 2, timeout_ms);
            if (rc > 0 && (pfds[1].revents & POLLIN)) {
                uint64_t val = 0;
                while (::read(wakeup_fd_, &val, sizeof(val)) > 0) {}
                needs_redraw_ = true;
            }
            if (animating) {
                needs_redraw_ = true;
            }
            if (auto_quit_ms > 0) {
                elapsed_ms += (timeout_ms > 0 ? timeout_ms : 40);
            }
        }

        engine_.stop();
        preview_engine_.stop();
        return 0;
    }

private:
    enum class DropdownKind { None, Voice, Speed, Fx, Chapter, EqCurve };
    enum class FocusField { Editor, StudioSearch, LibrarySearch, PresetName };
    enum class DragTarget { None, EqCanvas, EqSlider0, EqSlider1, EqSlider2, EqSlider3, EqSlider4, Pitch, Pace, Volume };

    struct VoiceOption {
        std::string label;
        std::string voice_id;
        std::string gender;
        bool is_custom = false;
        std::string custom_name;
    };

    struct ButtonHit {
        std::string id;
        Rect rect;
        std::function<void()> action;
    };

    struct SentenceHit {
        size_t chunk_idx;
        Rect rect;
    };

    struct UiEvent {
        enum Type { Chunk, Done, Error, PreviewDone, PreviewError } type;
        size_t idx = 0;
        size_t total = 0;
        std::string text;
        size_t abs_start = 0;
        size_t abs_end = 0;
    };

    CairoPangoApi api_{};
    lume::ComputeBackendInfo backend_info_{};
    lume::ProfileStore store_{};
    lume::ProgressStore progress_{};
    lume::AudioEngine engine_{};
    lume::AudioEngine preview_engine_{};

    Display* display_ = nullptr;
    int screen_ = 0;
    Window window_ = 0;
    Atom wm_delete_ = 0;
    cairo_surface_t* win_surface_ = nullptr;
    int width_ = 1040;
    int height_ = 720;
    int wakeup_fd_ = -1;
    bool needs_redraw_ = true;

    std::mutex ev_mtx_;
    std::deque<UiEvent> ev_queue_;

    // Studio / Reader application state
    bool studio_mode_ = false;
    bool library_modal_open_ = false;
    bool preset_modal_open_ = false;
    DropdownKind dropdown_open_ = DropdownKind::None;
    Rect dropdown_anchor_{};
    std::vector<std::string> dropdown_items_;
    std::function<void(int)> dropdown_on_pick_;
    int dropdown_scroll_ = 0;

    FocusField focus_field_ = FocusField::Editor;
    DragTarget drag_target_ = DragTarget::None;
    int drag_eq_band_ = -1;
    int hover_eq_band_ = -1;
    double mouse_x_ = -1.0, mouse_y_ = -1.0;

    std::vector<lume::VoiceInfo> raw_voices_;
    std::vector<VoiceOption> all_voice_opts_;
    std::vector<VoiceOption> filtered_voice_opts_;
    int selected_voice_idx_ = 0;

    bool fx_enabled_ = true;
    lume::VoiceProfile active_tuning_{};
    int reader_speed_offset_pct_ = 0;
    std::string reader_speed_label_ = "+0%";
    std::string status_text_ = "Ready";
    std::string studio_status_text_ = "Ready";
    double progress_pct_ = 0.0;
    size_t audition_idx_ = 0;
    std::string last_audition_line_ = kAuditionLines[0];

    std::string studio_search_query_;
    bool female_only_ = false;

    // Editor & live sentence state
    bool has_user_text_ = false;
    std::string editor_text_;
    std::vector<lume::SpeechChunk> reader_chunks_;
    std::optional<size_t> active_speak_chunk_;
    double reader_scroll_y_ = 0.0;
    double reader_content_h_ = 0.0;

    // Book & library state
    std::string book_path_;
    std::vector<lume::BookChapter> chapters_;
    int chapter_idx_ = 0;
    std::vector<lume::LibraryEntry> library_all_;
    std::vector<lume::LibraryEntry> library_filtered_;
    std::string library_query_;
    int library_selected_ = 0;
    int library_scroll_ = 0;
    std::string preset_name_input_;

    // Frame hitboxes populated during draw_frame()
    std::vector<ButtonHit> buttons_;
    std::vector<SentenceHit> sentence_hits_;
    Rect eq_canvas_rect_{};
    std::array<Rect, lume::kNumEqBands> eq_slider_rects_{};
    Rect pitch_slider_rect_{};
    Rect pace_slider_rect_{};
    Rect vol_slider_rect_{};
    Rect bookmark_strip_rect_{};
    Rect reader_card_rect_{};
    Rect studio_search_rect_{};
    Rect library_list_rect_{};
    std::vector<Rect> dropdown_item_rects_;

    void post_ui_event(UiEvent ev) {
        {
            std::lock_guard<std::mutex> lk(ev_mtx_);
            ev_queue_.push_back(std::move(ev));
        }
        if (wakeup_fd_ >= 0) {
            uint64_t one = 1;
            if (::write(wakeup_fd_, &one, sizeof(one)) < 0) {}
        }
    }

    void wire_audio_callbacks() {
        lume::PlaybackCallbacks cb;
        cb.on_chunk = [this](size_t idx1, size_t total, std::string preview, size_t s, size_t e) {
            post_ui_event(UiEvent{UiEvent::Chunk, idx1, total, std::move(preview), s, e});
        };
        cb.on_done = [this]() {
            post_ui_event(UiEvent{UiEvent::Done, 0, 0, "", 0, 0});
        };
        cb.on_error = [this](std::string msg) {
            post_ui_event(UiEvent{UiEvent::Error, 0, 0, std::move(msg), 0, 0});
        };
        engine_.set_callbacks(std::move(cb));

        lume::PlaybackCallbacks pcb;
        pcb.on_done = [this]() { post_ui_event(UiEvent{UiEvent::PreviewDone, 0, 0, "", 0, 0}); };
        pcb.on_error = [this](std::string msg) {
            post_ui_event(UiEvent{UiEvent::PreviewError, 0, 0, std::move(msg), 0, 0});
        };
        preview_engine_.set_callbacks(std::move(pcb));
    }

    void drain_ui_events() {
        std::deque<UiEvent> local;
        {
            std::lock_guard<std::mutex> lk(ev_mtx_);
            local.swap(ev_queue_);
        }
        for (const auto& ev : local) {
            needs_redraw_ = true;
            switch (ev.type) {
                case UiEvent::Chunk:
                    active_speak_chunk_ = (ev.idx > 0) ? std::optional<size_t>(ev.idx - 1) : std::nullopt;
                    progress_pct_ = (ev.total > 0) ? (100.0 * static_cast<double>(ev.idx) / static_cast<double>(ev.total)) : 0.0;
                    status_text_ = "Speaking " + std::to_string(ev.idx) + "/" + std::to_string(ev.total) + "  |  " + ev.text;
                    break;
                case UiEvent::Done:
                    active_speak_chunk_.reset();
                    if (!chapters_.empty() && chapter_idx_ + 1 < static_cast<int>(chapters_.size())) {
                        select_chapter(chapter_idx_ + 1);
                        start_playback_from(0);
                    } else {
                        progress_pct_ = 0.0;
                        status_text_ = chapters_.empty() ? "Done" : "Book complete";
                    }
                    break;
                case UiEvent::Error:
                    active_speak_chunk_.reset();
                    status_text_ = "Error: " + ev.text;
                    break;
                case UiEvent::PreviewDone:
                    studio_status_text_ = "Ready";
                    break;
                case UiEvent::PreviewError:
                    studio_status_text_ = "Error: " + ev.text;
                    break;
            }
        }
    }

    void init_voices_and_state() {
        raw_voices_ = lume::list_available_voices();
        rebuild_voice_options(false);
        sync_dsp_from_tuning();
    }

    void rebuild_voice_options(bool keep_current) {
        std::string prev_label = (keep_current && selected_voice_idx_ < static_cast<int>(filtered_voice_opts_.size()))
            ? filtered_voice_opts_[selected_voice_idx_].label
            : "";

        all_voice_opts_.clear();
        auto disp_names = store_.get_display_names();
        std::string pref_id = store_.preferred_voice_id();

        std::optional<VoiceOption> pref_opt;
        std::vector<VoiceOption> natives;
        std::vector<VoiceOption> neurals;

        for (const auto& v : raw_voices_) {
            std::string disp = v.friendly_name;
            auto dit = disp_names.find(v.short_name);
            if (dit != disp_names.end()) disp = dit->second;
            std::string lbl = v.is_native
                ? ("* " + disp)
                : ((v.short_name == pref_id ? "* " : "") + disp + " (" + v.locale + ")");

            VoiceOption opt{lbl, v.short_name, v.gender, false, ""};
            if (v.short_name == pref_id && !pref_opt) {
                pref_opt = opt;
            } else if (v.is_native) {
                natives.push_back(std::move(opt));
            } else {
                neurals.push_back(std::move(opt));
            }
        }

        if (pref_opt) all_voice_opts_.push_back(*pref_opt);
        for (auto& n : natives) all_voice_opts_.push_back(std::move(n));
        for (const auto& [cname, cprof] : store_.list_custom_profiles()) {
            all_voice_opts_.push_back(VoiceOption{
                "+ " + cname + " (Preset)",
                cprof.voice_id,
                "Female",
                true,
                cname,
            });
        }
        for (auto& n : neurals) all_voice_opts_.push_back(std::move(n));

        apply_voice_filter(prev_label);
    }

    void apply_voice_filter(const std::string& preferred_label = "") {
        std::string q = to_lower_gui(studio_search_query_);
        filtered_voice_opts_.clear();
        for (const auto& opt : all_voice_opts_) {
            if (female_only_ && opt.gender != "Female") continue;
            if (!q.empty() && to_lower_gui(opt.label).find(q) == std::string::npos &&
                to_lower_gui(opt.voice_id).find(q) == std::string::npos) {
                continue;
            }
            filtered_voice_opts_.push_back(opt);
        }
        if (filtered_voice_opts_.empty() && !all_voice_opts_.empty()) {
            filtered_voice_opts_.push_back(all_voice_opts_.front());
        }

        selected_voice_idx_ = 0;
        if (!preferred_label.empty()) {
            for (size_t i = 0; i < filtered_voice_opts_.size(); ++i) {
                if (filtered_voice_opts_[i].label == preferred_label) {
                    selected_voice_idx_ = static_cast<int>(i);
                    break;
                }
            }
        }
        load_selected_voice_profile();
        status_text_ = "Ready  |  " + std::to_string(all_voice_opts_.size()) + " voices";
    }

    const VoiceOption& current_voice_opt() const {
        static const VoiceOption kFallback{"* Zoe x Natasha (Native 3D)", "ZoeNatasha-3D", "Female", false, ""};
        if (filtered_voice_opts_.empty()) return kFallback;
        int idx = std::clamp(selected_voice_idx_, 0, static_cast<int>(filtered_voice_opts_.size()) - 1);
        return filtered_voice_opts_[static_cast<size_t>(idx)];
    }

    void load_selected_voice_profile() {
        const auto& opt = current_voice_opt();
        if (opt.is_custom && !opt.custom_name.empty()) {
            if (auto cp = store_.get_custom_profile(opt.custom_name)) {
                active_tuning_ = *cp;
            }
        } else {
            active_tuning_ = store_.get_voice_profile(opt.voice_id, true);
        }
        sync_dsp_from_tuning();
    }

    void sync_dsp_from_tuning() {
        engine_.dsp().set_enabled(fx_enabled_);
        engine_.dsp().set_eq(active_tuning_.eq);
        engine_.dsp().set_effect(active_tuning_.effect);
        engine_.dsp().set_volume_pct(active_tuning_.volume_pct);

        preview_engine_.dsp().set_enabled(fx_enabled_);
        preview_engine_.dsp().set_eq(active_tuning_.eq);
        preview_engine_.dsp().set_effect(active_tuning_.effect);
        preview_engine_.dsp().set_volume_pct(active_tuning_.volume_pct);
    }

    void set_editor_text(std::string txt) {
        editor_text_ = std::move(txt);
        has_user_text_ = !editor_text_.empty();
        reader_scroll_y_ = 0.0;
        rebuild_reader_chunks();
    }

    void rebuild_reader_chunks() {
        if (!has_user_text_ || editor_text_.empty()) {
            reader_chunks_.clear();
        } else {
            reader_chunks_ = lume::split_speech_chunks(editor_text_, 120, 300);
        }
    }

    void toggle_play_pause() {
        preview_engine_.stop();
        if (engine_.is_playing()) {
            if (engine_.is_paused()) {
                engine_.resume();
                status_text_ = "Resumed playback";
            } else {
                engine_.pause();
                size_t cur = engine_.current_chunk_index() + 1;
                size_t tot = std::max<size_t>(1, engine_.total_chunks());
                status_text_ = "Paused at " + std::to_string(cur) + "/" + std::to_string(tot) + " (press Play to resume)";
            }
            needs_redraw_ = true;
            return;
        }
        start_playback_from(0);
    }

    void start_playback_from(size_t chunk_index) {
        preview_engine_.stop();
        if (!has_user_text_ || editor_text_.empty()) {
            status_text_ = "Paste text or click Open Book first";
            needs_redraw_ = true;
            return;
        }
        rebuild_reader_chunks();
        if (reader_chunks_.empty()) {
            status_text_ = "No readable sentences found";
            needs_redraw_ = true;
            return;
        }
        sync_dsp_from_tuning();
        const auto& opt = current_voice_opt();
        int eff_rate = fx_enabled_
            ? std::clamp(reader_speed_offset_pct_ + active_tuning_.rate_pct, -60, 120)
            : reader_speed_offset_pct_;
        int eff_pitch = fx_enabled_ ? active_tuning_.pitch_hz : 0;

        status_text_ = "Synthesizing lead-in sentence...";
        active_speak_chunk_ = std::min(chunk_index, reader_chunks_.size() - 1);
        engine_.play_text(editor_text_, opt.voice_id, eff_rate, eff_pitch, 0, 0, *active_speak_chunk_);
        needs_redraw_ = true;
    }

    void stop_playback() {
        engine_.stop();
        preview_engine_.stop();
        active_speak_chunk_.reset();
        progress_pct_ = 0.0;
        status_text_ = "Ready";
        needs_redraw_ = true;
    }

    void skip_sentence(int delta) {
        if (reader_chunks_.empty()) return;
        size_t cur = active_speak_chunk_.value_or(engine_.current_chunk_index());
        int next = std::clamp(static_cast<int>(cur) + delta, 0, static_cast<int>(reader_chunks_.size()) - 1);
        if (engine_.is_playing()) {
            active_speak_chunk_ = static_cast<size_t>(next);
            engine_.seek_chunk(static_cast<size_t>(next));
        } else {
            start_playback_from(static_cast<size_t>(next));
        }
    }

    void open_library_modal() {
        studio_mode_ = false;
        dropdown_open_ = DropdownKind::None;
        library_all_ = lume::BookLoader::scan_local_library(progress_.all());
        library_query_.clear();
        filter_library_entries();
        library_modal_open_ = true;
        focus_field_ = FocusField::LibrarySearch;
        needs_redraw_ = true;
    }

    void filter_library_entries() {
        std::string q = to_lower_gui(library_query_);
        library_filtered_.clear();
        for (const auto& e : library_all_) {
            if (q.empty() || to_lower_gui(e.label).find(q) != std::string::npos) {
                library_filtered_.push_back(e);
            }
        }
        library_selected_ = 0;
        library_scroll_ = 0;
    }

    void browse_file_dialog(bool directory) {
        std::vector<std::string> cmd{"zenity", "--file-selection", "--title=Lume - Open Book"};
        if (directory) {
            cmd.emplace_back("--directory");
        } else {
            cmd.emplace_back("--file-filter=Books & Text | *.txt *.md *.epub *.pdf *.html");
            cmd.emplace_back("--file-filter=All files | *");
        }
        std::string chosen = run_cmd_capture(cmd);
        if (!chosen.empty()) {
            library_modal_open_ = false;
            focus_field_ = FocusField::Editor;
            load_book_path(chosen);
        }
    }

    void load_book_path(const std::string& path) {
        if (path.empty()) return;
        stop_playback();
        auto loaded = lume::BookLoader::load(path);
        if (loaded.empty()) {
            status_text_ = "Could not extract chapters from " + std::filesystem::path(path).filename().string();
            needs_redraw_ = true;
            return;
        }
        book_path_ = path;
        chapters_ = std::move(loaded);
        int saved = progress_.get_chapter(path);
        select_chapter(std::clamp(saved, 0, static_cast<int>(chapters_.size()) - 1));
        status_text_ = "Loaded " + std::filesystem::path(path).filename().string() +
                       " (" + std::to_string(chapters_.size()) + " chapters)";
        needs_redraw_ = true;
    }

    void select_chapter(int idx) {
        if (chapters_.empty()) return;
        stop_playback();
        chapter_idx_ = std::clamp(idx, 0, static_cast<int>(chapters_.size()) - 1);
        set_editor_text(chapters_[static_cast<size_t>(chapter_idx_)].text);
        if (!book_path_.empty()) {
            progress_.save_chapter(book_path_, chapter_idx_);
        }
    }

    // ── Studio & EQ Actions ──────────────────────────────────────────────────

    void preview_tuned() {
        engine_.stop();
        last_audition_line_ = kAuditionLines[audition_idx_ % kAuditionLines.size()];
        ++audition_idx_;
        sync_dsp_from_tuning();
        const auto& opt = current_voice_opt();
        int r = fx_enabled_ ? active_tuning_.rate_pct : 0;
        int p = fx_enabled_ ? active_tuning_.pitch_hz : 0;
        studio_status_text_ = fx_enabled_
            ? ("Previewing Tuned (" + active_tuning_.effect + ")...")
            : "Previewing (EQ & FX bypassed)...";
        preview_engine_.play_text(last_audition_line_, opt.voice_id, r, p, 0, 0, 0);
        needs_redraw_ = true;
    }

    void compare_raw() {
        engine_.stop();
        preview_engine_.dsp().set_enabled(false);
        const auto& opt = current_voice_opt();
        studio_status_text_ = "Comparing Raw (0 dB, Dry)...";
        preview_engine_.play_text(last_audition_line_, opt.voice_id, 0, 0, 0, 0, 0);
        needs_redraw_ = true;
    }

    void sing_theme() {
        engine_.stop();
        sync_dsp_from_tuning();
        studio_status_text_ = "Singing Zoe 44.1 kHz 3D soprano theme (" + active_tuning_.effect + ")...";
        auto song = lume::synthesize_zoe_song_theme("zoe", true);
        preview_engine_.play_buffer(std::move(song), "Zoe Soprano Theme");
        needs_redraw_ = true;
    }

    void roll_surprise_me() {
        static std::mt19937 rng{std::random_device{}()};
        std::vector<std::string> fx_keys;
        for (const auto& [k, _] : store_.list_effect_presets()) {
            if (k != "flat") fx_keys.push_back(k);
        }
        std::uniform_real_distribution<double> db_dist(-4.5, 5.5);
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            active_tuning_.eq[i] = std::round(db_dist(rng) * 2.0) / 2.0;
        }
        if (!fx_keys.empty()) {
            active_tuning_.effect = fx_keys[rng() % fx_keys.size()];
        }
        fx_enabled_ = true;
        sync_dsp_from_tuning();
        studio_status_text_ = "Rolled creative EQ + " + active_tuning_.effect + " blend (live!)";
        needs_redraw_ = true;
    }

    // ── Cairo + Pango Vector Drawing Primitives ──────────────────────────────

    void set_color(cairo_t* cr, Color c) {
        api_.cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
    }

    void rounded_rect_path(cairo_t* cr, Rect r, double radius) {
        double rad = std::min({radius, r.w * 0.5, r.h * 0.5});
        constexpr double kDeg = 3.14159265358979323846 / 180.0;
        api_.cairo_new_path(cr);
        api_.cairo_arc(cr, r.x + r.w - rad, r.y + rad, rad, -90 * kDeg, 0 * kDeg);
        api_.cairo_arc(cr, r.x + r.w - rad, r.y + r.h - rad, rad, 0 * kDeg, 90 * kDeg);
        api_.cairo_arc(cr, r.x + rad, r.y + r.h - rad, rad, 90 * kDeg, 180 * kDeg);
        api_.cairo_arc(cr, r.x + rad, r.y + rad, rad, 180 * kDeg, 270 * kDeg);
        api_.cairo_close_path(cr);
    }

    void fill_card(cairo_t* cr, Rect r, Color fill, Color border, double radius = 10.0) {
        rounded_rect_path(cr, r, radius);
        set_color(cr, fill);
        api_.cairo_fill_preserve(cr);
        set_color(cr, border);
        api_.cairo_set_line_width(cr, 1.0);
        api_.cairo_stroke(cr);
    }

    std::pair<int, int> draw_text(
        cairo_t* cr,
        std::string_view text,
        double x,
        double y,
        const char* font_desc_str,
        Color color,
        int max_width_px = -1,
        bool ellipsize = false,
        int line_spacing_px = 3) {
        PangoLayout* layout = api_.pango_cairo_create_layout(cr);
        PangoFontDescription* desc = api_.pango_font_description_from_string(font_desc_str);
        api_.pango_layout_set_font_description(layout, desc);
        api_.pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
        if (max_width_px > 0) {
            api_.pango_layout_set_width(layout, max_width_px * PANGO_SCALE);
            if (ellipsize) {
                api_.pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
            } else {
                api_.pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
                api_.pango_layout_set_spacing(layout, line_spacing_px * PANGO_SCALE);
            }
        }
        int pw = 0, ph = 0;
        api_.pango_layout_get_pixel_size(layout, &pw, &ph);
        api_.cairo_save(cr);
        set_color(cr, color);
        api_.cairo_move_to(cr, x, y);
        api_.pango_cairo_show_layout(cr, layout);
        api_.cairo_restore(cr);

        api_.pango_font_description_free(desc);
        api_.g_object_unref(layout);
        return {pw, ph};
    }

    std::pair<int, int> measure_text(
        cairo_t* cr,
        std::string_view text,
        const char* font_desc_str,
        int max_width_px = -1,
        int line_spacing_px = 3) {
        PangoLayout* layout = api_.pango_cairo_create_layout(cr);
        PangoFontDescription* desc = api_.pango_font_description_from_string(font_desc_str);
        api_.pango_layout_set_font_description(layout, desc);
        api_.pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
        if (max_width_px > 0) {
            api_.pango_layout_set_width(layout, max_width_px * PANGO_SCALE);
            api_.pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
            api_.pango_layout_set_spacing(layout, line_spacing_px * PANGO_SCALE);
        }
        int pw = 0, ph = 0;
        api_.pango_layout_get_pixel_size(layout, &pw, &ph);
        api_.pango_font_description_free(desc);
        api_.g_object_unref(layout);
        return {pw, ph};
    }

    void draw_button(
        cairo_t* cr,
        const std::string& id,
        Rect r,
        std::string_view label,
        Color bg,
        Color fg,
        bool bold,
        std::function<void()> on_click,
        bool register_hit = true) {
        bool hovered = register_hit && dropdown_open_ == DropdownKind::None &&
                       !library_modal_open_ && !preset_modal_open_ && r.contains(mouse_x_, mouse_y_);
        Color eff_bg = hovered
            ? ((std::fabs(bg.r - kAccent.r) < 0.05) ? kAccentHov : kBgHover)
            : bg;
        rounded_rect_path(cr, r, 8.0);
        set_color(cr, eff_bg);
        api_.cairo_fill_preserve(cr);
        set_color(cr, (std::fabs(bg.r - kAccent.r) < 0.05) ? kAccent : kBorder);
        api_.cairo_set_line_width(cr, 1.0);
        api_.cairo_stroke(cr);

        const char* font = bold ? "Sans Bold 10" : "Sans 9.5";
        auto [tw, th] = measure_text(cr, label, font);
        double tx = r.x + std::max(6.0, (r.w - tw) * 0.5);
        double ty = r.y + (r.h - th) * 0.5;
        draw_text(cr, label, tx, ty, font, fg, static_cast<int>(r.w - 10), true);

        if (register_hit) {
            buttons_.push_back(ButtonHit{id, r, std::move(on_click)});
        }
    }

    void draw_lume_gem_emblem(cairo_t* cr, double x, double y, double sz) {
        fill_card(cr, Rect{x, y, sz, sz}, hex_rgb(0x13162b), kAccent, sz * 0.22);
        double s = (sz * 0.80) / 100.0;
        double ox = x + (sz - 100.0 * s) * 0.5;
        double oy = y + (sz - 98.0 * s) * 0.5;
        auto pt = [&](double gx, double gy) -> std::pair<double, double> {
            return {ox + gx * s, oy + gy * s};
        };
        auto poly = [&](std::initializer_list<std::pair<double, double>> pts, Color fill) {
            api_.cairo_new_path(cr);
            bool first = true;
            for (auto [gx, gy] : pts) {
                auto [px, py] = pt(gx, gy);
                if (first) { api_.cairo_move_to(cr, px, py); first = false; }
                else api_.cairo_line_to(cr, px, py);
            }
            api_.cairo_close_path(cr);
            set_color(cr, fill);
            api_.cairo_fill(cr);
        };

        poly({{24, 10}, {76, 10}, {69, 18}, {31, 18}}, hex_rgb(0xF35670));
        poly({{24, 10}, {31, 18}, {19, 35}, {5, 35}}, hex_rgb(0xEB4561));
        poly({{76, 10}, {95, 35}, {81, 35}, {69, 18}}, hex_rgb(0xCF2946));
        poly({{31, 18}, {50, 35}, {19, 35}}, hex_rgb(0xF3879D));
        poly({{31, 18}, {69, 18}, {50, 35}}, hex_rgb(0xFAB2C0));
        poly({{69, 18}, {81, 35}, {50, 35}}, hex_rgb(0xEA637E));
        poly({{5, 35}, {19, 35}, {50, 77}, {50, 92}}, hex_rgb(0xD2314F));
        poly({{81, 35}, {95, 35}, {50, 92}, {50, 77}}, hex_rgb(0xDA3B59));
        poly({{19, 35}, {50, 35}, {50, 77}}, hex_rgb(0xF07B92));
        poly({{50, 35}, {81, 35}, {50, 77}}, hex_rgb(0xE15873));

        // Smiling crown arcs
        set_color(cr, hex_rgb(0x3B242E));
        api_.cairo_set_line_width(cr, std::max(1.4, 2.8 * s));
        api_.cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        auto quad = [&](double x0, double y0, double cx, double cy, double x1, double y1) {
            auto [p0x, p0y] = pt(x0, y0);
            auto [pcx, pcy] = pt(cx, cy);
            auto [p1x, p1y] = pt(x1, y1);
            api_.cairo_new_path(cr);
            api_.cairo_move_to(cr, p0x, p0y);
            api_.cairo_curve_to(
                cr,
                p0x + (2.0 / 3.0) * (pcx - p0x), p0y + (2.0 / 3.0) * (pcy - p0y),
                p1x + (2.0 / 3.0) * (pcx - p1x), p1y + (2.0 / 3.0) * (pcy - p1y),
                p1x, p1y);
            api_.cairo_stroke(cr);
        };
        quad(37.8, 29.4, 41.5, 22.8, 45.2, 29.4);
        quad(54.8, 29.4, 58.5, 22.8, 62.2, 29.4);
        quad(46.9, 31.8, 50.0, 36.4, 53.1, 31.8);
    }

    // ── Complete Frame Layout & Rendering ────────────────────────────────────

    void draw_frame(cairo_t* cr) {
        buttons_.clear();
        sentence_hits_.clear();
        dropdown_item_rects_.clear();

        // Background fill
        api_.cairo_rectangle(cr, 0, 0, width_, height_);
        set_color(cr, kBg);
        api_.cairo_fill(cr);

        // 1. Top Studio Header (62px)
        api_.cairo_rectangle(cr, 0, 0, width_, 62);
        set_color(cr, kBgHeader);
        api_.cairo_fill(cr);
        api_.cairo_move_to(cr, 0, 62.5);
        api_.cairo_line_to(cr, width_, 62.5);
        set_color(cr, kBorder);
        api_.cairo_set_line_width(cr, 1.0);
        api_.cairo_stroke(cr);

        draw_lume_gem_emblem(cr, 18, 11, 40);
        draw_text(cr, "Lume", 68, 11, "Sans Bold 15", kFg);
        draw_text(cr, "C++20 & CUDA Neural Voice Reader  |  5-Band Studio", 68, 34, "Sans 9", kFgMuted);

        // Mode Switcher Pills (Reader | Studio & EQ)
        double pill_w = 218.0;
        double pill_x = width_ - 18.0 - pill_w;
        fill_card(cr, Rect{pill_x, 13, pill_w, 36}, kBgInput, kBorder, 9.0);
        draw_button(
            cr, "tab_reader", Rect{pill_x + 3, 16, 98, 30}, "Reader",
            !studio_mode_ ? kAccent : kBgInput, !studio_mode_ ? kWhite : kFgMuted, true,
            [this]() { studio_mode_ = false; preview_engine_.stop(); dropdown_open_ = DropdownKind::None; });
        draw_button(
            cr, "tab_studio", Rect{pill_x + 104, 16, 111, 30}, "Studio & EQ",
            studio_mode_ ? kAccent : kBgInput, studio_mode_ ? kWhite : kFgMuted, true,
            [this]() { studio_mode_ = true; dropdown_open_ = DropdownKind::None; });

        // Header status label
        double status_max_w = std::max(120.0, pill_x - 410.0);
        auto [stw, sth] = measure_text(cr, status_text_, "Sans 9", static_cast<int>(status_max_w));
        draw_text(
            cr, status_text_, pill_x - 16.0 - std::min(static_cast<double>(stw), status_max_w),
            23, "Sans 9", kFgMuted, static_cast<int>(status_max_w), true);

        // Slim 4px ruby-to-indigo progress bar
        api_.cairo_rectangle(cr, 0, 63, width_, 4);
        set_color(cr, kBgHeader);
        api_.cairo_fill(cr);
        if (progress_pct_ > 0.2) {
            double pw = std::clamp(progress_pct_ / 100.0, 0.0, 1.0) * width_;
            cairo_pattern_t* pat = api_.cairo_pattern_create_linear(0, 63, pw, 63);
            api_.cairo_pattern_add_color_stop_rgba(pat, 0.0, kAccent.r, kAccent.g, kAccent.b, 1.0);
            api_.cairo_pattern_add_color_stop_rgba(pat, 1.0, kIndigo.r, kIndigo.g, kIndigo.b, 1.0);
            api_.cairo_rectangle(cr, 0, 63, pw, 4);
            api_.cairo_set_source(cr, pat);
            api_.cairo_fill(cr);
            api_.cairo_pattern_destroy(pat);
        }

        if (!studio_mode_) {
            draw_reader_view(cr);
        } else {
            draw_studio_view(cr);
        }

        if (dropdown_open_ != DropdownKind::None) {
            draw_dropdown_overlay(cr);
        }
        if (library_modal_open_) {
            draw_library_modal(cr);
        }
        if (preset_modal_open_) {
            draw_preset_modal(cr);
        }
    }

    void draw_reader_view(cairo_t* cr) {
        const double pad_x = 18.0;
        double y = 78.0;

        // Transport Bar (responsive widths, zero clipping down to 860px)
        bool active_play = engine_.is_playing() && !engine_.is_paused();
        std::string play_lbl = active_play ? "Pause" : (engine_.is_paused() ? "Resume" : "Play");
        draw_button(
            cr, "btn_play", Rect{pad_x, y, 88, 36}, play_lbl,
            active_play ? kBgHover : kAccent, kWhite, true,
            [this]() { toggle_play_pause(); });

        draw_button(
            cr, "btn_stop", Rect{pad_x + 94, y, 66, 36}, "Stop",
            kBgInput, kFg, false, [this]() { stop_playback(); });

        draw_button(
            cr, "btn_prev_sent", Rect{pad_x + 166, y, 34, 36}, "<<",
            kBgInput, kFgMuted, false, [this]() { skip_sentence(-1); });
        draw_button(
            cr, "btn_next_sent", Rect{pad_x + 204, y, 34, 36}, ">>",
            kBgInput, kFgMuted, false, [this]() { skip_sentence(1); });

        // Right-hand buttons (Open Book, Paste, Clear)
        double rx = width_ - pad_x;
        rx -= 62;
        draw_button(cr, "btn_clear", Rect{rx, y, 62, 36}, "Clear", kBgInput, kFgMuted, false, [this]() {
            stop_playback();
            chapters_.clear();
            book_path_.clear();
            editor_text_.clear();
            has_user_text_ = false;
            reader_chunks_.clear();
            reader_scroll_y_ = 0.0;
        });
        rx -= 68;
        draw_button(cr, "btn_paste", Rect{rx, y, 62, 36}, "Paste", kBgInput, kFg, false, [this]() {
            std::string clip = read_system_clipboard();
            if (!clip.empty()) {
                stop_playback();
                set_editor_text(std::move(clip));
                status_text_ = "Pasted clipboard text";
            } else {
                status_text_ = "Clipboard is empty";
            }
        });
        rx -= 102;
        draw_button(cr, "btn_open_book", Rect{rx, y, 94, 36}, "Open Book", kBgInput, kFg, true, [this]() {
            open_library_modal();
        });

        // Middle Voice, Speed, and FX selectors dynamically sized to available gap
        double mid_x = pad_x + 248.0;
        double avail_mid = std::max(240.0, (rx - 10.0) - mid_x);
        double speed_w = 72.0;
        double fx_w = std::clamp(avail_mid * 0.34, 110.0, 175.0);
        double voice_w = std::max(110.0, avail_mid - speed_w - fx_w - 16.0);

        Rect voice_r{mid_x, y, voice_w, 36};
        draw_button(
            cr, "dd_voice", voice_r, current_voice_opt().label + "  v",
            kBgInput, kFg, false, [this, voice_r]() { open_voice_dropdown(voice_r); });

        Rect speed_r{mid_x + voice_w + 8, y, speed_w, 36};
        draw_button(
            cr, "dd_speed", speed_r, reader_speed_label_ + " v",
            kBgInput, kFg, false, [this, speed_r]() { open_speed_dropdown(speed_r); });

        auto presets = store_.list_effect_presets();
        std::string fx_lbl = presets.count(active_tuning_.effect)
            ? presets[active_tuning_.effect].label
            : active_tuning_.effect;
        Rect fx_r{mid_x + voice_w + 8 + speed_w + 8, y, fx_w, 36};
        draw_button(
            cr, "dd_fx", fx_r, fx_lbl + "  v",
            kBgInput, kFg, false, [this, fx_r]() { open_fx_dropdown(fx_r); });

        y += 46.0;

        // Optional Contextual Book Chapter Bar
        if (!chapters_.empty()) {
            Rect bb{pad_x, y, width_ - 2 * pad_x, 38};
            fill_card(cr, bb, kBgCard, kBorder, 8.0);
            std::string btitle = std::filesystem::path(book_path_).stem().string() +
                                 "  (" + std::to_string(chapters_.size()) + " chapters)";
            draw_text(cr, btitle, bb.x + 12, bb.y + 10, "Sans Bold 10", kIndigo, static_cast<int>(bb.w * 0.44), true);

            double nav_r = bb.x + bb.w - 10;
            draw_button(cr, "ch_next", Rect{nav_r - 32, bb.y + 4, 32, 30}, ">", kBgInput, kFg, false, [this]() {
                if (chapter_idx_ + 1 < static_cast<int>(chapters_.size())) select_chapter(chapter_idx_ + 1);
            });
            Rect ch_dd{nav_r - 32 - 6 - 240, bb.y + 4, 240, 30};
            std::string ch_lbl = std::to_string(chapter_idx_ + 1) + ". " +
                                 chapters_[static_cast<size_t>(chapter_idx_)].title + "  v";
            draw_button(cr, "dd_chapter", ch_dd, ch_lbl, kBgInput, kFg, false, [this, ch_dd]() {
                open_chapter_dropdown(ch_dd);
            });
            draw_button(cr, "ch_prev", Rect{ch_dd.x - 38, bb.y + 4, 32, 30}, "<", kBgInput, kFg, false, [this]() {
                if (chapter_idx_ > 0) select_chapter(chapter_idx_ - 1);
            });
            y += 46.0;
        }

        // Editorial Reader Card
        reader_card_rect_ = Rect{pad_x, y, width_ - 2 * pad_x, std::max(180.0, height_ - y - 16.0)};
        fill_card(cr, reader_card_rect_, kBgCard, kBorder, 11.0);

        // Right-edge Chapter Bookmark Strip (20px)
        bookmark_strip_rect_ = Rect{
            reader_card_rect_.x + reader_card_rect_.w - 22.0,
            reader_card_rect_.y + 6.0,
            18.0,
            reader_card_rect_.h - 12.0,
        };
        if (chapters_.size() > 1) {
            double slot_h = bookmark_strip_rect_.h / static_cast<double>(chapters_.size());
            double tab_h = std::clamp(slot_h - 2.0, 4.0, 24.0);
            for (size_t i = 0; i < chapters_.size(); ++i) {
                double ty = bookmark_strip_rect_.y + i * slot_h + (slot_h - tab_h) * 0.5;
                bool is_cur = (static_cast<int>(i) == chapter_idx_);
                Rect tab{
                    bookmark_strip_rect_.x + (is_cur ? 1.0 : 5.0),
                    ty,
                    is_cur ? 15.0 : 11.0,
                    tab_h,
                };
                rounded_rect_path(cr, tab, 3.0);
                set_color(cr, is_cur ? kAccent : kBgHover);
                api_.cairo_fill(cr);
            }
        }

        // Clipped prose viewport
        Rect vp{
            reader_card_rect_.x + 20.0,
            reader_card_rect_.y + 16.0,
            reader_card_rect_.w - 50.0,
            reader_card_rect_.h - 32.0,
        };
        api_.cairo_save(cr);
        api_.cairo_rectangle(cr, vp.x, vp.y, vp.w, vp.h);
        api_.cairo_clip(cr);

        if (!has_user_text_ || editor_text_.empty()) {
            draw_text(cr, kPlaceholderText, vp.x, vp.y + 4, "Sans 12", kFgMuted, static_cast<int>(vp.w), false, 6);
            reader_content_h_ = vp.h;
        } else if (engine_.is_playing() || active_speak_chunk_.has_value()) {
            // Render interactive clickable sentence spans with live highlight & auto-scroll!
            if (reader_chunks_.empty()) rebuild_reader_chunks();
            double cy = vp.y - reader_scroll_y_;
            double active_y_top = -1.0, active_y_bot = -1.0;

            for (size_t i = 0; i < reader_chunks_.size(); ++i) {
                int tw = 0, th = 0;
                std::tie(tw, th) = measure_text(
                    cr, reader_chunks_[i].text, "Sans 12", static_cast<int>(vp.w - 16), 5);
                double block_h = th + 12.0;
                Rect srect{vp.x, cy, vp.w - 4, block_h};
                bool is_act = active_speak_chunk_.has_value() && (*active_speak_chunk_ == i);
                if (is_act) {
                    active_y_top = cy + reader_scroll_y_ - vp.y;
                    active_y_bot = active_y_top + block_h;
                }

                if (cy + block_h >= vp.y - 20.0 && cy <= vp.y + vp.h + 20.0) {
                    bool hov = dropdown_open_ == DropdownKind::None && !library_modal_open_ &&
                               vp.contains(mouse_x_, mouse_y_) && srect.contains(mouse_x_, mouse_y_);
                    if (is_act) {
                        fill_card(cr, srect, kSpeakHl, kAccent, 7.0);
                    } else if (hov) {
                        rounded_rect_path(cr, srect, 7.0);
                        set_color(cr, hex_rgb(0x202642));
                        api_.cairo_fill(cr);
                    }
                    draw_text(
                        cr, reader_chunks_[i].text, srect.x + 8, srect.y + 6,
                        "Sans 12", is_act ? kWhite : kFg, static_cast<int>(vp.w - 20), false, 5);
                    sentence_hits_.push_back(SentenceHit{i, srect});
                }
                cy += block_h + 4.0;
            }
            reader_content_h_ = (cy + reader_scroll_y_) - vp.y;

            // Keep active sentence smoothly inside viewport
            if (active_y_top >= 0.0) {
                if (active_y_bot > reader_scroll_y_ + vp.h - 24.0) {
                    reader_scroll_y_ = std::max(0.0, active_y_bot - vp.h * 0.65);
                } else if (active_y_top < reader_scroll_y_ + 12.0) {
                    reader_scroll_y_ = std::max(0.0, active_y_top - 24.0);
                }
            }
        } else {
            auto [tw, th] = draw_text(
                cr, editor_text_, vp.x, vp.y - reader_scroll_y_,
                "Sans 12", kFg, static_cast<int>(vp.w - 8), false, 6);
            reader_content_h_ = static_cast<double>(th) + 24.0;
        }
        api_.cairo_restore(cr);

        // Subtle scrollbar thumb
        if (reader_content_h_ > vp.h + 4.0) {
            double track_x = reader_card_rect_.x + reader_card_rect_.w - 30.0;
            double frac_h = std::clamp(vp.h / reader_content_h_, 0.08, 1.0);
            double thumb_h = vp.h * frac_h;
            double max_scroll = std::max(1.0, reader_content_h_ - vp.h);
            double thumb_y = vp.y + std::clamp(reader_scroll_y_ / max_scroll, 0.0, 1.0) * (vp.h - thumb_h);
            rounded_rect_path(cr, Rect{track_x, thumb_y, 6.0, thumb_h}, 3.0);
            set_color(cr, kBgHover);
            api_.cairo_fill(cr);
        }
    }

    void draw_studio_view(cairo_t* cr) {
        const double pad_x = 18.0;
        const double full_w = width_ - 2 * pad_x;
        double y = 76.0;

        // 1. Voice Browser & Real-Time DSP Master Card
        Rect c1{pad_x, y, full_w, 68};
        fill_card(cr, c1, kBgCard, kBorder, 10.0);

        draw_text(cr, "Voice", c1.x + 14, c1.y + 13, "Sans Bold 10", kFgMuted);
        Rect v_dd{c1.x + 62, c1.y + 8, 250, 32};
        draw_button(cr, "st_voice_dd", v_dd, current_voice_opt().label + "  v", kBgInput, kFg, false, [this, v_dd]() {
            open_voice_dropdown(v_dd);
        });

        draw_button(cr, "st_set_def", Rect{v_dd.x + v_dd.w + 8, c1.y + 8, 92, 32}, "Set Default", kBgInput, kFg, false, [this]() {
            auto p = store_.save_default_voice(current_voice_opt().voice_id);
            rebuild_voice_options(true);
            studio_status_text_ = "Saved personal default (" + p.filename().string() + ")";
        });

        double sx = v_dd.x + v_dd.w + 112;
        draw_text(cr, "Filter:", sx, c1.y + 15, "Sans 9", kFgMuted);
        studio_search_rect_ = Rect{sx + 44, c1.y + 8, 136, 32};
        fill_card(
            cr, studio_search_rect_, kBgInput,
            focus_field_ == FocusField::StudioSearch ? kAccent : kBorder, 7.0);
        draw_text(
            cr, studio_search_query_.empty() ? "Search voices..." : studio_search_query_,
            studio_search_rect_.x + 8, studio_search_rect_.y + 8, "Sans 9",
            studio_search_query_.empty() ? kFgMuted : kFg, 120, true);

        double fem_x = studio_search_rect_.x + studio_search_rect_.w + 10;
        draw_button(
            cr, "st_fem_only", Rect{fem_x, c1.y + 8, 98, 32},
            female_only_ ? "[x] Female" : "[ ] Female",
            female_only_ ? kBgHover : kBgInput, kFg, false,
            [this]() { female_only_ = !female_only_; apply_voice_filter(current_voice_opt().label); });

        draw_button(
            cr, "st_fx_enable", Rect{c1.x + c1.w - 154, c1.y + 8, 140, 32},
            fx_enabled_ ? "EQ & FX: LIVE" : "EQ & FX: OFF",
            fx_enabled_ ? kEmerald : kBgInput, kWhite, true,
            [this]() {
                fx_enabled_ = !fx_enabled_;
                sync_dsp_from_tuning();
                studio_status_text_ = fx_enabled_ ? "Real-time 5-band EQ & FX enabled" : "Bypassed EQ & FX (live)";
            });

        std::string tagline = active_tuning_.tagline.empty()
            ? ("Voice ID: " + current_voice_opt().voice_id)
            : active_tuning_.tagline;
        std::string sub_info = tagline + "   |   Compute: " + backend_info_.active_backend;
        draw_text(cr, sub_info, c1.x + 14, c1.y + 45, "Sans 8.5", kFgMuted, static_cast<int>(c1.w - 28), true);

        y += 76.0;

        // 2. 5-Band Parametric Equalizer + Live 64-Bin Real-Time Spectrum Analyzer Card
        double bot_bar_h = 46.0;
        double pros_h = 152.0;
        double eq_card_h = std::max(245.0, height_ - y - pros_h - bot_bar_h - 24.0);
        Rect c2{pad_x, y, full_w, eq_card_h};
        fill_card(cr, c2, kBgCard, kBorder, 10.0);

        draw_text(
            cr, "5-Band Parametric Equalizer & Live 64-Bin Spectrum (drag curve nodes or faders in real time)",
            c2.x + 14, c2.y + 10, "Sans Bold 10", kFg);
        draw_button(cr, "st_flat", Rect{c2.x + c2.w - 98, c2.y + 7, 84, 26}, "Flat 0 dB", kBgInput, kFgMuted, false, [this]() {
            active_tuning_.eq = {0, 0, 0, 0, 0};
            active_tuning_.effect = "flat";
            sync_dsp_from_tuning();
            studio_status_text_ = "Reset to flat 0 dB";
        });

        double sliders_zone_h = 98.0;
        eq_canvas_rect_ = Rect{c2.x + 14, c2.y + 38, c2.w - 28, std::max(105.0, c2.h - 48.0 - sliders_zone_h)};
        draw_eq_curve_and_spectrum(cr, eq_canvas_rect_);

        // 5 vertical faders underneath curve
        const auto& bands = lume::canonical_eq_bands();
        double col_w = (c2.w - 28.0) / static_cast<double>(lume::kNumEqBands);
        double fy = eq_canvas_rect_.y + eq_canvas_rect_.h + 6.0;
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            double cx = c2.x + 14.0 + i * col_w + col_w * 0.5;
            auto [lw, lh] = measure_text(cr, bands[i].label, "Sans Bold 8.5");
            draw_text(cr, bands[i].label, cx - lw * 0.5, fy, "Sans Bold 8.5", kFg);

            Rect track{cx - 5.0, fy + 18.0, 10.0, 52.0};
            eq_slider_rects_[i] = Rect{cx - 24.0, fy + 14.0, 48.0, 60.0};
            rounded_rect_path(cr, track, 5.0);
            set_color(cr, kBgPlot);
            api_.cairo_fill_preserve(cr);
            set_color(cr, kBorder);
            api_.cairo_set_line_width(cr, 1.0);
            api_.cairo_stroke(cr);

            double gain = active_tuning_.eq[i];
            double frac = (12.0 - gain) / 24.0;
            double ky = track.y + frac * track.h;
            double zero_y = track.y + 0.5 * track.h;

            // Active fill from 0 dB center to knob
            Rect fill_r{track.x + 2.0, std::min(ky, zero_y), track.w - 4.0, std::max(2.0, std::fabs(ky - zero_y))};
            rounded_rect_path(cr, fill_r, 2.0);
            set_color(cr, kAccent);
            api_.cairo_fill(cr);

            api_.cairo_new_path(cr);
            api_.cairo_arc(cr, cx, ky, 6.0, 0, 6.2831853);
            set_color(cr, kAccent);
            api_.cairo_fill_preserve(cr);
            set_color(cr, kWhite);
            api_.cairo_set_line_width(cr, 1.5);
            api_.cairo_stroke(cr);

            char db_buf[32];
            std::snprintf(db_buf, sizeof(db_buf), "%+.1f dB", gain);
            auto [vw, vh] = measure_text(cr, db_buf, "Monospace 8.5");
            draw_text(cr, db_buf, cx - vw * 0.5, track.y + track.h + 4.0, "Monospace 8.5", kAccent);
        }

        y += eq_card_h + 8.0;

        // 3. Two-Column Prosody & Studio FX Row
        double half_w = (full_w - 10.0) * 0.5;
        Rect pros_card{pad_x, y, half_w, pros_h};
        Rect fx_card{pad_x + half_w + 10.0, y, half_w, pros_h};
        fill_card(cr, pros_card, kBgCard, kBorder, 10.0);
        fill_card(cr, fx_card, kBgCard, kBorder, 10.0);

        draw_text(cr, "Prosody", pros_card.x + 14, pros_card.y + 10, "Sans Bold 10", kFg);
        pitch_slider_rect_ = draw_hslider(cr, pros_card.x + 14, pros_card.y + 38, pros_card.w - 28, "Pitch", active_tuning_.pitch_hz, -30, 30, "Hz");
        pace_slider_rect_  = draw_hslider(cr, pros_card.x + 14, pros_card.y + 74, pros_card.w - 28, "Pace", active_tuning_.rate_pct, -30, 40, "%");
        vol_slider_rect_   = draw_hslider(cr, pros_card.x + 14, pros_card.y + 110, pros_card.w - 28, "Volume", active_tuning_.volume_pct, -25, 25, "%");

        draw_text(cr, "Curves & Studio FX", fx_card.x + 14, fx_card.y + 10, "Sans Bold 10", kFg);
        draw_button(
            cr, "st_surprise", Rect{fx_card.x + fx_card.w - 114, fx_card.y + 7, 100, 26},
            "Surprise Me", kPurple, hex_rgb(0x111322), true, [this]() { roll_surprise_me(); });

        draw_text(cr, "EQ Curve", fx_card.x + 14, fx_card.y + 44, "Sans 9", kFgMuted);
        std::string matched_curve = "Custom";
        for (const auto& [k, c] : store_.list_eq_curves()) {
            if (c.eq == active_tuning_.eq) { matched_curve = c.label; break; }
        }
        Rect curve_dd{fx_card.x + 92, fx_card.y + 38, fx_card.w - 106, 30};
        draw_button(cr, "st_curve_dd", curve_dd, matched_curve + "  v", kBgInput, kFg, false, [this, curve_dd]() {
            open_eq_curve_dropdown(curve_dd);
        });

        draw_text(cr, "Effect", fx_card.x + 14, fx_card.y + 80, "Sans 9", kFgMuted);
        auto fx_presets = store_.list_effect_presets();
        std::string fx_lbl = fx_presets.count(active_tuning_.effect)
            ? fx_presets[active_tuning_.effect].label
            : active_tuning_.effect;
        std::string fx_desc = fx_presets.count(active_tuning_.effect)
            ? fx_presets[active_tuning_.effect].description
            : "";
        Rect sfx_dd{fx_card.x + 92, fx_card.y + 74, fx_card.w - 106, 30};
        draw_button(cr, "st_fx_dd", sfx_dd, fx_lbl + "  v", kBgInput, kFg, false, [this, sfx_dd]() {
            open_fx_dropdown(sfx_dd);
        });
        draw_text(cr, fx_desc, fx_card.x + 14, fx_card.y + 114, "Sans 8.5", kFgMuted, static_cast<int>(fx_card.w - 28), false, 2);

        y += pros_h + 8.0;

        // 4. Bottom Audition & Profile Persistence Bar
        double bx = pad_x;
        auto add_bot = [&](const char* id, const char* lbl, double w, Color bg, bool bold, std::function<void()> fn) {
            draw_button(cr, id, Rect{bx, y, w, 34}, lbl, bg, bold ? kWhite : kFg, bold, std::move(fn));
            bx += w + 6.0;
        };
        add_bot("aud_tuned", "Preview Tuned", 118, kAccent, true, [this]() { preview_tuned(); });
        add_bot("aud_raw", "Compare Raw", 104, kBgInput, false, [this]() { compare_raw(); });
        add_bot("aud_sing", "Sing Theme", 98, hex_rgb(0x9f1d45), true, [this]() { sing_theme(); });
        add_bot("aud_stop", "Stop", 58, kBgInput, false, [this]() { preview_engine_.stop(); studio_status_text_ = "Ready"; });
        add_bot("st_save_v", "Save Voice", 92, kEmerald, true, [this]() {
            auto p = store_.save_voice_override(current_voice_opt().voice_id, active_tuning_);
            rebuild_voice_options(true);
            studio_status_text_ = "Saved voice override (" + p.filename().string() + ")";
        });
        add_bot("st_save_p", "Save Preset", 96, kBgInput, false, [this]() {
            preset_name_input_.clear();
            preset_modal_open_ = true;
            focus_field_ = FocusField::PresetName;
        });
        add_bot("st_reset", "Reset", 62, kBgInput, false, [this]() {
            const auto& vid = current_voice_opt().voice_id;
            store_.reset_voice_override(vid);
            active_tuning_ = store_.get_repo_voice_default(vid);
            fx_enabled_ = true;
            sync_dsp_from_tuning();
            studio_status_text_ = "Restored calibrated defaults";
        });
        add_bot("st_export", "Export", 66, kBgInput, false, [this]() {
            std::string p = run_cmd_capture({"zenity", "--file-selection", "--save", "--confirm-overwrite", "--filename=lume-preset.json"});
            if (!p.empty()) {
                active_tuning_.voice_id = current_voice_opt().voice_id;
                store_.export_profile(p, active_tuning_);
                studio_status_text_ = "Exported " + std::filesystem::path(p).filename().string();
            }
        });
        add_bot("st_import", "Import", 66, kBgInput, false, [this]() {
            std::string p = run_cmd_capture({"zenity", "--file-selection", "--file-filter=JSON | *.json"});
            if (!p.empty()) {
                try {
                    active_tuning_ = store_.import_profile(p);
                    fx_enabled_ = true;
                    sync_dsp_from_tuning();
                    studio_status_text_ = "Imported " + std::filesystem::path(p).filename().string();
                } catch (const std::exception& e) {
                    studio_status_text_ = std::string("Import error: ") + e.what();
                }
            }
        });

        double rem_w = std::max(80.0, (width_ - pad_x) - bx);
        auto [sw, sh] = measure_text(cr, studio_status_text_, "Sans 8.5", static_cast<int>(rem_w));
        draw_text(
            cr, studio_status_text_, width_ - pad_x - std::min(static_cast<double>(sw), rem_w),
            y + 9, "Sans 8.5", kFgMuted, static_cast<int>(rem_w), true);
    }

    Rect draw_hslider(
        cairo_t* cr, double x, double y, double w,
        std::string_view label, int val, int lo, int hi, const char* unit) {
        draw_text(cr, label, x, y + 3, "Sans 9", kFgMuted);
        char vbuf[32];
        std::snprintf(vbuf, sizeof(vbuf), "%+d%s", val, unit);
        draw_text(cr, vbuf, x + w - 52, y + 3, "Monospace 9", kAccent);

        Rect track{x + 62, y + 8, std::max(60.0, w - 124.0), 8.0};
        rounded_rect_path(cr, track, 4.0);
        set_color(cr, kBgPlot);
        api_.cairo_fill_preserve(cr);
        set_color(cr, kBorder);
        api_.cairo_set_line_width(cr, 1.0);
        api_.cairo_stroke(cr);

        double frac = std::clamp(static_cast<double>(val - lo) / static_cast<double>(hi - lo), 0.0, 1.0);
        double kx = track.x + frac * track.w;
        double zero_x = track.x + (static_cast<double>(0 - lo) / static_cast<double>(hi - lo)) * track.w;

        Rect fill_r{std::min(kx, zero_x), track.y + 1.5, std::max(2.0, std::fabs(kx - zero_x)), track.h - 3.0};
        rounded_rect_path(cr, fill_r, 2.0);
        set_color(cr, kAccent);
        api_.cairo_fill(cr);

        api_.cairo_new_path(cr);
        api_.cairo_arc(cr, kx, track.y + track.h * 0.5, 6.0, 0, 6.2831853);
        set_color(cr, kAccent);
        api_.cairo_fill_preserve(cr);
        set_color(cr, kWhite);
        api_.cairo_set_line_width(cr, 1.4);
        api_.cairo_stroke(cr);

        return Rect{track.x - 6, y, track.w + 12, 24};
    }

    void draw_eq_curve_and_spectrum(cairo_t* cr, Rect r) {
        fill_card(cr, r, kBgPlot, kBorder, 8.0);
        const double x0 = r.x + 42.0;
        const double x1 = r.x + r.w - 24.0;
        const double y0 = r.y + 14.0;
        const double y1 = r.y + r.h - 22.0;
        const double y_zero = 0.5 * (y0 + y1);

        // Live 64-bin real-time CUDA/AVX2 spectrum analyzer bars behind the EQ curve!
        auto spec = preview_engine_.is_playing()
            ? preview_engine_.dsp().current_spectrum_db()
            : engine_.dsp().current_spectrum_db();
        double bin_step = (x1 - x0) / static_cast<double>(lume::kernels::kSpectrumBins);
        for (size_t b = 0; b < lume::kernels::kSpectrumBins; ++b) {
            float db = spec[b];
            double norm = std::clamp((db + 56.0) / 56.0, 0.0, 1.0);
            if (norm > 0.02) {
                double bh = norm * (y1 - y0);
                Rect bar{x0 + b * bin_step + 0.8, y1 - bh, std::max(1.5, bin_step - 1.6), bh};
                rounded_rect_path(cr, bar, 1.5);
                set_color(cr, Color{kIndigo.r, kIndigo.g, kIndigo.b, 0.22 + 0.24 * norm});
                api_.cairo_fill(cr);
            }
        }

        // Horizontal dB gridlines (+12, +6, 0, -6, -12)
        for (int db : {12, 6, 0, -6, -12}) {
            double gy = y0 + ((12.0 - db) / 24.0) * (y1 - y0);
            api_.cairo_move_to(cr, x0, gy);
            api_.cairo_line_to(cr, x1, gy);
            set_color(cr, db == 0 ? hex_rgb(0x353c63) : hex_rgb(0x1c2036));
            api_.cairo_set_line_width(cr, 1.0);
            api_.cairo_stroke(cr);
            if (db == 12 || db == 0 || db == -12) {
                std::string lbl = (db == 0) ? "0 dB" : (db > 0 ? "+12" : "-12");
                draw_text(cr, lbl, r.x + 6, gy - 6, "Sans 8", kFgMuted);
            }
        }

        const auto& bands = lume::canonical_eq_bands();
        std::array<std::pair<double, double>, lume::kNumEqBands> pts{};
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            double px = x0 + (static_cast<double>(i) / static_cast<double>(lume::kNumEqBands - 1)) * (x1 - x0);
            double py = y0 + ((12.0 - active_tuning_.eq[i]) / 24.0) * (y1 - y0);
            pts[i] = {px, py};

            double dash[2] = {2.0, 3.0};
            api_.cairo_save(cr);
            api_.cairo_set_dash(cr, dash, 2, 0.0);
            api_.cairo_move_to(cr, px, y0);
            api_.cairo_line_to(cr, px, y1);
            set_color(cr, hex_rgb(0x1f2540));
            api_.cairo_stroke(cr);
            api_.cairo_restore(cr);

            auto [hw, hh] = measure_text(cr, bands[i].hz_label, "Sans 8");
            draw_text(cr, bands[i].hz_label, px - hw * 0.5, y1 + 4, "Sans 8", kFgMuted);
        }

        // Catmull-Rom smooth frequency response curve
        std::vector<std::pair<double, double>> padded;
        padded.push_back(pts.front());
        for (const auto& p : pts) padded.push_back(p);
        padded.push_back(pts.back());

        std::vector<std::pair<double, double>> smooth;
        for (size_t i = 1; i + 2 < padded.size(); ++i) {
            auto p0 = padded[i - 1], p1 = padded[i], p2 = padded[i + 1], p3 = padded[i + 2];
            for (int s = 0; s < 16; ++s) {
                double t = s / 16.0, t2 = t * t, t3 = t2 * t;
                double sx = 0.5 * ((2 * p1.first) + (-p0.first + p2.first) * t +
                                   (2 * p0.first - 5 * p1.first + 4 * p2.first - p3.first) * t2 +
                                   (-p0.first + 3 * p1.first - 3 * p2.first + p3.first) * t3);
                double sy = 0.5 * ((2 * p1.second) + (-p0.second + p2.second) * t +
                                   (2 * p0.second - 5 * p1.second + 4 * p2.second - p3.second) * t2 +
                                   (-p0.second + 3 * p1.second - 3 * p2.second + p3.second) * t3);
                smooth.emplace_back(sx, std::clamp(sy, y0, y1));
            }
        }
        smooth.push_back(pts.back());

        // Translucent ruby area fill to 0 dB axis
        api_.cairo_new_path(cr);
        api_.cairo_move_to(cr, smooth.front().first, y_zero);
        for (auto [sx, sy] : smooth) api_.cairo_line_to(cr, sx, sy);
        api_.cairo_line_to(cr, smooth.back().first, y_zero);
        api_.cairo_close_path(cr);
        set_color(cr, Color{kAccent.r, kAccent.g, kAccent.b, 0.16});
        api_.cairo_fill(cr);

        // Ruby response curve stroke
        api_.cairo_new_path(cr);
        for (size_t i = 0; i < smooth.size(); ++i) {
            if (i == 0) api_.cairo_move_to(cr, smooth[i].first, smooth[i].second);
            else api_.cairo_line_to(cr, smooth[i].first, smooth[i].second);
        }
        set_color(cr, kAccent);
        api_.cairo_set_line_width(cr, 2.5);
        api_.cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        api_.cairo_stroke(cr);

        // Interactive draggable control nodes
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            bool act = (static_cast<int>(i) == drag_eq_band_) || (static_cast<int>(i) == hover_eq_band_);
            double rad = act ? 6.8 : 5.2;
            api_.cairo_new_path(cr);
            api_.cairo_arc(cr, pts[i].first, pts[i].second, rad, 0, 6.2831853);
            set_color(cr, act ? kPurple : kAccent);
            api_.cairo_fill_preserve(cr);
            set_color(cr, kWhite);
            api_.cairo_set_line_width(cr, 1.6);
            api_.cairo_stroke(cr);

            if (act) {
                char gbuf[32];
                std::snprintf(gbuf, sizeof(gbuf), "%+.1f dB", active_tuning_.eq[i]);
                auto [gw, gh] = measure_text(cr, gbuf, "Sans Bold 8.5");
                double ty = (pts[i].second > y0 + 22.0) ? (pts[i].second - 20.0) : (pts[i].second + 10.0);
                draw_text(cr, gbuf, pts[i].first - gw * 0.5, ty, "Sans Bold 8.5", kWhite);
            }
        }
    }

    // ── Dropdowns & Modals ───────────────────────────────────────────────────

    void open_voice_dropdown(Rect anchor) {
        dropdown_open_ = DropdownKind::Voice;
        dropdown_anchor_ = anchor;
        dropdown_scroll_ = std::max(0, selected_voice_idx_ - 3);
        dropdown_items_.clear();
        for (const auto& v : filtered_voice_opts_) dropdown_items_.push_back(v.label);
        dropdown_on_pick_ = [this](int idx) {
            selected_voice_idx_ = idx;
            load_selected_voice_profile();
            if (engine_.is_playing()) {
                start_playback_from(active_speak_chunk_.value_or(0));
            }
        };
    }

    void open_speed_dropdown(Rect anchor) {
        static const std::array<std::pair<const char*, int>, 7> kSpeeds{{
            {"-25%", -25}, {"-15%", -15}, {"+0%", 0}, {"+15%", 15}, {"+25%", 25}, {"+50%", 50}, {"+75%", 75},
        }};
        dropdown_open_ = DropdownKind::Speed;
        dropdown_anchor_ = anchor;
        dropdown_scroll_ = 0;
        dropdown_items_.clear();
        for (const auto& [lbl, _] : kSpeeds) dropdown_items_.emplace_back(lbl);
        dropdown_on_pick_ = [this](int idx) {
            reader_speed_label_ = kSpeeds[static_cast<size_t>(idx)].first;
            reader_speed_offset_pct_ = kSpeeds[static_cast<size_t>(idx)].second;
        };
    }

    void open_fx_dropdown(Rect anchor) {
        auto presets = store_.list_effect_presets();
        std::vector<std::string> keys;
        dropdown_items_.clear();
        for (const auto& [k, ep] : presets) {
            keys.push_back(k);
            dropdown_items_.push_back(ep.label);
        }
        dropdown_open_ = DropdownKind::Fx;
        dropdown_anchor_ = anchor;
        dropdown_scroll_ = 0;
        dropdown_on_pick_ = [this, keys](int idx) {
            active_tuning_.effect = keys[static_cast<size_t>(idx)];
            fx_enabled_ = true;
            sync_dsp_from_tuning();
            studio_status_text_ = "Active studio FX: " + active_tuning_.effect;
        };
    }

    void open_eq_curve_dropdown(Rect anchor) {
        auto curves = store_.list_eq_curves();
        std::vector<lume::EqCurvePreset> list;
        dropdown_items_.clear();
        for (const auto& [_, c] : curves) {
            list.push_back(c);
            dropdown_items_.push_back(c.label);
        }
        dropdown_open_ = DropdownKind::EqCurve;
        dropdown_anchor_ = anchor;
        dropdown_scroll_ = 0;
        dropdown_on_pick_ = [this, list](int idx) {
            active_tuning_.eq = list[static_cast<size_t>(idx)].eq;
            fx_enabled_ = true;
            sync_dsp_from_tuning();
            studio_status_text_ = "Applied EQ curve: " + list[static_cast<size_t>(idx)].label;
        };
    }

    void open_chapter_dropdown(Rect anchor) {
        dropdown_open_ = DropdownKind::Chapter;
        dropdown_anchor_ = anchor;
        dropdown_scroll_ = std::max(0, chapter_idx_ - 3);
        dropdown_items_.clear();
        for (size_t i = 0; i < chapters_.size(); ++i) {
            dropdown_items_.push_back(std::to_string(i + 1) + ". " + chapters_[i].title);
        }
        dropdown_on_pick_ = [this](int idx) { select_chapter(idx); };
    }

    void draw_dropdown_overlay(cairo_t* cr) {
        if (dropdown_items_.empty()) return;
        const int max_vis = 10;
        const int vis = std::min(static_cast<int>(dropdown_items_.size()), max_vis);
        const double item_h = 28.0;
        const double box_w = std::max(180.0, dropdown_anchor_.w);
        const double box_h = vis * item_h + 8.0;
        double bx = std::min(dropdown_anchor_.x, width_ - box_w - 12.0);
        double by = dropdown_anchor_.y + dropdown_anchor_.h + 4.0;
        if (by + box_h > height_ - 8.0) {
            by = std::max(8.0, dropdown_anchor_.y - box_h - 4.0);
        }

        fill_card(cr, Rect{bx, by, box_w, box_h}, kBgHeader, kAccent, 8.0);
        dropdown_scroll_ = std::clamp(
            dropdown_scroll_, 0, std::max(0, static_cast<int>(dropdown_items_.size()) - vis));

        for (int i = 0; i < vis; ++i) {
            int real_idx = dropdown_scroll_ + i;
            Rect ir{bx + 4.0, by + 4.0 + i * item_h, box_w - 8.0, item_h};
            if (ir.contains(mouse_x_, mouse_y_)) {
                rounded_rect_path(cr, ir, 5.0);
                set_color(cr, kAccent);
                api_.cairo_fill(cr);
                draw_text(cr, dropdown_items_[static_cast<size_t>(real_idx)], ir.x + 8, ir.y + 6, "Sans Bold 9", kWhite, static_cast<int>(ir.w - 16), true);
            } else {
                draw_text(cr, dropdown_items_[static_cast<size_t>(real_idx)], ir.x + 8, ir.y + 6, "Sans 9", kFg, static_cast<int>(ir.w - 16), true);
            }
            dropdown_item_rects_.push_back(ir);
        }
    }

    void draw_library_modal(cairo_t* cr) {
        api_.cairo_rectangle(cr, 0, 0, width_, height_);
        set_color(cr, Color{0.03, 0.04, 0.08, 0.72});
        api_.cairo_fill(cr);

        Rect m{width_ * 0.5 - 290, height_ * 0.5 - 230, 580, 460};
        fill_card(cr, m, kBgHeader, kAccent, 12.0);
        draw_text(cr, "Open Book (Local Library, EPUB, PDF, TXT, Markdown)", m.x + 18, m.y + 14, "Sans Bold 11", kFg);

        Rect search_r{m.x + 18, m.y + 44, m.w - 36, 34};
        fill_card(cr, search_r, kBgInput, kAccent, 7.0);
        draw_text(
            cr, library_query_.empty() ? "Type to filter ~/VDT/books..." : library_query_,
            search_r.x + 10, search_r.y + 8, "Sans 10",
            library_query_.empty() ? kFgMuted : kFg, static_cast<int>(search_r.w - 20), true);

        library_list_rect_ = Rect{m.x + 18, m.y + 88, m.w - 36, 306};
        fill_card(cr, library_list_rect_, kBgCard, kBorder, 8.0);

        const int vis = 10;
        const double row_h = 30.0;
        library_scroll_ = std::clamp(
            library_scroll_, 0, std::max(0, static_cast<int>(library_filtered_.size()) - vis));

        if (library_filtered_.empty()) {
            draw_text(
                cr, "No matching books in ~/VDT/books. Click Browse File... or Browse Folder... below.",
                library_list_rect_.x + 14, library_list_rect_.y + 16, "Sans 9.5", kFgMuted);
        } else {
            for (int i = 0; i < vis && (library_scroll_ + i) < static_cast<int>(library_filtered_.size()); ++i) {
                int idx = library_scroll_ + i;
                const auto& ent = library_filtered_[static_cast<size_t>(idx)];
                Rect rr{library_list_rect_.x + 4, library_list_rect_.y + 4 + i * row_h, library_list_rect_.w - 8, row_h - 2};
                bool sel = (idx == library_selected_);
                if (sel) {
                    rounded_rect_path(cr, rr, 6.0);
                    set_color(cr, kAccent);
                    api_.cairo_fill(cr);
                }
                std::string lbl = ent.label + (ent.saved_chapter > 0 ? ("  [ch " + std::to_string(ent.saved_chapter + 1) + "]") : "");
                draw_text(cr, lbl, rr.x + 10, rr.y + 6, sel ? "Sans Bold 9.5" : "Sans 9.5", sel ? kWhite : kFg, static_cast<int>(rr.w - 20), true);
            }
        }

        auto mk_modal_btn = [&](const char* id, Rect br, const char* txt, Color bg, bool bold, std::function<void()> fn) {
            rounded_rect_path(cr, br, 8.0);
            set_color(cr, br.contains(mouse_x_, mouse_y_) ? kBgHover : bg);
            api_.cairo_fill_preserve(cr);
            set_color(cr, kBorder);
            api_.cairo_stroke(cr);
            auto [tw, th] = measure_text(cr, txt, bold ? "Sans Bold 9.5" : "Sans 9.5");
            draw_text(cr, txt, br.x + (br.w - tw) * 0.5, br.y + (br.h - th) * 0.5, bold ? "Sans Bold 9.5" : "Sans 9.5", bold ? kWhite : kFg);
            buttons_.push_back(ButtonHit{id, br, std::move(fn)});
        };

        double by = m.y + m.h - 50;
        mk_modal_btn("lib_open", Rect{m.x + 18, by, 126, 36}, "Open Selected", kAccent, true, [this]() {
            if (!library_filtered_.empty() && library_selected_ < static_cast<int>(library_filtered_.size())) {
                std::string p = library_filtered_[static_cast<size_t>(library_selected_)].path;
                library_modal_open_ = false;
                focus_field_ = FocusField::Editor;
                load_book_path(p);
            }
        });
        mk_modal_btn("lib_file", Rect{m.x + 152, by, 122, 36}, "Browse File...", kBgInput, false, [this]() {
            browse_file_dialog(false);
        });
        mk_modal_btn("lib_dir", Rect{m.x + 282, by, 132, 36}, "Browse Folder...", kBgInput, false, [this]() {
            browse_file_dialog(true);
        });
        mk_modal_btn("lib_close", Rect{m.x + m.w - 102, by, 84, 36}, "Close", kBgInput, false, [this]() {
            library_modal_open_ = false;
            focus_field_ = FocusField::Editor;
        });
    }

    void draw_preset_modal(cairo_t* cr) {
        api_.cairo_rectangle(cr, 0, 0, width_, height_);
        set_color(cr, Color{0.03, 0.04, 0.08, 0.72});
        api_.cairo_fill(cr);

        Rect m{width_ * 0.5 - 200, height_ * 0.5 - 85, 400, 170};
        fill_card(cr, m, kBgHeader, kAccent, 12.0);
        draw_text(cr, "Save Custom Voice + 5-Band EQ Preset", m.x + 18, m.y + 16, "Sans Bold 10.5", kFg);

        Rect inp{m.x + 18, m.y + 52, m.w - 36, 36};
        fill_card(cr, inp, kBgInput, kAccent, 7.0);
        draw_text(
            cr, preset_name_input_.empty() ? "e.g. midnight_velvet" : preset_name_input_,
            inp.x + 10, inp.y + 9, "Sans 10", preset_name_input_.empty() ? kFgMuted : kFg);

        auto save_now = [this]() {
            if (!preset_name_input_.empty()) {
                active_tuning_.voice_id = current_voice_opt().voice_id;
                store_.save_custom_profile(preset_name_input_, active_tuning_);
                rebuild_voice_options(true);
                studio_status_text_ = "Saved custom preset '" + preset_name_input_ + "'";
            }
            preset_modal_open_ = false;
            focus_field_ = FocusField::Editor;
        };

        Rect b_save{m.x + 18, m.y + 112, 110, 36};
        rounded_rect_path(cr, b_save, 8.0);
        set_color(cr, kAccent);
        api_.cairo_fill(cr);
        draw_text(cr, "Save Preset", b_save.x + 18, b_save.y + 9, "Sans Bold 9.5", kWhite);
        buttons_.push_back(ButtonHit{"pr_save", b_save, save_now});

        Rect b_cancel{m.x + 138, m.y + 112, 90, 36};
        rounded_rect_path(cr, b_cancel, 8.0);
        set_color(cr, kBgInput);
        api_.cairo_fill(cr);
        draw_text(cr, "Cancel", b_cancel.x + 22, b_cancel.y + 9, "Sans 9.5", kFg);
        buttons_.push_back(ButtonHit{"pr_cancel", b_cancel, [this]() {
            preset_modal_open_ = false;
            focus_field_ = FocusField::Editor;
        }});
    }

    // ── X11 Window Setup, Painting, & Input Event Handling ───────────────────

    void setup_x11_window_metadata() {
        XStoreName(display_, window_, "Lume");
        Atom net_wm_name = XInternAtom(display_, "_NET_WM_NAME", False);
        Atom utf8_str = XInternAtom(display_, "UTF8_STRING", False);
        const char* title = "Lume";
        XChangeProperty(
            display_, window_, net_wm_name, utf8_str, 8, PropModeReplace,
            reinterpret_cast<const unsigned char*>(title), 4);

        XClassHint* ch = XAllocClassHint();
        if (ch) {
            ch->res_name = const_cast<char*>("lume");
            ch->res_class = const_cast<char*>("Lume");
            XSetClassHint(display_, window_, ch);
            XFree(ch);
        }

        XSizeHints* sh = XAllocSizeHints();
        if (sh) {
            sh->flags = PMinSize;
            sh->min_width = 860;
            sh->min_height = 620;
            XSetWMNormalHints(display_, window_, sh);
            XFree(sh);
        }

        wm_delete_ = XInternAtom(display_, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display_, window_, &wm_delete_, 1);

        // Set 32x32 ARGB _NET_WM_ICON directly from faceted Lume GEM geometry
        std::vector<unsigned long> icon_data(2 + 32 * 32, 0);
        icon_data[0] = 32;
        icon_data[1] = 32;
        for (int py = 0; py < 32; ++py) {
            for (int px = 0; px < 32; ++px) {
                double nx = (px - 15.5) / 15.5;
                double ny = (py - 15.5) / 15.5;
                unsigned long argb = 0xFF13162BUL;
                if (std::fabs(nx) > 0.88 || std::fabs(ny) > 0.88) {
                    argb = 0xFFF35670UL;
                } else if (ny >= -0.65 && ny <= -0.20 && std::fabs(nx) <= (0.45 + (ny + 0.65) * 0.8)) {
                    argb = 0xFFFAB2C0UL;
                } else if (ny > -0.20 && ny <= 0.72 && std::fabs(nx) <= 0.80 * (1.0 - (ny + 0.20) / 0.94)) {
                    argb = (nx < 0) ? 0xFFF07B92UL : 0xFFDA3B59UL;
                }
                icon_data[2 + static_cast<size_t>(py * 32 + px)] = argb;
            }
        }
        Atom net_icon = XInternAtom(display_, "_NET_WM_ICON", False);
        XChangeProperty(
            display_, window_, net_icon, XA_CARDINAL, 32, PropModeReplace,
            reinterpret_cast<const unsigned char*>(icon_data.data()), static_cast<int>(icon_data.size()));
    }

    void paint_x11() {
        if (!win_surface_) return;
        cairo_surface_t* back = api_.cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width_, height_);
        cairo_t* cr = api_.cairo_create(back);
        draw_frame(cr);
        api_.cairo_destroy(cr);

        cairo_t* xcr = api_.cairo_create(win_surface_);
        api_.cairo_set_source_surface(xcr, back, 0.0, 0.0);
        api_.cairo_paint(xcr);
        api_.cairo_destroy(xcr);
        api_.cairo_surface_flush(win_surface_);
        api_.cairo_surface_destroy(back);
        XFlush(display_);
    }

    void close_x11() noexcept {
        if (win_surface_) {
            api_.cairo_surface_destroy(win_surface_);
            win_surface_ = nullptr;
        }
        if (display_) {
            if (window_) {
                XDestroyWindow(display_, window_);
                window_ = 0;
            }
            XCloseDisplay(display_);
            display_ = nullptr;
        }
    }

    void apply_eq_canvas_drag(double mx, double my) {
        const double x0 = eq_canvas_rect_.x + 42.0;
        const double x1 = eq_canvas_rect_.x + eq_canvas_rect_.w - 24.0;
        const double y0 = eq_canvas_rect_.y + 14.0;
        const double y1 = eq_canvas_rect_.y + eq_canvas_rect_.h - 22.0;
        if (drag_eq_band_ < 0) {
            double best = 1e9;
            for (size_t i = 0; i < lume::kNumEqBands; ++i) {
                double bx = x0 + (static_cast<double>(i) / static_cast<double>(lume::kNumEqBands - 1)) * (x1 - x0);
                double d = std::fabs(bx - mx);
                if (d < best) { best = d; drag_eq_band_ = static_cast<int>(i); }
            }
        }
        double frac = std::clamp((my - y0) / std::max(1.0, y1 - y0), 0.0, 1.0);
        double gain = std::round((12.0 - frac * 24.0) * 2.0) / 2.0;
        active_tuning_.eq[static_cast<size_t>(drag_eq_band_)] = gain;
        sync_dsp_from_tuning();
        needs_redraw_ = true;
    }

    void apply_eq_fader_drag(size_t band_idx, double my) {
        const Rect& sr = eq_slider_rects_[band_idx];
        double frac = std::clamp((my - (sr.y + 4.0)) / 52.0, 0.0, 1.0);
        active_tuning_.eq[band_idx] = std::round((12.0 - frac * 24.0) * 2.0) / 2.0;
        sync_dsp_from_tuning();
        needs_redraw_ = true;
    }

    void apply_hslider_drag(const Rect& sr, int lo, int hi, int& out_val, double mx) {
        double frac = std::clamp((mx - (sr.x + 6.0)) / std::max(1.0, sr.w - 12.0), 0.0, 1.0);
        out_val = static_cast<int>(std::llround(lo + frac * (hi - lo)));
        sync_dsp_from_tuning();
        needs_redraw_ = true;
    }

    bool handle_x11_event(XEvent& ev) {
        switch (ev.type) {
            case ClientMessage:
                if (static_cast<Atom>(ev.xclient.data.l[0]) == wm_delete_) {
                    return false;
                }
                break;

            case ConfigureNotify:
                if (ev.xconfigure.width != width_ || ev.xconfigure.height != height_) {
                    width_ = std::max(860, ev.xconfigure.width);
                    height_ = std::max(620, ev.xconfigure.height);
                    if (win_surface_) {
                        api_.cairo_xlib_surface_set_size(win_surface_, width_, height_);
                    }
                    needs_redraw_ = true;
                }
                break;

            case Expose:
                needs_redraw_ = true;
                break;

            case MotionNotify: {
                mouse_x_ = ev.xmotion.x;
                mouse_y_ = ev.xmotion.y;
                if (drag_target_ == DragTarget::EqCanvas) {
                    apply_eq_canvas_drag(mouse_x_, mouse_y_);
                } else if (drag_target_ >= DragTarget::EqSlider0 && drag_target_ <= DragTarget::EqSlider4) {
                    size_t idx = static_cast<size_t>(static_cast<int>(drag_target_) - static_cast<int>(DragTarget::EqSlider0));
                    apply_eq_fader_drag(idx, mouse_y_);
                } else if (drag_target_ == DragTarget::Pitch) {
                    apply_hslider_drag(pitch_slider_rect_, -30, 30, active_tuning_.pitch_hz, mouse_x_);
                } else if (drag_target_ == DragTarget::Pace) {
                    apply_hslider_drag(pace_slider_rect_, -30, 40, active_tuning_.rate_pct, mouse_x_);
                } else if (drag_target_ == DragTarget::Volume) {
                    apply_hslider_drag(vol_slider_rect_, -25, 25, active_tuning_.volume_pct, mouse_x_);
                } else if (studio_mode_ && eq_canvas_rect_.contains(mouse_x_, mouse_y_)) {
                    const double x0 = eq_canvas_rect_.x + 42.0;
                    const double x1 = eq_canvas_rect_.x + eq_canvas_rect_.w - 24.0;
                    int hov = -1;
                    for (size_t i = 0; i < lume::kNumEqBands; ++i) {
                        double bx = x0 + (static_cast<double>(i) / static_cast<double>(lume::kNumEqBands - 1)) * (x1 - x0);
                        if (std::fabs(bx - mouse_x_) <= 22.0) { hov = static_cast<int>(i); break; }
                    }
                    hover_eq_band_ = hov;
                } else {
                    hover_eq_band_ = -1;
                }
                needs_redraw_ = true;
                break;
            }

            case ButtonPress: {
                double bx = ev.xbutton.x;
                double by = ev.xbutton.y;
                mouse_x_ = bx;
                mouse_y_ = by;
                needs_redraw_ = true;

                // Mouse wheel scrolling (Button4 = up, Button5 = down)
                if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                    int dir = (ev.xbutton.button == Button4) ? -1 : 1;
                    if (dropdown_open_ != DropdownKind::None) {
                        dropdown_scroll_ = std::max(0, dropdown_scroll_ + dir * 2);
                    } else if (library_modal_open_) {
                        library_scroll_ = std::max(0, library_scroll_ + dir * 2);
                    } else if (!studio_mode_) {
                        double max_s = std::max(0.0, reader_content_h_ - (reader_card_rect_.h - 40.0));
                        reader_scroll_y_ = std::clamp(reader_scroll_y_ + dir * 48.0, 0.0, max_s);
                    }
                    break;
                }

                if (ev.xbutton.button != Button1) break;

                // 1. Active Dropdown Overlay click
                if (dropdown_open_ != DropdownKind::None) {
                    for (size_t i = 0; i < dropdown_item_rects_.size(); ++i) {
                        if (dropdown_item_rects_[i].contains(bx, by)) {
                            int chosen = dropdown_scroll_ + static_cast<int>(i);
                            auto fn = dropdown_on_pick_;
                            dropdown_open_ = DropdownKind::None;
                            if (fn && chosen < static_cast<int>(dropdown_items_.size())) fn(chosen);
                            return true;
                        }
                    }
                    dropdown_open_ = DropdownKind::None;
                    break;
                }

                // 2. Preset Modal click
                if (preset_modal_open_) {
                    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
                        if ((it->id == "pr_save" || it->id == "pr_cancel") && it->rect.contains(bx, by)) {
                            it->action();
                            return true;
                        }
                    }
                    break;
                }

                // 3. Library Modal click
                if (library_modal_open_) {
                    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
                        if (it->id.rfind("lib_", 0) == 0 && it->rect.contains(bx, by)) {
                            it->action();
                            return true;
                        }
                    }
                    if (library_list_rect_.contains(bx, by) && !library_filtered_.empty()) {
                        int row = static_cast<int>((by - (library_list_rect_.y + 4.0)) / 30.0);
                        int picked = library_scroll_ + row;
                        if (picked >= 0 && picked < static_cast<int>(library_filtered_.size())) {
                            if (picked == library_selected_) {
                                std::string p = library_filtered_[static_cast<size_t>(picked)].path;
                                library_modal_open_ = false;
                                focus_field_ = FocusField::Editor;
                                load_book_path(p);
                            } else {
                                library_selected_ = picked;
                            }
                        }
                    }
                    break;
                }

                // 4. Registered Buttons
                for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
                    if (it->rect.contains(bx, by)) {
                        it->action();
                        return true;
                    }
                }

                // 5. Studio Sliders, EQ Curve, & Search Input
                if (studio_mode_) {
                    if (studio_search_rect_.contains(bx, by)) {
                        focus_field_ = FocusField::StudioSearch;
                        break;
                    }
                    focus_field_ = FocusField::Editor;
                    if (eq_canvas_rect_.contains(bx, by)) {
                        drag_target_ = DragTarget::EqCanvas;
                        drag_eq_band_ = -1;
                        apply_eq_canvas_drag(bx, by);
                        break;
                    }
                    for (size_t i = 0; i < lume::kNumEqBands; ++i) {
                        if (eq_slider_rects_[i].contains(bx, by)) {
                            drag_target_ = static_cast<DragTarget>(static_cast<int>(DragTarget::EqSlider0) + static_cast<int>(i));
                            apply_eq_fader_drag(i, by);
                            return true;
                        }
                    }
                    if (pitch_slider_rect_.contains(bx, by)) {
                        drag_target_ = DragTarget::Pitch;
                        apply_hslider_drag(pitch_slider_rect_, -30, 30, active_tuning_.pitch_hz, bx);
                        break;
                    }
                    if (pace_slider_rect_.contains(bx, by)) {
                        drag_target_ = DragTarget::Pace;
                        apply_hslider_drag(pace_slider_rect_, -30, 40, active_tuning_.rate_pct, bx);
                        break;
                    }
                    if (vol_slider_rect_.contains(bx, by)) {
                        drag_target_ = DragTarget::Volume;
                        apply_hslider_drag(vol_slider_rect_, -25, 25, active_tuning_.volume_pct, bx);
                        break;
                    }
                } else {
                    focus_field_ = FocusField::Editor;
                    // Right-edge Chapter Bookmark Strip seek
                    if (chapters_.size() > 1 && bookmark_strip_rect_.contains(bx, by)) {
                        double rel = std::clamp(
                            (by - bookmark_strip_rect_.y) / std::max(1.0, bookmark_strip_rect_.h), 0.0, 0.9999);
                        select_chapter(static_cast<int>(rel * chapters_.size()));
                        break;
                    }
                    // Click any sentence in live Reader to jump and read immediately!
                    for (const auto& sh : sentence_hits_) {
                        if (sh.rect.contains(bx, by)) {
                            active_speak_chunk_ = sh.chunk_idx;
                            if (engine_.is_playing()) {
                                engine_.seek_chunk(sh.chunk_idx);
                            } else {
                                start_playback_from(sh.chunk_idx);
                            }
                            break;
                        }
                    }
                }
                break;
            }

            case ButtonRelease:
                drag_target_ = DragTarget::None;
                drag_eq_band_ = -1;
                needs_redraw_ = true;
                break;

            case KeyPress: {
                char buf[32] = {0};
                KeySym ks = 0;
                int len = XLookupString(&ev.xkey, buf, sizeof(buf) - 1, &ks, nullptr);
                bool ctrl = (ev.xkey.state & ControlMask) != 0;
                needs_redraw_ = true;

                if (ks == XK_Escape) {
                    if (dropdown_open_ != DropdownKind::None) {
                        dropdown_open_ = DropdownKind::None;
                    } else if (preset_modal_open_) {
                        preset_modal_open_ = false;
                        focus_field_ = FocusField::Editor;
                    } else if (library_modal_open_) {
                        library_modal_open_ = false;
                        focus_field_ = FocusField::Editor;
                    } else {
                        stop_playback();
                    }
                    break;
                }

                if (ctrl && (ks == XK_Return || ks == XK_KP_Enter)) {
                    toggle_play_pause();
                    break;
                }
                if (ctrl && (ks == XK_o || ks == XK_O)) {
                    open_library_modal();
                    break;
                }
                if (ctrl && (ks == XK_e || ks == XK_E)) {
                    studio_mode_ = !studio_mode_;
                    dropdown_open_ = DropdownKind::None;
                    break;
                }
                if (ctrl && (ks == XK_v || ks == XK_V) && !studio_mode_ && !library_modal_open_) {
                    std::string clip = read_system_clipboard();
                    if (!clip.empty()) {
                        stop_playback();
                        set_editor_text(std::move(clip));
                        status_text_ = "Pasted clipboard text";
                    }
                    break;
                }

                if (preset_modal_open_) {
                    if (ks == XK_Return) {
                        if (!preset_name_input_.empty()) {
                            active_tuning_.voice_id = current_voice_opt().voice_id;
                            store_.save_custom_profile(preset_name_input_, active_tuning_);
                            rebuild_voice_options(true);
                            studio_status_text_ = "Saved custom preset '" + preset_name_input_ + "'";
                        }
                        preset_modal_open_ = false;
                        focus_field_ = FocusField::Editor;
                    } else if (ks == XK_BackSpace) {
                        utf8_pop_back(preset_name_input_);
                    } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32) {
                        preset_name_input_.append(buf, static_cast<size_t>(len));
                    }
                    break;
                }

                if (library_modal_open_) {
                    if (ks == XK_Up && library_selected_ > 0) {
                        --library_selected_;
                        if (library_selected_ < library_scroll_) library_scroll_ = library_selected_;
                    } else if (ks == XK_Down && library_selected_ + 1 < static_cast<int>(library_filtered_.size())) {
                        ++library_selected_;
                        if (library_selected_ >= library_scroll_ + 10) library_scroll_ = library_selected_ - 9;
                    } else if (ks == XK_Return && !library_filtered_.empty()) {
                        std::string p = library_filtered_[static_cast<size_t>(library_selected_)].path;
                        library_modal_open_ = false;
                        focus_field_ = FocusField::Editor;
                        load_book_path(p);
                    } else if (ks == XK_BackSpace) {
                        utf8_pop_back(library_query_);
                        filter_library_entries();
                    } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32) {
                        library_query_.append(buf, static_cast<size_t>(len));
                        filter_library_entries();
                    }
                    break;
                }

                if (studio_mode_ && focus_field_ == FocusField::StudioSearch) {
                    if (ks == XK_BackSpace) {
                        utf8_pop_back(studio_search_query_);
                        apply_voice_filter();
                    } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32) {
                        studio_search_query_.append(buf, static_cast<size_t>(len));
                        apply_voice_filter();
                    }
                    break;
                }

                // Reader keyboard navigation & direct prose typing
                if (!studio_mode_) {
                    if (engine_.is_playing()) {
                        if (ks == XK_Left) { skip_sentence(-1); break; }
                        if (ks == XK_Right) { skip_sentence(1); break; }
                        if (ks == XK_space) { toggle_play_pause(); break; }
                    } else {
                        if (ks == XK_BackSpace) {
                            if (has_user_text_ && !editor_text_.empty()) {
                                utf8_pop_back(editor_text_);
                                if (editor_text_.empty()) has_user_text_ = false;
                            }
                        } else if (ks == XK_Return || ks == XK_KP_Enter) {
                            has_user_text_ = true;
                            editor_text_.push_back('\n');
                        } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32 && !ctrl) {
                            has_user_text_ = true;
                            editor_text_.append(buf, static_cast<size_t>(len));
                        }
                    }
                }
                break;
            }
            default:
                break;
        }
        return true;
    }
};

void print_gui_help() {
    std::cout
        << "usage: lume-gui [options]\n\n"
        << "Lume " << LUME_VERSION_STRING << " Native C++20 & CUDA Desktop Voice Reader and 5-Band Studio\n\n"
        << "options:\n"
        << "  -h, --help                         Show this help message and exit\n"
        << "  --book PATH                        Pre-load a TXT, MD, EPUB, PDF, or chapter folder\n"
        << "  --studio                           Open directly onto the docked Studio & 5-Band EQ tab\n"
        << "  --self-test                        Run deterministic UI, Cairo/Pango, and DSP self-test\n"
        << "  --render-screenshots R.png S.png   Render headless Reader and Studio PNG views\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::string book_arg;
        bool open_studio = false;
        bool self_test = false;
        std::string shot_reader;
        std::string shot_studio;

        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "-h" || a == "--help") {
                print_gui_help();
                return 0;
            } else if (a == "--book" && i + 1 < argc) {
                book_arg = argv[++i];
            } else if (a == "--studio") {
                open_studio = true;
            } else if (a == "--self-test") {
                self_test = true;
            } else if (a == "--render-screenshots" && i + 2 < argc) {
                shot_reader = argv[++i];
                shot_studio = argv[++i];
            }
        }

        LumeStudioGui app;
        if (!book_arg.empty()) {
            app.open_book_on_start(book_arg);
        }
        app.set_mode(open_studio);

        if (!shot_reader.empty() || !shot_studio.empty()) {
            return app.render_headless_screenshots(shot_reader, shot_studio) ? 0 : 1;
        }
        if (self_test) {
            auto tmp = std::filesystem::temp_directory_path();
            auto r_png = (tmp / "lume_selftest_reader.png").string();
            auto s_png = (tmp / "lume_selftest_studio.png").string();
            bool ok = app.render_headless_screenshots(r_png, s_png);
            std::error_code ec;
            bool exists_ok = std::filesystem::file_size(r_png, ec) > 5000 &&
                             std::filesystem::file_size(s_png, ec) > 5000;
            std::filesystem::remove(r_png, ec);
            std::filesystem::remove(s_png, ec);
            if (!ok || !exists_ok) {
                std::cerr << "lume-gui --self-test: headless Cairo/Pango render failed\n";
                return 1;
            }
            if (const char* disp = std::getenv("DISPLAY"); disp && *disp) {
                app.run_x11_loop(180);
            }
            std::cout << "lume-gui --self-test: PASS\n";
            return 0;
        }

        return app.run_x11_loop(0);
    } catch (const std::exception& ex) {
        std::cerr << "lume-gui: error: " << ex.what() << "\n";
        return 1;
    }
}
