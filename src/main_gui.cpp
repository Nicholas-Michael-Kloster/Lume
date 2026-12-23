#include "lume/audio_engine.hpp"
#include "lume/book_loader.hpp"
#include "lume/cuda_dsp.hpp"
#include "lume/dsp.hpp"
#include "lume/profiles.hpp"
#include "lume/tts.hpp"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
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
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

// ── Dynamic Cairo + Pango-Cairo C ABI Table ──────────────────────────────────

struct cairo_surface_t;
struct cairo_t;
struct cairo_pattern_t;
struct PangoLayout;
struct PangoFontDescription;

struct PangoRectangle {
    int x;
    int y;
    int width;
    int height;
};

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
    unsigned char* (*cairo_image_surface_get_data)(cairo_surface_t*) = nullptr;
    int (*cairo_image_surface_get_stride)(cairo_surface_t*) = nullptr;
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
    void (*pango_layout_index_to_pos)(PangoLayout*, int, PangoRectangle*) = nullptr;
    int (*pango_layout_xy_to_index)(PangoLayout*, int, int, int*, int*) = nullptr;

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
               sym(cairo_lib, "cairo_image_surface_get_data", cairo_image_surface_get_data) &&
               sym(cairo_lib, "cairo_image_surface_get_stride", cairo_image_surface_get_stride) &&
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
               sym(pango_lib, "pango_layout_index_to_pos", pango_layout_index_to_pos) &&
               sym(pango_lib, "pango_layout_xy_to_index", pango_layout_xy_to_index) &&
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

// ── Ubuntu / Libadwaita Light & Minimal Palette ──────────────────────────────
constexpr Color kBg            = hex_rgb(0xF6F5F4);  // Ubuntu warm light canvas
constexpr Color kBgHeader      = hex_rgb(0xFAFAFA);  // Unified light HeaderBar
constexpr Color kBgCard        = hex_rgb(0xFFFFFF);  // Crisp white paper surface
constexpr Color kBgCardIdle    = hex_rgb(0xFCFCFB);  // Quiet unfocused paper
constexpr Color kBgPlot        = hex_rgb(0xFAF9F7);  // Light acoustic graph canvas
constexpr Color kBgControl     = hex_rgb(0xECEAE6);  // Soft stone pill control
constexpr Color kBgHover       = hex_rgb(0xE1DED8);  // Tactile hover state
constexpr Color kBgSegTrack    = hex_rgb(0xEAE7E2);  // Segmented switcher capsule
constexpr Color kBorder        = hex_rgb(0xDFDCD6);  // Subtle hairline border
constexpr Color kBorderStrong  = hex_rgb(0xCFCBC3);  // Active pill / modal border
constexpr Color kFg            = hex_rgb(0x1E1E20);  // Warm deep charcoal ink
constexpr Color kFgMuted       = hex_rgb(0x6B6A70);  // Calm secondary ink
constexpr Color kFgPlaceholder = hex_rgb(0x9A999F);  // Gentle placeholder text
constexpr Color kAccent        = hex_rgb(0xE34560);  // Faceted Ruby primary accent
constexpr Color kAccentHov     = hex_rgb(0xCF3650);  // Ruby hover
constexpr Color kFocusHalo     = hex_rgb(0xE34560, 0.16);
constexpr Color kSelectionBg   = hex_rgb(0xFCE8EC);  // Soft rose selection wash
constexpr Color kSpeakHl       = hex_rgb(0xFDF0F2);  // Active spoken sentence highlight
constexpr Color kWhite         = hex_rgb(0xFFFFFF);

constexpr double kHeaderHeight = 46.0;
constexpr const char* kEditorFont = "Ubuntu Sans, Cantarell, Sans 12";
constexpr const char* kPlaceholderText =
    "Click here to type or paste text, or open a book...";

constexpr std::array<const char*, 4> kAuditionLines{{
    "Clear light and balanced warmth make long chapters effortless to listen to.",
    "Drag any point along the curve to shape warmth, presence, and air in real time.",
    "Every voice profile remembers your preferred balance automatically.",
    "Subtle room air keeps spoken consonants natural at low volume.",
}};

struct Rect {
    double x = 0, y = 0, w = 0, h = 0;
    [[nodiscard]] bool contains(double px, double py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

struct MotifWmHints {
    unsigned long flags;
    unsigned long functions;
    unsigned long decorations;
    long input_mode;
    unsigned long status;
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

bool is_utf8_cont(unsigned char c) noexcept {
    return (c & 0xC0U) == 0x80U;
}

size_t utf8_clamp_pos(const std::string& s, size_t pos) noexcept {
    pos = std::min(pos, s.size());
    while (pos > 0 && is_utf8_cont(static_cast<unsigned char>(s[pos]))) {
        --pos;
    }
    return pos;
}

size_t utf8_prev_pos(const std::string& s, size_t pos) noexcept {
    pos = utf8_clamp_pos(s, pos);
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 && is_utf8_cont(static_cast<unsigned char>(s[pos]))) {
        --pos;
    }
    return pos;
}

size_t utf8_next_pos(const std::string& s, size_t pos) noexcept {
    pos = utf8_clamp_pos(s, pos);
    if (pos >= s.size()) return s.size();
    ++pos;
    while (pos < s.size() && is_utf8_cont(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
    return pos;
}

void utf8_pop_back(std::string& s) {
    if (s.empty()) return;
    size_t prev = utf8_prev_pos(s, s.size());
    s.erase(prev);
}

// ── Minimal Light Ubuntu C++20 Lume Application ──────────────────────────────

class LumeStudioGui {
public:
    LumeStudioGui() {
        if (!api_.load()) {
            throw std::runtime_error("Could not load libcairo.so.2 / libpangocairo-1.0.so.0");
        }
        wakeup_fd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        last_caret_reset_ = std::chrono::steady_clock::now();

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

    bool render_headless_screenshots(const std::string& reader_png, const std::string& studio_png) {
        width_ = 980;
        height_ = 660;
        window_focused_ = true;
        focus_field_ = FocusField::Editor;
        reset_caret_blink();

        if (!has_user_text_) {
            set_editor_text(
                "Chapter 1. Clear Light and Spoken Prose\n\n"
                "Lume synthesizes the opening sentence in under four hundred milliseconds while subsequent "
                "paragraphs stream ahead quietly in memory. Shape warmth, body, presence, and air in real time "
                "without interrupting the voice.\n\n"
                "Click anywhere in the page to edit, or click any sentence while listening to jump directly there.");
            rebuild_reader_chunks();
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
        width_ = 980;
        height_ = 660;

        XSetWindowAttributes swa{};
        swa.background_pixel = 0xF6F5F4;
        swa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                         PointerMotionMask | StructureNotifyMask | FocusChangeMask | LeaveWindowMask;

        window_ = XCreateWindow(
            display_, root, 180, 110,
            static_cast<unsigned int>(width_), static_cast<unsigned int>(height_),
            0, CopyFromParent, InputOutput, CopyFromParent,
            CWBackPixel | CWEventMask, &swa);

        init_x11_cursors();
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
            bool blinking_caret = window_focused_ && has_active_text_focus();
            int timeout_ms = animating ? 16 : (auto_quit_ms > 0 ? 40 : (blinking_caret ? 500 : -1));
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
            if (animating || (rc == 0 && blinking_caret)) {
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
    enum class FocusField { None, Editor, LibrarySearch, PresetName };
    enum class DragTarget { None, EqCanvas, Pitch, Pace, Volume };
    enum class CursorKind { Arrow, IBeam, Hand, ResizeNWSE, ResizeNESW, ResizeWE, ResizeNS };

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
    lume::ProfileStore store_{};
    lume::ProgressStore progress_{};
    lume::AudioEngine engine_{};
    lume::AudioEngine preview_engine_{};

    Display* display_ = nullptr;
    int screen_ = 0;
    Window window_ = 0;
    Atom wm_delete_ = 0;
    cairo_surface_t* win_surface_ = nullptr;
    int width_ = 980;
    int height_ = 660;
    int wakeup_fd_ = -1;
    bool needs_redraw_ = true;
    bool window_focused_ = true;
    bool window_maximized_ = false;
    Time last_header_click_time_ = 0;
    bool close_requested_ = false;

    Cursor cur_arrow_ = 0;
    Cursor cur_ibeam_ = 0;
    Cursor cur_hand_ = 0;
    Cursor cur_nwse_ = 0;
    Cursor cur_nesw_ = 0;
    Cursor cur_we_ = 0;
    Cursor cur_ns_ = 0;
    CursorKind active_cursor_ = CursorKind::Arrow;

    std::mutex ev_mtx_;
    std::deque<UiEvent> ev_queue_;

    // UI state
    bool studio_mode_ = false;
    bool library_modal_open_ = false;
    bool preset_modal_open_ = false;
    DropdownKind dropdown_open_ = DropdownKind::None;
    Rect dropdown_anchor_{};
    std::vector<std::string> dropdown_items_;
    std::function<void(int)> dropdown_on_pick_;
    int dropdown_scroll_ = 0;

    FocusField focus_field_ = FocusField::Editor;
    std::chrono::steady_clock::time_point last_caret_reset_;
    DragTarget drag_target_ = DragTarget::None;
    int drag_eq_band_ = -1;
    int hover_eq_band_ = -1;
    double mouse_x_ = -1.0, mouse_y_ = -1.0;

    std::vector<lume::VoiceInfo> raw_voices_;
    std::vector<VoiceOption> all_voice_opts_;
    int selected_voice_idx_ = 0;
    int gender_filter_ = 0;  // 0 = All, 1 = Female, 2 = Male

    bool fx_enabled_ = true;
    lume::VoiceProfile active_tuning_{};
    int reader_speed_offset_pct_ = 0;
    std::string reader_speed_label_ = "1.0x";
    std::string status_text_;
    double progress_pct_ = 0.0;
    size_t audition_idx_ = 0;

    // Editor, cursor, selection & live sentence state
    bool has_user_text_ = false;
    std::string editor_text_;
    size_t editor_cursor_ = 0;
    bool editor_select_all_ = false;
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

    // Frame hitboxes
    std::vector<ButtonHit> buttons_;
    std::vector<SentenceHit> sentence_hits_;
    Rect eq_canvas_rect_{};
    Rect pitch_slider_rect_{};
    Rect pace_slider_rect_{};
    Rect vol_slider_rect_{};
    Rect bookmark_strip_rect_{};
    Rect reader_card_rect_{};
    Rect reader_vp_rect_{};
    Rect library_search_rect_{};
    Rect library_list_rect_{};
    Rect preset_input_rect_{};
    std::vector<Rect> dropdown_item_rects_;

    bool has_active_text_focus() const noexcept {
        if (preset_modal_open_) return focus_field_ == FocusField::PresetName;
        if (library_modal_open_) return focus_field_ == FocusField::LibrarySearch;
        if (!studio_mode_ && !engine_.is_playing()) return focus_field_ == FocusField::Editor;
        return false;
    }

    void reset_caret_blink() noexcept {
        last_caret_reset_ = std::chrono::steady_clock::now();
    }

    bool is_caret_visible_now() const noexcept {
        if (!window_focused_ || !has_active_text_focus()) return false;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - last_caret_reset_).count();
        return ((ms / 500) % 2) == 0;
    }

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
                    progress_pct_ = (ev.total > 0)
                        ? (100.0 * static_cast<double>(ev.idx) / static_cast<double>(ev.total))
                        : 0.0;
                    status_text_ = std::to_string(ev.idx) + " / " + std::to_string(ev.total);
                    break;
                case UiEvent::Done:
                    active_speak_chunk_.reset();
                    if (!chapters_.empty() && chapter_idx_ + 1 < static_cast<int>(chapters_.size())) {
                        select_chapter(chapter_idx_ + 1);
                        start_playback_from(0);
                    } else {
                        progress_pct_ = 0.0;
                        status_text_.clear();
                    }
                    break;
                case UiEvent::Error:
                    active_speak_chunk_.reset();
                    status_text_ = ev.text;
                    break;
                case UiEvent::PreviewDone:
                    break;
                case UiEvent::PreviewError:
                    status_text_ = ev.text;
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
        std::string prev_label = (keep_current && selected_voice_idx_ < static_cast<int>(all_voice_opts_.size()))
            ? all_voice_opts_[static_cast<size_t>(selected_voice_idx_)].label
            : "";

        all_voice_opts_.clear();
        auto disp_names = store_.get_display_names();
        std::string pref_id = store_.preferred_voice_id();

        std::optional<VoiceOption> pref_opt;
        std::vector<VoiceOption> local_exclusives;
        std::vector<VoiceOption> natives;
        std::vector<VoiceOption> neurals;

        auto is_local_exclusive_id = [](const std::string& vid) {
            return vid.rfind("kokoro:local_", 0) == 0;
        };

        for (const auto& v : raw_voices_) {
            std::string gender = v.gender.empty() ? "Female" : v.gender;
            if (gender_filter_ == 1 && gender != "Female") continue;
            if (gender_filter_ == 2 && gender != "Male") continue;

            std::string disp = v.friendly_name;
            auto dit = disp_names.find(v.short_name);
            if (dit != disp_names.end() && !dit->second.empty()) disp = dit->second;
            std::string lbl = v.is_native
                ? (disp + " (" + gender + ")")
                : (disp + " (" + gender + ", " + v.locale + ")");

            VoiceOption opt{lbl, v.short_name, gender, false, ""};
            if (is_local_exclusive_id(v.short_name)) {
                local_exclusives.push_back(std::move(opt));
            } else if (v.short_name == pref_id && !pref_opt) {
                pref_opt = opt;
            } else if (v.is_native) {
                natives.push_back(std::move(opt));
            } else {
                neurals.push_back(std::move(opt));
            }
        }

        // Order: 1. Local custom manifest voices, 2. Preferred voice, 3. User custom presets, 4. Local engines, 5. Cloud voices
        for (auto& le : local_exclusives) all_voice_opts_.push_back(std::move(le));
        if (pref_opt) all_voice_opts_.push_back(*pref_opt);
        if (gender_filter_ != 2) {
            for (const auto& [cname, cprof] : store_.list_custom_profiles()) {
                std::string title = cprof.display_name.empty() ? cname : cprof.display_name;
                all_voice_opts_.push_back(VoiceOption{
                    title + " (Female, Preset)",
                    cprof.voice_id,
                    "Female",
                    true,
                    cname,
                });
            }
        }
        for (auto& n : natives) all_voice_opts_.push_back(std::move(n));
        for (auto& n : neurals) all_voice_opts_.push_back(std::move(n));

        selected_voice_idx_ = 0;
        if (!prev_label.empty()) {
            for (size_t i = 0; i < all_voice_opts_.size(); ++i) {
                if (all_voice_opts_[i].label == prev_label) {
                    selected_voice_idx_ = static_cast<int>(i);
                    break;
                }
            }
        }
        load_selected_voice_profile();
    }

    const VoiceOption& current_voice_opt() const {
        static const VoiceOption kFallback{"Zoe x Natasha (Native 3D)", "ZoeNatasha-3D", "Female", false, ""};
        if (all_voice_opts_.empty()) return kFallback;
        int idx = std::clamp(selected_voice_idx_, 0, static_cast<int>(all_voice_opts_.size()) - 1);
        return all_voice_opts_[static_cast<size_t>(idx)];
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
        editor_cursor_ = editor_text_.size();
        editor_select_all_ = false;
        reader_scroll_y_ = 0.0;
        rebuild_reader_chunks();
        reset_caret_blink();
    }

    void insert_at_editor_cursor(std::string_view piece) {
        if (piece.empty()) return;
        if (!has_user_text_ || editor_select_all_) {
            editor_text_.clear();
            editor_cursor_ = 0;
            editor_select_all_ = false;
        }
        editor_cursor_ = utf8_clamp_pos(editor_text_, editor_cursor_);
        editor_text_.insert(editor_cursor_, piece.data(), piece.size());
        editor_cursor_ += piece.size();
        has_user_text_ = !editor_text_.empty();
        reset_caret_blink();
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
            } else {
                engine_.pause();
            }
            needs_redraw_ = true;
            return;
        }
        start_playback_from(0);
    }

    void start_playback_from(size_t chunk_index) {
        preview_engine_.stop();
        if (!has_user_text_ || editor_text_.empty()) {
            focus_field_ = FocusField::Editor;
            reset_caret_blink();
            needs_redraw_ = true;
            return;
        }
        rebuild_reader_chunks();
        if (reader_chunks_.empty()) return;

        sync_dsp_from_tuning();
        const auto& opt = current_voice_opt();
        int eff_rate = fx_enabled_
            ? std::clamp(reader_speed_offset_pct_ + active_tuning_.rate_pct, -60, 120)
            : reader_speed_offset_pct_;
        int eff_pitch = fx_enabled_ ? active_tuning_.pitch_hz : 0;

        active_speak_chunk_ = std::min(chunk_index, reader_chunks_.size() - 1);
        engine_.play_text(editor_text_, opt.voice_id, eff_rate, eff_pitch, 0, 0, *active_speak_chunk_);
        needs_redraw_ = true;
    }

    void stop_playback() {
        engine_.stop();
        preview_engine_.stop();
        active_speak_chunk_.reset();
        progress_pct_ = 0.0;
        status_text_.clear();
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
        reset_caret_blink();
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
        std::vector<std::string> cmd{"zenity", "--file-selection", "--title=Open Book"};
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
        if (loaded.empty()) return;
        book_path_ = path;
        chapters_ = std::move(loaded);
        int saved = progress_.get_chapter(path);
        select_chapter(std::clamp(saved, 0, static_cast<int>(chapters_.size()) - 1));
        needs_redraw_ = true;
    }

    void select_chapter(int idx) {
        if (chapters_.empty()) return;
        stop_playback();
        chapter_idx_ = std::clamp(idx, 0, static_cast<int>(chapters_.size()) - 1);
        set_editor_text(chapters_[static_cast<size_t>(chapter_idx_)].text);
        editor_cursor_ = 0;
        if (!book_path_.empty()) {
            progress_.save_chapter(book_path_, chapter_idx_);
        }
    }

    void preview_tuned() {
        engine_.stop();
        if (preview_engine_.is_playing()) {
            preview_engine_.stop();
            needs_redraw_ = true;
            return;
        }
        const char* line = kAuditionLines[audition_idx_ % kAuditionLines.size()];
        ++audition_idx_;
        sync_dsp_from_tuning();
        const auto& opt = current_voice_opt();
        int r = fx_enabled_ ? active_tuning_.rate_pct : 0;
        int p = fx_enabled_ ? active_tuning_.pitch_hz : 0;
        preview_engine_.play_text(line, opt.voice_id, r, p, 0, 0, 0);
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

    void fill_card(cairo_t* cr, Rect r, Color fill, Color border, double radius = 10.0, double border_w = 1.0) {
        rounded_rect_path(cr, r, radius);
        set_color(cr, fill);
        api_.cairo_fill_preserve(cr);
        set_color(cr, border);
        api_.cairo_set_line_width(cr, border_w);
        api_.cairo_stroke(cr);
    }

    void draw_focus_card(cairo_t* cr, Rect r, bool focused, double radius = 10.0) {
        if (focused && window_focused_) {
            Rect halo{r.x - 2.0, r.y - 2.0, r.w + 4.0, r.h + 4.0};
            rounded_rect_path(cr, halo, radius + 2.0);
            set_color(cr, kFocusHalo);
            api_.cairo_set_line_width(cr, 4.0);
            api_.cairo_stroke(cr);
            fill_card(cr, r, kBgCard, kAccent, radius, 1.8);
        } else {
            fill_card(cr, r, kBgCardIdle, kBorder, radius, 1.0);
        }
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
        int line_spacing_px = 4) {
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
        int line_spacing_px = 4) {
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

    void draw_chevron_down(cairo_t* cr, double cx, double cy, Color c) {
        api_.cairo_new_path(cr);
        api_.cairo_move_to(cr, cx - 3.6, cy - 1.6);
        api_.cairo_line_to(cr, cx, cy + 2.2);
        api_.cairo_line_to(cr, cx + 3.6, cy - 1.6);
        set_color(cr, c);
        api_.cairo_set_line_width(cr, 1.5);
        api_.cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        api_.cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        api_.cairo_stroke(cr);
    }

    void draw_button(
        cairo_t* cr,
        const std::string& id,
        Rect r,
        std::string_view label,
        bool primary,
        std::function<void()> on_click,
        bool chevron = false,
        bool register_hit = true) {
        bool hovered = register_hit && dropdown_open_ == DropdownKind::None &&
                       !library_modal_open_ && !preset_modal_open_ && r.contains(mouse_x_, mouse_y_);
        Color bg = primary ? (hovered ? kAccentHov : kAccent) : (hovered ? kBgHover : kBgControl);
        Color fg = primary ? kWhite : kFg;

        rounded_rect_path(cr, r, 8.0);
        set_color(cr, bg);
        api_.cairo_fill(cr);

        const char* font = primary ? "Ubuntu Sans, Sans Bold 10" : "Ubuntu Sans, Sans 10";
        if (chevron) {
            draw_text(cr, label, r.x + 12.0, r.y + (r.h - 16.0) * 0.5, font, fg, static_cast<int>(r.w - 30.0), true);
            draw_chevron_down(cr, r.x + r.w - 13.0, r.y + r.h * 0.5, kFgMuted);
        } else {
            auto [tw, th] = measure_text(cr, label, font);
            double tx = r.x + std::max(8.0, (r.w - tw) * 0.5);
            double ty = r.y + (r.h - th) * 0.5;
            draw_text(cr, label, tx, ty, font, fg, static_cast<int>(r.w - 12), true);
        }

        if (register_hit) {
            buttons_.push_back(ButtonHit{id, r, std::move(on_click)});
        }
    }

    // Standalone Faceted Ruby GEM (no dark square box; replaces centered "Lume" title lettering)
    void draw_bare_gem(cairo_t* cr, double x, double y, double sz) {
        double s = sz / 96.0;
        double ox = x + (sz - 96.0 * s) * 0.5 - 2.0 * s;
        double oy = y + (sz - 88.0 * s) * 0.5 - 6.0 * s;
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
        poly({{31, 18}, {50, 35}, {19, 35}}, hex_rgb(0xF48B9F));
        poly({{31, 18}, {69, 18}, {50, 35}}, hex_rgb(0xFBC0CC));
        poly({{69, 18}, {81, 35}, {50, 35}}, hex_rgb(0xEA637E));
        poly({{5, 35}, {19, 35}, {50, 77}, {50, 92}}, hex_rgb(0xD2314F));
        poly({{81, 35}, {95, 35}, {50, 92}, {50, 77}}, hex_rgb(0xDA3B59));
        poly({{19, 35}, {50, 35}, {50, 77}}, hex_rgb(0xF07B92));
        poly({{50, 35}, {81, 35}, {50, 77}}, hex_rgb(0xE15873));

        // Crisp facet highlights
        set_color(cr, Color{1.0, 1.0, 1.0, 0.55});
        api_.cairo_set_line_width(cr, std::max(0.7, 1.1 * s));
        api_.cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        auto seg = [&](double x0, double y0, double x1, double y1) {
            auto [p0x, p0y] = pt(x0, y0);
            auto [p1x, p1y] = pt(x1, y1);
            api_.cairo_move_to(cr, p0x, p0y);
            api_.cairo_line_to(cr, p1x, p1y);
        };
        api_.cairo_new_path(cr);
        seg(24, 10, 76, 10); seg(76, 10, 95, 35); seg(95, 35, 50, 92); seg(50, 92, 5, 35); seg(5, 35, 24, 10);
        seg(5, 35, 95, 35); seg(50, 35, 50, 77);
        api_.cairo_stroke(cr);

        // Crown smile
        set_color(cr, hex_rgb(0x3B242E));
        api_.cairo_set_line_width(cr, std::max(1.1, 2.7 * s));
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

    // ── Complete Minimal Ubuntu Light Frame Layout ───────────────────────────

    void draw_frame(cairo_t* cr) {
        buttons_.clear();
        sentence_hits_.clear();
        dropdown_item_rects_.clear();

        // Warm Ubuntu Light canvas
        api_.cairo_rectangle(cr, 0, 0, width_, height_);
        set_color(cr, kBg);
        api_.cairo_fill(cr);

        // 1. Unified Single Light Ubuntu HeaderBar (46px)
        api_.cairo_rectangle(cr, 0, 0, width_, kHeaderHeight);
        set_color(cr, kBgHeader);
        api_.cairo_fill(cr);
        api_.cairo_move_to(cr, 0, kHeaderHeight + 0.5);
        api_.cairo_line_to(cr, width_, kHeaderHeight + 0.5);
        set_color(cr, kBorder);
        api_.cairo_set_line_width(cr, 1.0);
        api_.cairo_stroke(cr);

        // Left: Calm Ubuntu Segmented Switcher (Reader | Equalizer)
        Rect seg_track{18.0, 8.0, 178.0, 30.0};
        rounded_rect_path(cr, seg_track, 8.0);
        set_color(cr, kBgSegTrack);
        api_.cairo_fill(cr);

        auto draw_seg = [&](const char* id, Rect sr, const char* lbl, bool active, std::function<void()> fn) {
            if (active) {
                fill_card(cr, sr, kBgCard, kBorderStrong, 6.5, 1.0);
            } else if (sr.contains(mouse_x_, mouse_y_) && dropdown_open_ == DropdownKind::None) {
                rounded_rect_path(cr, sr, 6.5);
                set_color(cr, hex_rgb(0xE2DFD9));
                api_.cairo_fill(cr);
            }
            const char* fnt = active ? "Ubuntu Sans, Sans Bold 9.5" : "Ubuntu Sans, Sans 9.5";
            auto [tw, th] = measure_text(cr, lbl, fnt);
            draw_text(cr, lbl, sr.x + (sr.w - tw) * 0.5, sr.y + (sr.h - th) * 0.5, fnt, active ? kFg : kFgMuted);
            buttons_.push_back(ButtonHit{id, sr, std::move(fn)});
        };

        draw_seg("tab_reader", Rect{seg_track.x + 2.0, seg_track.y + 2.0, 84.0, 26.0}, "Reader", !studio_mode_, [this]() {
            studio_mode_ = false;
            preview_engine_.stop();
            dropdown_open_ = DropdownKind::None;
            focus_field_ = FocusField::Editor;
            reset_caret_blink();
        });
        draw_seg("tab_studio", Rect{seg_track.x + 88.0, seg_track.y + 2.0, 88.0, 26.0}, "Equalizer", studio_mode_, [this]() {
            studio_mode_ = true;
            dropdown_open_ = DropdownKind::None;
            focus_field_ = FocusField::None;
        });

        // Center: Standalone Faceted Ruby GEM (replaces centered "Lume" lettering)
        draw_bare_gem(cr, width_ * 0.5 - 11.5, 11.5, 23.0);

        // Right: Native Ubuntu Yaru circular window controls (minimize, maximize, close)
        draw_window_controls(cr);

        // Whisper-thin 2px playback progress line under header only when speaking
        if (progress_pct_ > 0.2) {
            double pw = std::clamp(progress_pct_ / 100.0, 0.0, 1.0) * width_;
            api_.cairo_rectangle(cr, 0, kHeaderHeight, pw, 2.0);
            set_color(cr, kAccent);
            api_.cairo_fill(cr);
        }

        if (!studio_mode_) {
            draw_reader_view(cr);
        } else {
            draw_equalizer_view(cr);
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

        // Crisp 1px outer window frame border for clean CSD separation on light wallpapers
        if (!window_maximized_) {
            api_.cairo_rectangle(cr, 0.5, 0.5, width_ - 1.0, height_ - 1.0);
            set_color(cr, kBorderStrong);
            api_.cairo_set_line_width(cr, 1.0);
            api_.cairo_stroke(cr);
        }
    }

    void draw_window_controls(cairo_t* cr) {
        const double cy = kHeaderHeight * 0.5;
        double cx = width_ - 26.0;

        auto circle_btn = [&](const char* id, double center_x, bool is_close, auto draw_glyph, std::function<void()> fn) {
            Rect r{center_x - 13.0, cy - 13.0, 26.0, 26.0};
            bool hov = dropdown_open_ == DropdownKind::None && !library_modal_open_ &&
                       !preset_modal_open_ && r.contains(mouse_x_, mouse_y_);
            api_.cairo_new_path(cr);
            api_.cairo_arc(cr, center_x, cy, 12.0, 0, 6.2831853);
            set_color(cr, hov ? (is_close ? kAccent : kBgHover) : kBgControl);
            api_.cairo_fill(cr);

            set_color(cr, (hov && is_close) ? kWhite : kFg);
            api_.cairo_set_line_width(cr, 1.5);
            api_.cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            draw_glyph(center_x, cy);
            buttons_.push_back(ButtonHit{id, r, std::move(fn)});
        };

        // Close (x)
        circle_btn("win_close", cx, true, [&](double x, double y) {
            api_.cairo_new_path(cr);
            api_.cairo_move_to(cr, x - 3.6, y - 3.6);
            api_.cairo_line_to(cr, x + 3.6, y + 3.6);
            api_.cairo_move_to(cr, x + 3.6, y - 3.6);
            api_.cairo_line_to(cr, x - 3.6, y + 3.6);
            api_.cairo_stroke(cr);
        }, [this]() { close_requested_ = true; });

        // Maximize ([])
        cx -= 34.0;
        circle_btn("win_max", cx, false, [&](double x, double y) {
            api_.cairo_new_path(cr);
            api_.cairo_rectangle(cr, x - 3.8, y - 3.8, 7.6, 7.6);
            api_.cairo_stroke(cr);
        }, [this]() { toggle_window_maximize(); });

        // Minimize (-)
        cx -= 34.0;
        circle_btn("win_min", cx, false, [&](double x, double y) {
            api_.cairo_new_path(cr);
            api_.cairo_move_to(cr, x - 4.0, y + 0.5);
            api_.cairo_line_to(cr, x + 4.0, y + 0.5);
            api_.cairo_stroke(cr);
        }, [this]() {
            if (display_ && window_) XIconifyWindow(display_, window_, screen_);
        });
    }

    void draw_reader_view(cairo_t* cr) {
        const double pad_x = 22.0;
        double y = kHeaderHeight + 14.0;

        // Minimal Single Toolbar Row
        bool playing = engine_.is_playing();
        bool active_play = playing && !engine_.is_paused();
        std::string play_lbl = active_play ? "Pause" : (engine_.is_paused() ? "Resume" : "Play");

        double lx = pad_x;
        draw_button(cr, "btn_play", Rect{lx, y, 84.0, 34.0}, play_lbl, true, [this]() { toggle_play_pause(); });
        lx += 92.0;

        if (playing) {
            draw_button(cr, "btn_stop", Rect{lx, y, 60.0, 34.0}, "Stop", false, [this]() { stop_playback(); });
            lx += 66.0;
            draw_button(cr, "btn_prev_sent", Rect{lx, y, 32.0, 34.0}, "<", false, [this]() { skip_sentence(-1); });
            lx += 36.0;
            draw_button(cr, "btn_next_sent", Rect{lx, y, 32.0, 34.0}, ">", false, [this]() { skip_sentence(1); });
            lx += 40.0;
        }

        // Right-aligned quiet document actions (Open, Paste, and Clear only when non-empty)
        double rx = width_ - pad_x;
        if (has_user_text_ || !chapters_.empty()) {
            rx -= 58.0;
            draw_button(cr, "btn_clear", Rect{rx, y, 58.0, 34.0}, "Clear", false, [this]() {
                stop_playback();
                chapters_.clear();
                book_path_.clear();
                editor_text_.clear();
                editor_cursor_ = 0;
                editor_select_all_ = false;
                has_user_text_ = false;
                reader_chunks_.clear();
                reader_scroll_y_ = 0.0;
                focus_field_ = FocusField::Editor;
                reset_caret_blink();
            });
            rx -= 8.0;
        }
        rx -= 62.0;
        draw_button(cr, "btn_paste", Rect{rx, y, 62.0, 34.0}, "Paste", false, [this]() {
            std::string clip = read_system_clipboard();
            if (!clip.empty()) {
                stop_playback();
                set_editor_text(std::move(clip));
                focus_field_ = FocusField::Editor;
            }
        });
        rx -= 74.0;
        draw_button(cr, "btn_open_book", Rect{rx, y, 66.0, 34.0}, "Open", false, [this]() {
            open_library_modal();
        });

        // Clean Voice + Speed + All/Female/Male filter pills in middle space
        double avail_mid = std::max(260.0, (rx - 14.0) - lx);
        double speed_w = 64.0;
        double gender_w = 152.0;
        double voice_w = std::clamp(avail_mid - speed_w - gender_w - 16.0, 150.0, 290.0);

        Rect voice_r{lx, y, voice_w, 34.0};
        draw_button(cr, "dd_voice", voice_r, current_voice_opt().label, false, [this, voice_r]() {
            open_voice_dropdown(voice_r);
        }, true);

        Rect speed_r{lx + voice_w + 8.0, y, speed_w, 34.0};
        draw_button(cr, "dd_speed", speed_r, reader_speed_label_, false, [this, speed_r]() {
            open_speed_dropdown(speed_r);
        }, true);

        Rect gshell{speed_r.x + speed_r.w + 8.0, y, gender_w, 34.0};
        rounded_rect_path(cr, gshell, 8.0);
        set_color(cr, kBgControl);
        api_.cairo_fill(cr);
        const char* glabels[3] = {"All", "Female", "Male"};
        const double gwidths[3] = {38.0, 62.0, 48.0};
        double gx = gshell.x + 2.0;
        for (int gi = 0; gi < 3; ++gi) {
            Rect gr{gx, gshell.y + 2.0, gwidths[gi], gshell.h - 4.0};
            bool active = (gender_filter_ == gi);
            bool hov = dropdown_open_ == DropdownKind::None && !library_modal_open_ && gr.contains(mouse_x_, mouse_y_);
            if (active) {
                fill_card(cr, gr, kBgCard, kBorderStrong, 6.0);
            } else if (hov) {
                rounded_rect_path(cr, gr, 6.0);
                set_color(cr, Color{1.0, 1.0, 1.0, 0.55});
                api_.cairo_fill(cr);
            }
            auto [gtw, gth] = measure_text(cr, glabels[gi], active ? "Ubuntu Sans, Sans Bold 9" : "Ubuntu Sans, Sans 9");
            draw_text(
                cr, glabels[gi], gr.x + (gr.w - gtw) * 0.5, gr.y + (gr.h - gth) * 0.5,
                active ? "Ubuntu Sans, Sans Bold 9" : "Ubuntu Sans, Sans 9",
                active ? kFg : kFgMuted);
            buttons_.push_back(ButtonHit{"gender_" + std::to_string(gi), gr, [this, gi]() {
                if (gender_filter_ != gi) {
                    gender_filter_ = gi;
                    rebuild_voice_options(true);
                }
            }});
            gx += gwidths[gi];
        }

        y += 46.0;

        // Contextual Chapter Bar (only visible when a multi-chapter book is open)
        if (chapters_.size() > 1) {
            Rect bb{pad_x, y, width_ - 2 * pad_x, 34.0};
            std::string btitle = std::filesystem::path(book_path_).stem().string();
            draw_text(cr, btitle, bb.x + 4, bb.y + 8, "Ubuntu Sans, Sans Bold 9.5", kFgMuted, static_cast<int>(bb.w * 0.45), true);

            double nav_r = bb.x + bb.w;
            draw_button(cr, "ch_next", Rect{nav_r - 30, bb.y + 2, 30, 30}, ">", false, [this]() {
                if (chapter_idx_ + 1 < static_cast<int>(chapters_.size())) select_chapter(chapter_idx_ + 1);
            });
            Rect ch_dd{nav_r - 36 - 220, bb.y + 2, 220, 30};
            std::string ch_lbl = std::to_string(chapter_idx_ + 1) + ". " +
                                 chapters_[static_cast<size_t>(chapter_idx_)].title;
            draw_button(cr, "dd_chapter", ch_dd, ch_lbl, false, [this, ch_dd]() {
                open_chapter_dropdown(ch_dd);
            }, true);
            draw_button(cr, "ch_prev", Rect{ch_dd.x - 36, bb.y + 2, 30, 30}, "<", false, [this]() {
                if (chapter_idx_ > 0) select_chapter(chapter_idx_ - 1);
            });
            y += 42.0;
        }

        // Main Paper Text Box with Explicit Focus Ring, Outer Halo, & Blinking Caret
        reader_card_rect_ = Rect{pad_x, y, width_ - 2 * pad_x, std::max(180.0, height_ - y - 20.0)};
        bool editor_focused = !playing && !library_modal_open_ && !preset_modal_open_ &&
                              dropdown_open_ == DropdownKind::None && (focus_field_ == FocusField::Editor);
        draw_focus_card(cr, reader_card_rect_, editor_focused, 12.0);

        // Slim right-edge bookmark ticks for multi-chapter books
        bookmark_strip_rect_ = Rect{
            reader_card_rect_.x + reader_card_rect_.w - 18.0,
            reader_card_rect_.y + 10.0,
            12.0,
            reader_card_rect_.h - 20.0,
        };
        if (chapters_.size() > 1) {
            double slot_h = bookmark_strip_rect_.h / static_cast<double>(chapters_.size());
            double tab_h = std::clamp(slot_h - 2.0, 4.0, 20.0);
            for (size_t i = 0; i < chapters_.size(); ++i) {
                double ty = bookmark_strip_rect_.y + i * slot_h + (slot_h - tab_h) * 0.5;
                bool is_cur = (static_cast<int>(i) == chapter_idx_);
                Rect tab{bookmark_strip_rect_.x + (is_cur ? 1.0 : 4.0), ty, is_cur ? 8.0 : 5.0, tab_h};
                rounded_rect_path(cr, tab, 2.5);
                set_color(cr, is_cur ? kAccent : kBorderStrong);
                api_.cairo_fill(cr);
            }
        }

        // Prose Viewport
        reader_vp_rect_ = Rect{
            reader_card_rect_.x + 26.0,
            reader_card_rect_.y + 22.0,
            reader_card_rect_.w - 52.0,
            reader_card_rect_.h - 44.0,
        };
        const Rect& vp = reader_vp_rect_;

        api_.cairo_save(cr);
        api_.cairo_rectangle(cr, vp.x - 2.0, vp.y - 2.0, vp.w + 4.0, vp.h + 4.0);
        api_.cairo_clip(cr);

        if (playing || active_speak_chunk_.has_value()) {
            // Interactive clickable sentence spans during playback
            if (reader_chunks_.empty()) rebuild_reader_chunks();
            double cy = vp.y - reader_scroll_y_;
            double active_y_top = -1.0, active_y_bot = -1.0;

            for (size_t i = 0; i < reader_chunks_.size(); ++i) {
                auto [tw, th] = measure_text(
                    cr, reader_chunks_[i].text, kEditorFont, static_cast<int>(vp.w - 18), 6);
                double block_h = th + 12.0;
                Rect srect{vp.x, cy, vp.w - 4.0, block_h};
                bool is_act = active_speak_chunk_.has_value() && (*active_speak_chunk_ == i);
                if (is_act) {
                    active_y_top = cy + reader_scroll_y_ - vp.y;
                    active_y_bot = active_y_top + block_h;
                }

                if (cy + block_h >= vp.y - 24.0 && cy <= vp.y + vp.h + 24.0) {
                    bool hov = dropdown_open_ == DropdownKind::None && !library_modal_open_ &&
                               vp.contains(mouse_x_, mouse_y_) && srect.contains(mouse_x_, mouse_y_);
                    if (is_act) {
                        rounded_rect_path(cr, srect, 7.0);
                        set_color(cr, kSpeakHl);
                        api_.cairo_fill(cr);
                        rounded_rect_path(cr, Rect{srect.x, srect.y + 3.0, 3.0, srect.h - 6.0}, 1.5);
                        set_color(cr, kAccent);
                        api_.cairo_fill(cr);
                    } else if (hov) {
                        rounded_rect_path(cr, srect, 7.0);
                        set_color(cr, kBgPlot);
                        api_.cairo_fill(cr);
                    }
                    draw_text(
                        cr, reader_chunks_[i].text, srect.x + 10.0, srect.y + 6.0,
                        kEditorFont, kFg, static_cast<int>(vp.w - 22), false, 6);
                    sentence_hits_.push_back(SentenceHit{i, srect});
                }
                cy += block_h + 4.0;
            }
            reader_content_h_ = (cy + reader_scroll_y_) - vp.y;

            if (active_y_top >= 0.0) {
                if (active_y_bot > reader_scroll_y_ + vp.h - 24.0) {
                    reader_scroll_y_ = std::max(0.0, active_y_bot - vp.h * 0.65);
                } else if (active_y_top < reader_scroll_y_ + 12.0) {
                    reader_scroll_y_ = std::max(0.0, active_y_top - 24.0);
                }
            }
        } else {
            // Editable Text Area with Pango Layout Cursor & Blinking Caret
            PangoLayout* layout = api_.pango_cairo_create_layout(cr);
            PangoFontDescription* desc = api_.pango_font_description_from_string(kEditorFont);
            api_.pango_layout_set_font_description(layout, desc);
            api_.pango_layout_set_width(layout, static_cast<int>(vp.w - 8.0) * PANGO_SCALE);
            api_.pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
            api_.pango_layout_set_spacing(layout, 6 * PANGO_SCALE);

            bool empty = (!has_user_text_ || editor_text_.empty());
            if (empty) {
                api_.pango_layout_set_text(layout, kPlaceholderText, static_cast<int>(std::strlen(kPlaceholderText)));
            } else {
                api_.pango_layout_set_text(layout, editor_text_.data(), static_cast<int>(editor_text_.size()));
            }

            int pw = 0, ph = 0;
            api_.pango_layout_get_pixel_size(layout, &pw, &ph);
            reader_content_h_ = static_cast<double>(ph) + 24.0;

            if (!empty && editor_select_all_ && editor_focused) {
                rounded_rect_path(cr, Rect{vp.x - 2.0, vp.y - reader_scroll_y_ - 2.0, std::min(vp.w, pw + 8.0), ph + 4.0}, 4.0);
                set_color(cr, kSelectionBg);
                api_.cairo_fill(cr);
            }

            set_color(cr, empty ? kFgPlaceholder : kFg);
            api_.cairo_move_to(cr, vp.x, vp.y - reader_scroll_y_);
            api_.pango_cairo_show_layout(cr, layout);

            // Draw blinking text cursor (caret) when focused
            if (editor_focused && is_caret_visible_now()) {
                double cx_px = vp.x;
                double cy_px = vp.y - reader_scroll_y_;
                double ch_px = 21.0;
                if (!empty) {
                    size_t clamped = utf8_clamp_pos(editor_text_, editor_cursor_);
                    PangoRectangle cpos{};
                    api_.pango_layout_index_to_pos(layout, static_cast<int>(clamped), &cpos);
                    cx_px = vp.x + static_cast<double>(cpos.x) / PANGO_SCALE;
                    cy_px = (vp.y - reader_scroll_y_) + static_cast<double>(cpos.y) / PANGO_SCALE;
                    ch_px = std::max(18.0, static_cast<double>(cpos.height) / PANGO_SCALE);
                }
                rounded_rect_path(cr, Rect{cx_px, cy_px + 1.0, 2.0, ch_px - 2.0}, 1.0);
                set_color(cr, kAccent);
                api_.cairo_fill(cr);
            }

            api_.pango_font_description_free(desc);
            api_.g_object_unref(layout);
        }
        api_.cairo_restore(cr);

        // Minimal Scrollbar Thumb
        if (reader_content_h_ > vp.h + 4.0) {
            double track_x = reader_card_rect_.x + reader_card_rect_.w - 11.0;
            double frac_h = std::clamp(vp.h / reader_content_h_, 0.08, 1.0);
            double thumb_h = vp.h * frac_h;
            double max_scroll = std::max(1.0, reader_content_h_ - vp.h);
            double thumb_y = vp.y + std::clamp(reader_scroll_y_ / max_scroll, 0.0, 1.0) * (vp.h - thumb_h);
            rounded_rect_path(cr, Rect{track_x, thumb_y, 4.5, thumb_h}, 2.25);
            set_color(cr, kBorderStrong);
            api_.cairo_fill(cr);
        }
    }

    int editor_byte_index_at(cairo_t* cr, double mx, double my) {
        if (!has_user_text_ || editor_text_.empty()) return 0;
        PangoLayout* layout = api_.pango_cairo_create_layout(cr);
        PangoFontDescription* desc = api_.pango_font_description_from_string(kEditorFont);
        api_.pango_layout_set_font_description(layout, desc);
        api_.pango_layout_set_width(layout, static_cast<int>(reader_vp_rect_.w - 8.0) * PANGO_SCALE);
        api_.pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        api_.pango_layout_set_spacing(layout, 6 * PANGO_SCALE);
        api_.pango_layout_set_text(layout, editor_text_.data(), static_cast<int>(editor_text_.size()));

        int rel_x = static_cast<int>(std::max(0.0, mx - reader_vp_rect_.x) * PANGO_SCALE);
        int rel_y = static_cast<int>(std::max(0.0, my - (reader_vp_rect_.y - reader_scroll_y_)) * PANGO_SCALE);
        int idx = 0, trailing = 0;
        api_.pango_layout_xy_to_index(layout, rel_x, rel_y, &idx, &trailing);
        size_t pos = utf8_clamp_pos(editor_text_, static_cast<size_t>(std::max(0, idx)));
        for (int t = 0; t < trailing; ++t) {
            pos = utf8_next_pos(editor_text_, pos);
        }

        api_.pango_font_description_free(desc);
        api_.g_object_unref(layout);
        return static_cast<int>(pos);
    }

    // ── Minimal Light Ubuntu Equalizer View ──────────────────────────────────

    void draw_equalizer_view(cairo_t* cr) {
        const double pad_x = 22.0;
        const double full_w = width_ - 2 * pad_x;
        double y = kHeaderHeight + 14.0;

        // 1. Single Quiet Control Row (Voice, Curve, Space, Reset, Toggle Switch)
        Rect v_dd{pad_x, y, 260.0, 34.0};
        draw_button(cr, "st_voice_dd", v_dd, current_voice_opt().label, false, [this, v_dd]() {
            open_voice_dropdown(v_dd);
        }, true);

        std::string matched_curve = "Custom Curve";
        for (const auto& [k, c] : store_.list_eq_curves()) {
            if (c.eq == active_tuning_.eq) { matched_curve = c.label; break; }
        }
        Rect curve_dd{v_dd.x + v_dd.w + 8.0, y, 168.0, 34.0};
        draw_button(cr, "st_curve_dd", curve_dd, matched_curve, false, [this, curve_dd]() {
            open_eq_curve_dropdown(curve_dd);
        }, true);

        auto fx_presets = store_.list_effect_presets();
        std::string fx_lbl = fx_presets.count(active_tuning_.effect)
            ? fx_presets[active_tuning_.effect].label
            : active_tuning_.effect;
        Rect sfx_dd{curve_dd.x + curve_dd.w + 8.0, y, 190.0, 34.0};
        draw_button(cr, "st_fx_dd", sfx_dd, fx_lbl, false, [this, sfx_dd]() {
            open_fx_dropdown(sfx_dd);
        }, true);

        // Right-aligned Ubuntu pill toggle switch + Reset
        Rect sw_r{width_ - pad_x - 46.0, y + 5.0, 46.0, 24.0};
        rounded_rect_path(cr, sw_r, 12.0);
        set_color(cr, fx_enabled_ ? kAccent : kBorderStrong);
        api_.cairo_fill(cr);
        double knob_x = fx_enabled_ ? (sw_r.x + sw_r.w - 12.0) : (sw_r.x + 12.0);
        api_.cairo_new_path(cr);
        api_.cairo_arc(cr, knob_x, sw_r.y + 12.0, 9.0, 0, 6.2831853);
        set_color(cr, kWhite);
        api_.cairo_fill(cr);
        buttons_.push_back(ButtonHit{"st_fx_enable", Rect{sw_r.x - 4, y, 54, 34}, [this]() {
            fx_enabled_ = !fx_enabled_;
            sync_dsp_from_tuning();
        }});

        draw_button(cr, "st_flat", Rect{sw_r.x - 78.0, y, 66.0, 34.0}, "Reset", false, [this]() {
            const auto& vid = current_voice_opt().voice_id;
            store_.reset_voice_override(vid);
            active_tuning_ = store_.get_repo_voice_default(vid);
            fx_enabled_ = true;
            sync_dsp_from_tuning();
        });

        y += 48.0;

        // 2. Spacious Interactive 5-Band Parametric Curve Card (single clean card, no nested border)
        double footer_h = 56.0;
        double card_h = std::max(260.0, height_ - y - footer_h - 28.0);
        eq_canvas_rect_ = Rect{pad_x, y, full_w, card_h};
        draw_eq_curve_and_spectrum(cr, eq_canvas_rect_);

        y += card_h + 14.0;

        // 3. Clean Single Footer Row: Pitch, Speed, Volume sliders + Preview & Save
        Rect foot{pad_x, y, full_w, footer_h};
        fill_card(cr, foot, kBgCard, kBorder, 12.0);

        double right_btns_w = 186.0;
        double sliders_avail = std::max(360.0, foot.w - right_btns_w - 44.0);
        double sw = (sliders_avail - 36.0) / 3.0;
        double sx = foot.x + 18.0;
        double sy = foot.y + 16.0;

        pitch_slider_rect_ = draw_compact_slider(cr, sx, sy, sw, "Pitch", active_tuning_.pitch_hz, -30, 30, "Hz");
        pace_slider_rect_  = draw_compact_slider(cr, sx + sw + 18.0, sy, sw, "Speed", active_tuning_.rate_pct, -30, 40, "%");
        vol_slider_rect_   = draw_compact_slider(cr, sx + 2 * (sw + 18.0), sy, sw, "Gain", active_tuning_.volume_pct, -25, 25, "%");

        double bx = foot.x + foot.w - 14.0;
        bx -= 74.0;
        draw_button(cr, "st_save_p", Rect{bx, foot.y + 11.0, 74.0, 34.0}, "Save", false, [this]() {
            active_tuning_.voice_id = current_voice_opt().voice_id;
            store_.save_voice_override(current_voice_opt().voice_id, active_tuning_);
            preset_name_input_.clear();
            preset_modal_open_ = true;
            focus_field_ = FocusField::PresetName;
            reset_caret_blink();
        });
        bx -= 96.0;
        bool prev_playing = preview_engine_.is_playing();
        draw_button(
            cr, "aud_tuned", Rect{bx, foot.y + 11.0, 88.0, 34.0},
            prev_playing ? "Stop" : "Preview", true, [this]() { preview_tuned(); });
    }

    Rect draw_compact_slider(
        cairo_t* cr, double x, double y, double w,
        const char* label, int val, int lo, int hi, const char* unit) {
        draw_text(cr, label, x, y + 3.0, "Ubuntu Sans, Sans 9.5", kFgMuted);
        char vbuf[32];
        std::snprintf(vbuf, sizeof(vbuf), "%+d%s", val, unit);
        auto [vw, vh] = measure_text(cr, vbuf, "Ubuntu Sans Mono, Monospace 8.5");
        draw_text(cr, vbuf, x + w - vw, y + 4.0, "Ubuntu Sans Mono, Monospace 8.5", kFgMuted);

        Rect track{x + 42.0, y + 9.0, std::max(54.0, w - 48.0 - vw), 4.0};
        rounded_rect_path(cr, track, 2.0);
        set_color(cr, kBgControl);
        api_.cairo_fill(cr);

        double frac = std::clamp(static_cast<double>(val - lo) / static_cast<double>(hi - lo), 0.0, 1.0);
        double zero_frac = std::clamp(static_cast<double>(0 - lo) / static_cast<double>(hi - lo), 0.0, 1.0);
        double kx = track.x + frac * track.w;
        double zx = track.x + zero_frac * track.w;

        rounded_rect_path(cr, Rect{std::min(kx, zx), track.y, std::max(2.0, std::fabs(kx - zx)), track.h}, 2.0);
        set_color(cr, kAccent);
        api_.cairo_fill(cr);

        api_.cairo_new_path(cr);
        api_.cairo_arc(cr, kx, track.y + 2.0, 6.5, 0, 6.2831853);
        set_color(cr, kWhite);
        api_.cairo_fill_preserve(cr);
        set_color(cr, kAccent);
        api_.cairo_set_line_width(cr, 2.0);
        api_.cairo_stroke(cr);

        return Rect{track.x - 6.0, y, track.w + 12.0, 24.0};
    }

    void draw_eq_curve_and_spectrum(cairo_t* cr, Rect r) {
        fill_card(cr, r, kBgCard, kBorder, 12.0);
        const double x0 = r.x + 68.0;
        const double x1 = r.x + r.w - 52.0;
        const double y0 = r.y + 28.0;
        const double y1 = r.y + r.h - 58.0;
        const double y_zero = 0.5 * (y0 + y1);

        // Delicate live 64-bin spectrum bars behind curve
        auto spec = preview_engine_.is_playing()
            ? preview_engine_.dsp().current_spectrum_db()
            : engine_.dsp().current_spectrum_db();
        double bin_step = (x1 - x0) / static_cast<double>(lume::kernels::kSpectrumBins);
        for (size_t b = 0; b < lume::kernels::kSpectrumBins; ++b) {
            float db = spec[b];
            double norm = std::clamp((db + 56.0) / 56.0, 0.0, 1.0);
            if (norm > 0.02) {
                double bh = norm * (y1 - y0);
                Rect bar{x0 + b * bin_step + 1.0, y1 - bh, std::max(1.5, bin_step - 2.0), bh};
                rounded_rect_path(cr, bar, 1.5);
                set_color(cr, Color{kAccent.r, kAccent.g, kAccent.b, 0.10 + 0.18 * norm});
                api_.cairo_fill(cr);
            }
        }

        // Clean horizontal dB hairlines (+12, 0, -12)
        for (int db : {12, 6, 0, -6, -12}) {
            double gy = y0 + ((12.0 - db) / 24.0) * (y1 - y0);
            api_.cairo_move_to(cr, x0, gy);
            api_.cairo_line_to(cr, x1, gy);
            set_color(cr, db == 0 ? kBorderStrong : hex_rgb(0xECE9E3));
            api_.cairo_set_line_width(cr, 1.0);
            api_.cairo_stroke(cr);
            if (db == 12 || db == 0 || db == -12) {
                std::string lbl = (db == 0) ? "0 dB" : (db > 0 ? "+12" : "-12");
                draw_text(cr, lbl, r.x + 12, gy - 7, "Ubuntu Sans, Sans 8.5", kFgPlaceholder);
            }
        }

        const auto& bands = lume::canonical_eq_bands();
        std::array<std::pair<double, double>, lume::kNumEqBands> pts{};
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            double px = x0 + (static_cast<double>(i) / static_cast<double>(lume::kNumEqBands - 1)) * (x1 - x0);
            double py = y0 + ((12.0 - active_tuning_.eq[i]) / 24.0) * (y1 - y0);
            pts[i] = {px, py};

            api_.cairo_move_to(cr, px, y0);
            api_.cairo_line_to(cr, px, y1);
            set_color(cr, hex_rgb(0xEFECE7));
            api_.cairo_set_line_width(cr, 1.0);
            api_.cairo_stroke(cr);

            // Band name + live dB readout cleanly stacked below graph
            std::string top_lbl = std::string(bands[i].label) + "  " + bands[i].hz_label;
            auto [lw, lh] = measure_text(cr, top_lbl, "Ubuntu Sans, Sans 8.5");
            draw_text(cr, top_lbl, px - lw * 0.5, y1 + 8.0, "Ubuntu Sans, Sans 8.5", kFgMuted);

            char db_buf[32];
            std::snprintf(db_buf, sizeof(db_buf), "%+.1f dB", active_tuning_.eq[i]);
            auto [vw, vh] = measure_text(cr, db_buf, "Ubuntu Sans Mono, Monospace 8.5");
            draw_text(
                cr, db_buf, px - vw * 0.5, y1 + 25.0, "Ubuntu Sans Mono, Monospace 8.5",
                std::fabs(active_tuning_.eq[i]) > 0.05 ? kAccent : kFgPlaceholder);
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

        // Soft ruby wash to 0 dB
        api_.cairo_new_path(cr);
        api_.cairo_move_to(cr, smooth.front().first, y_zero);
        for (auto [sx, sy] : smooth) api_.cairo_line_to(cr, sx, sy);
        api_.cairo_line_to(cr, smooth.back().first, y_zero);
        api_.cairo_close_path(cr);
        set_color(cr, Color{kAccent.r, kAccent.g, kAccent.b, fx_enabled_ ? 0.11 : 0.04});
        api_.cairo_fill(cr);

        // Response curve stroke
        api_.cairo_new_path(cr);
        for (size_t i = 0; i < smooth.size(); ++i) {
            if (i == 0) api_.cairo_move_to(cr, smooth[i].first, smooth[i].second);
            else api_.cairo_line_to(cr, smooth[i].first, smooth[i].second);
        }
        set_color(cr, fx_enabled_ ? kAccent : kBorderStrong);
        api_.cairo_set_line_width(cr, 2.2);
        api_.cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        api_.cairo_stroke(cr);

        // Clean draggable circular nodes
        for (size_t i = 0; i < lume::kNumEqBands; ++i) {
            bool act = (static_cast<int>(i) == drag_eq_band_) || (static_cast<int>(i) == hover_eq_band_);
            if (act) {
                api_.cairo_new_path(cr);
                api_.cairo_arc(cr, pts[i].first, pts[i].second, 11.0, 0, 6.2831853);
                set_color(cr, kFocusHalo);
                api_.cairo_fill(cr);
            }
            api_.cairo_new_path(cr);
            api_.cairo_arc(cr, pts[i].first, pts[i].second, act ? 6.8 : 5.5, 0, 6.2831853);
            set_color(cr, kWhite);
            api_.cairo_fill_preserve(cr);
            set_color(cr, fx_enabled_ ? kAccent : kFgMuted);
            api_.cairo_set_line_width(cr, 2.2);
            api_.cairo_stroke(cr);
        }
    }

    // ── Dropdowns & Clean Light Modals ───────────────────────────────────────

    void open_voice_dropdown(Rect anchor) {
        dropdown_open_ = DropdownKind::Voice;
        dropdown_anchor_ = anchor;
        dropdown_scroll_ = std::max(0, selected_voice_idx_ - 3);
        dropdown_items_.clear();
        for (const auto& v : all_voice_opts_) dropdown_items_.push_back(v.label);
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
            {"0.75x", -25}, {"0.85x", -15}, {"1.0x", 0}, {"1.15x", 15}, {"1.25x", 25}, {"1.5x", 50}, {"1.75x", 75},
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
        const bool is_voice = (dropdown_open_ == DropdownKind::Voice);
        const int max_vis = is_voice ? 14 : 10;
        const int vis = std::min(static_cast<int>(dropdown_items_.size()), max_vis);
        const double item_h = 30.0;
        const double min_w = is_voice ? 340.0 : 200.0;
        const double box_w = std::min(width_ - 28.0, std::max(min_w, dropdown_anchor_.w));
        const double box_h = vis * item_h + 10.0;
        double bx = std::max(14.0, std::min(dropdown_anchor_.x, width_ - box_w - 14.0));
        double by = dropdown_anchor_.y + dropdown_anchor_.h + 5.0;
        if (by + box_h > height_ - 10.0) {
            by = std::max(10.0, dropdown_anchor_.y - box_h - 5.0);
        }

        // Subtle elevation shadow
        rounded_rect_path(cr, Rect{bx, by + 3.0, box_w, box_h}, 10.0);
        set_color(cr, Color{0, 0, 0, 0.08});
        api_.cairo_fill(cr);

        fill_card(cr, Rect{bx, by, box_w, box_h}, kBgCard, kBorderStrong, 10.0);
        const int total_items = static_cast<int>(dropdown_items_.size());
        dropdown_scroll_ = std::clamp(dropdown_scroll_, 0, std::max(0, total_items - vis));
        const bool has_scroll = total_items > vis;
        const double right_pad = has_scroll ? 18.0 : 10.0;

        for (int i = 0; i < vis; ++i) {
            int real_idx = dropdown_scroll_ + i;
            Rect ir{bx + 5.0, by + 5.0 + i * item_h, box_w - right_pad, item_h};
            bool is_selected = is_voice && (real_idx == selected_voice_idx_);
            if (is_selected) {
                rounded_rect_path(cr, ir, 6.0);
                set_color(cr, kSpeakHl);
                api_.cairo_fill(cr);
            } else if (ir.contains(mouse_x_, mouse_y_)) {
                rounded_rect_path(cr, ir, 6.0);
                set_color(cr, kBgControl);
                api_.cairo_fill(cr);
            }
            draw_text(
                cr, dropdown_items_[static_cast<size_t>(real_idx)], ir.x + 10.0, ir.y + 6.0,
                is_selected ? "Ubuntu Sans, Sans Bold 9.5" : "Ubuntu Sans, Sans 9.5",
                is_selected ? kAccent : kFg, static_cast<int>(ir.w - 18.0), true);
            dropdown_item_rects_.push_back(ir);
        }

        // Visible scrollbar thumb when dropdown contains more items than visible window
        if (has_scroll) {
            double track_x = bx + box_w - 9.0;
            double track_y = by + 7.0;
            double track_h = box_h - 14.0;
            double thumb_h = std::max(24.0, track_h * (static_cast<double>(vis) / static_cast<double>(total_items)));
            double frac = static_cast<double>(dropdown_scroll_) / static_cast<double>(std::max(1, total_items - vis));
            double thumb_y = track_y + frac * (track_h - thumb_h);
            rounded_rect_path(cr, Rect{track_x, thumb_y, 4.5, thumb_h}, 2.25);
            set_color(cr, kBorderStrong);
            api_.cairo_fill(cr);
        }
    }

    void draw_single_line_input(cairo_t* cr, Rect r, std::string_view val, std::string_view placeholder, bool focused) {
        draw_focus_card(cr, r, focused, 8.0);
        bool empty = val.empty();
        auto [tw, th] = draw_text(
            cr, empty ? placeholder : val, r.x + 12.0, r.y + (r.h - 17.0) * 0.5,
            "Ubuntu Sans, Sans 10", empty ? kFgPlaceholder : kFg, static_cast<int>(r.w - 24.0), true);
        if (focused && is_caret_visible_now()) {
            double cx = r.x + 12.0 + (empty ? 0.0 : std::min(r.w - 26.0, static_cast<double>(tw) + 1.0));
            rounded_rect_path(cr, Rect{cx, r.y + 8.0, 2.0, r.h - 16.0}, 1.0);
            set_color(cr, kAccent);
            api_.cairo_fill(cr);
        }
    }

    void draw_library_modal(cairo_t* cr) {
        api_.cairo_rectangle(cr, 0, 0, width_, height_);
        set_color(cr, Color{0.10, 0.10, 0.12, 0.28});
        api_.cairo_fill(cr);

        Rect m{width_ * 0.5 - 270.0, height_ * 0.5 - 215.0, 540.0, 430.0};
        fill_card(cr, m, kBgCard, kBorderStrong, 14.0);
        draw_text(cr, "Open Book", m.x + 20.0, m.y + 16.0, "Ubuntu Sans, Sans Bold 11", kFg);

        library_search_rect_ = Rect{m.x + 20.0, m.y + 46.0, m.w - 40.0, 34.0};
        draw_single_line_input(
            cr, library_search_rect_, library_query_, "Filter library...",
            focus_field_ == FocusField::LibrarySearch);

        library_list_rect_ = Rect{m.x + 20.0, m.y + 90.0, m.w - 40.0, 276.0};
        fill_card(cr, library_list_rect_, kBgPlot, kBorder, 9.0);

        const int vis = 9;
        const double row_h = 30.0;
        library_scroll_ = std::clamp(
            library_scroll_, 0, std::max(0, static_cast<int>(library_filtered_.size()) - vis));

        if (library_filtered_.empty()) {
            draw_text(
                cr, "Choose a file or folder below (.epub, .pdf, .md, .txt).",
                library_list_rect_.x + 14.0, library_list_rect_.y + 16.0, "Ubuntu Sans, Sans 9.5", kFgMuted);
        } else {
            for (int i = 0; i < vis && (library_scroll_ + i) < static_cast<int>(library_filtered_.size()); ++i) {
                int idx = library_scroll_ + i;
                const auto& ent = library_filtered_[static_cast<size_t>(idx)];
                Rect rr{library_list_rect_.x + 4.0, library_list_rect_.y + 4.0 + i * row_h, library_list_rect_.w - 8.0, row_h - 2.0};
                bool sel = (idx == library_selected_);
                if (sel) {
                    rounded_rect_path(cr, rr, 6.0);
                    set_color(cr, kSelectionBg);
                    api_.cairo_fill(cr);
                }
                std::string lbl = ent.label + (ent.saved_chapter > 0 ? ("  (Ch. " + std::to_string(ent.saved_chapter + 1) + ")") : "");
                draw_text(
                    cr, lbl, rr.x + 10.0, rr.y + 6.0,
                    sel ? "Ubuntu Sans, Sans Bold 9.5" : "Ubuntu Sans, Sans 9.5",
                    sel ? kAccent : kFg, static_cast<int>(rr.w - 20.0), true);
            }
        }

        auto modal_btn = [&](const char* id, Rect br, const char* txt, bool prim, std::function<void()> fn) {
            rounded_rect_path(cr, br, 8.0);
            bool hov = br.contains(mouse_x_, mouse_y_);
            set_color(cr, prim ? (hov ? kAccentHov : kAccent) : (hov ? kBgHover : kBgControl));
            api_.cairo_fill(cr);
            const char* fnt = prim ? "Ubuntu Sans, Sans Bold 9.5" : "Ubuntu Sans, Sans 9.5";
            auto [tw, th] = measure_text(cr, txt, fnt);
            draw_text(cr, txt, br.x + (br.w - tw) * 0.5, br.y + (br.h - th) * 0.5, fnt, prim ? kWhite : kFg);
            buttons_.push_back(ButtonHit{id, br, std::move(fn)});
        };

        double by = m.y + m.h - 50.0;
        modal_btn("lib_open", Rect{m.x + 20.0, by, 100.0, 34.0}, "Open", true, [this]() {
            if (!library_filtered_.empty() && library_selected_ < static_cast<int>(library_filtered_.size())) {
                std::string p = library_filtered_[static_cast<size_t>(library_selected_)].path;
                library_modal_open_ = false;
                focus_field_ = FocusField::Editor;
                load_book_path(p);
            }
        });
        modal_btn("lib_file", Rect{m.x + 128.0, by, 114.0, 34.0}, "Browse File...", false, [this]() {
            browse_file_dialog(false);
        });
        modal_btn("lib_dir", Rect{m.x + 250.0, by, 126.0, 34.0}, "Browse Folder...", false, [this]() {
            browse_file_dialog(true);
        });
        modal_btn("lib_close", Rect{m.x + m.w - 98.0, by, 78.0, 34.0}, "Cancel", false, [this]() {
            library_modal_open_ = false;
            focus_field_ = FocusField::Editor;
            reset_caret_blink();
        });
    }

    void draw_preset_modal(cairo_t* cr) {
        api_.cairo_rectangle(cr, 0, 0, width_, height_);
        set_color(cr, Color{0.10, 0.10, 0.12, 0.28});
        api_.cairo_fill(cr);

        Rect m{width_ * 0.5 - 185.0, height_ * 0.5 - 82.0, 370.0, 164.0};
        fill_card(cr, m, kBgCard, kBorderStrong, 14.0);
        draw_text(cr, "Save Preset", m.x + 20.0, m.y + 16.0, "Ubuntu Sans, Sans Bold 10.5", kFg);

        preset_input_rect_ = Rect{m.x + 20.0, m.y + 50.0, m.w - 40.0, 36.0};
        draw_single_line_input(
            cr, preset_input_rect_, preset_name_input_, "Preset name (optional)",
            focus_field_ == FocusField::PresetName);

        auto save_now = [this]() {
            if (!preset_name_input_.empty()) {
                active_tuning_.voice_id = current_voice_opt().voice_id;
                store_.save_custom_profile(preset_name_input_, active_tuning_);
                rebuild_voice_options(true);
            }
            preset_modal_open_ = false;
            focus_field_ = FocusField::None;
        };

        Rect b_save{m.x + 20.0, m.y + 108.0, 96.0, 34.0};
        rounded_rect_path(cr, b_save, 8.0);
        set_color(cr, b_save.contains(mouse_x_, mouse_y_) ? kAccentHov : kAccent);
        api_.cairo_fill(cr);
        auto [sw, sh] = measure_text(cr, "Save", "Ubuntu Sans, Sans Bold 9.5");
        draw_text(cr, "Save", b_save.x + (b_save.w - sw) * 0.5, b_save.y + (b_save.h - sh) * 0.5, "Ubuntu Sans, Sans Bold 9.5", kWhite);
        buttons_.push_back(ButtonHit{"pr_save", b_save, save_now});

        Rect b_cancel{m.x + 124.0, m.y + 108.0, 88.0, 34.0};
        rounded_rect_path(cr, b_cancel, 8.0);
        set_color(cr, b_cancel.contains(mouse_x_, mouse_y_) ? kBgHover : kBgControl);
        api_.cairo_fill(cr);
        auto [cw, ch] = measure_text(cr, "Done", "Ubuntu Sans, Sans 9.5");
        draw_text(cr, "Done", b_cancel.x + (b_cancel.w - cw) * 0.5, b_cancel.y + (b_cancel.h - ch) * 0.5, "Ubuntu Sans, Sans 9.5", kFg);
        buttons_.push_back(ButtonHit{"pr_cancel", b_cancel, [this]() {
            preset_modal_open_ = false;
            focus_field_ = FocusField::None;
        }});
    }

    // ── X11 Cursors, Window Metadata, CSD Drag/Resize, & Light Icon ──────────

    void init_x11_cursors() {
        if (!display_) return;
        cur_arrow_ = XCreateFontCursor(display_, XC_left_ptr);
        cur_ibeam_ = XCreateFontCursor(display_, XC_xterm);
        cur_hand_  = XCreateFontCursor(display_, XC_hand2);
        cur_nwse_  = XCreateFontCursor(display_, XC_fleur);
        cur_nesw_  = XCreateFontCursor(display_, XC_fleur);
        cur_we_    = XCreateFontCursor(display_, XC_sb_h_double_arrow);
        cur_ns_    = XCreateFontCursor(display_, XC_sb_v_double_arrow);
    }

    void set_x11_cursor(CursorKind kind) {
        if (!display_ || !window_ || kind == active_cursor_) return;
        active_cursor_ = kind;
        Cursor c = cur_arrow_;
        switch (kind) {
            case CursorKind::IBeam:      c = cur_ibeam_; break;
            case CursorKind::Hand:       c = cur_hand_; break;
            case CursorKind::ResizeNWSE: c = cur_nwse_; break;
            case CursorKind::ResizeNESW: c = cur_nesw_; break;
            case CursorKind::ResizeWE:   c = cur_we_; break;
            case CursorKind::ResizeNS:   c = cur_ns_; break;
            case CursorKind::Arrow:      c = cur_arrow_; break;
        }
        if (c) XDefineCursor(display_, window_, c);
    }

    int hit_resize_direction(double x, double y) const noexcept {
        if (window_maximized_) return -1;
        constexpr double kEdge = 5.0;
        bool left   = x < kEdge;
        bool right  = x >= (width_ - kEdge);
        bool top    = y < kEdge;
        bool bottom = y >= (height_ - kEdge);
        if (top && left)     return 0;  // _NET_WM_MOVERESIZE_SIZE_TOPLEFT
        if (top && right)    return 2;  // _NET_WM_MOVERESIZE_SIZE_TOPRIGHT
        if (bottom && right) return 4;  // _NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT
        if (bottom && left)  return 6;  // _NET_WM_MOVERESIZE_SIZE_BOTTOMLEFT
        if (top)             return 1;  // _NET_WM_MOVERESIZE_SIZE_TOP
        if (right)           return 3;  // _NET_WM_MOVERESIZE_SIZE_RIGHT
        if (bottom)          return 5;  // _NET_WM_MOVERESIZE_SIZE_BOTTOM
        if (left)            return 7;  // _NET_WM_MOVERESIZE_SIZE_LEFT
        return -1;
    }

    void trigger_wm_moveresize(int x_root, int y_root, int direction) {
        if (!display_ || !window_) return;
        XUngrabPointer(display_, CurrentTime);
        Atom moveresize = XInternAtom(display_, "_NET_WM_MOVERESIZE", False);
        XEvent xev{};
        xev.xclient.type = ClientMessage;
        xev.xclient.window = window_;
        xev.xclient.message_type = moveresize;
        xev.xclient.format = 32;
        xev.xclient.data.l[0] = x_root;
        xev.xclient.data.l[1] = y_root;
        xev.xclient.data.l[2] = direction;
        xev.xclient.data.l[3] = Button1;
        xev.xclient.data.l[4] = 1;
        XSendEvent(
            display_, DefaultRootWindow(display_), False,
            SubstructureRedirectMask | SubstructureNotifyMask, &xev);
        XFlush(display_);
    }

    void toggle_window_maximize() {
        if (!display_ || !window_) return;
        window_maximized_ = !window_maximized_;
        Atom wm_state = XInternAtom(display_, "_NET_WM_STATE", False);
        Atom max_h = XInternAtom(display_, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
        Atom max_v = XInternAtom(display_, "_NET_WM_STATE_MAXIMIZED_VERT", False);
        XEvent xev{};
        xev.xclient.type = ClientMessage;
        xev.xclient.window = window_;
        xev.xclient.message_type = wm_state;
        xev.xclient.format = 32;
        xev.xclient.data.l[0] = 2;  // _NET_WM_STATE_TOGGLE
        xev.xclient.data.l[1] = static_cast<long>(max_h);
        xev.xclient.data.l[2] = static_cast<long>(max_v);
        xev.xclient.data.l[3] = 1;
        XSendEvent(
            display_, DefaultRootWindow(display_), False,
            SubstructureRedirectMask | SubstructureNotifyMask, &xev);
        XFlush(display_);
    }

    void append_cairo_net_wm_icon(std::vector<unsigned long>& out, int sz) {
        cairo_surface_t* surf = api_.cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sz, sz);
        if (!surf) return;
        cairo_t* cr = api_.cairo_create(surf);

        // Light Ubuntu Yaru porcelain rounded squircle + faceted Ruby GEM (transparent corners)
        double pad = std::max(1.5, sz * 0.07);
        Rect tile{pad, pad, sz - 2.0 * pad, sz - 2.0 * pad};
        cairo_pattern_t* pat = api_.cairo_pattern_create_linear(0, pad, 0, sz - pad);
        api_.cairo_pattern_add_color_stop_rgba(pat, 0.0, 1.0, 1.0, 1.0, 1.0);
        api_.cairo_pattern_add_color_stop_rgba(pat, 1.0, 0.949, 0.937, 0.918, 1.0);
        rounded_rect_path(cr, tile, sz * 0.22);
        api_.cairo_set_source(cr, pat);
        api_.cairo_fill_preserve(cr);
        api_.cairo_pattern_destroy(pat);

        set_color(cr, hex_rgb(0xDDD9D2));
        api_.cairo_set_line_width(cr, std::max(1.0, sz * 0.025));
        api_.cairo_stroke(cr);

        double gem_sz = sz * 0.64;
        draw_bare_gem(cr, (sz - gem_sz) * 0.5, (sz - gem_sz) * 0.5 + sz * 0.02, gem_sz);

        api_.cairo_surface_flush(surf);
        unsigned char* raw = api_.cairo_image_surface_get_data(surf);
        int stride = api_.cairo_image_surface_get_stride(surf);

        out.push_back(static_cast<unsigned long>(sz));
        out.push_back(static_cast<unsigned long>(sz));
        for (int y = 0; y < sz; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(raw + y * stride);
            for (int x = 0; x < sz; ++x) {
                uint32_t px = row[x];
                uint32_t a = (px >> 24U) & 0xFFU;
                if (a == 0) {
                    out.push_back(0UL);
                } else {
                    uint32_t r = std::min(255U, (((px >> 16U) & 0xFFU) * 255U + a / 2U) / a);
                    uint32_t g = std::min(255U, (((px >> 8U) & 0xFFU) * 255U + a / 2U) / a);
                    uint32_t b = std::min(255U, ((px & 0xFFU) * 255U + a / 2U) / a);
                    out.push_back(
                        (static_cast<unsigned long>(a) << 24U) |
                        (static_cast<unsigned long>(r) << 16U) |
                        (static_cast<unsigned long>(g) << 8U) |
                        static_cast<unsigned long>(b));
                }
            }
        }

        api_.cairo_destroy(cr);
        api_.cairo_surface_destroy(surf);
    }

    void setup_x11_window_metadata() {
        XStoreName(display_, window_, "Lume");
        Atom net_wm_name = XInternAtom(display_, "_NET_WM_NAME", False);
        Atom utf8_str = XInternAtom(display_, "UTF8_STRING", False);
        const char* title = "Lume";
        XChangeProperty(
            display_, window_, net_wm_name, utf8_str, 8, PropModeReplace,
            reinterpret_cast<const unsigned char*>(title), 4);

        // Remove redundant dark Mutter titlebar so our single light Ubuntu GEM HeaderBar is unified
        Atom motif_hints = XInternAtom(display_, "_MOTIF_WM_HINTS", False);
        MotifWmHints hints{2UL, 0UL, 0UL, 0L, 0UL};
        XChangeProperty(
            display_, window_, motif_hints, motif_hints, 32, PropModeReplace,
            reinterpret_cast<const unsigned char*>(&hints), 5);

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
            sh->min_width = 760;
            sh->min_height = 520;
            XSetWMNormalHints(display_, window_, sh);
            XFree(sh);
        }

        wm_delete_ = XInternAtom(display_, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display_, window_, &wm_delete_, 1);

        // Multi-size (32x32 + 64x64) Cairo-rendered Light Porcelain + Ruby GEM _NET_WM_ICON
        std::vector<unsigned long> icon_data;
        icon_data.reserve(2 + 32 * 32 + 2 + 64 * 64);
        append_cairo_net_wm_icon(icon_data, 32);
        append_cairo_net_wm_icon(icon_data, 64);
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
            for (Cursor* c : {&cur_arrow_, &cur_ibeam_, &cur_hand_, &cur_nwse_, &cur_nesw_, &cur_we_, &cur_ns_}) {
                if (*c) { XFreeCursor(display_, *c); *c = 0; }
            }
            if (window_) {
                XDestroyWindow(display_, window_);
                window_ = 0;
            }
            XCloseDisplay(display_);
            display_ = nullptr;
        }
    }

    void update_hover_cursor(double mx, double my) {
        int rdir = hit_resize_direction(mx, my);
        if (rdir == 0 || rdir == 4) { set_x11_cursor(CursorKind::ResizeNWSE); return; }
        if (rdir == 2 || rdir == 6) { set_x11_cursor(CursorKind::ResizeNESW); return; }
        if (rdir == 3 || rdir == 7) { set_x11_cursor(CursorKind::ResizeWE); return; }
        if (rdir == 1 || rdir == 5) { set_x11_cursor(CursorKind::ResizeNS); return; }

        if (dropdown_open_ != DropdownKind::None) {
            for (const auto& ir : dropdown_item_rects_) {
                if (ir.contains(mx, my)) { set_x11_cursor(CursorKind::Hand); return; }
            }
            set_x11_cursor(CursorKind::Arrow);
            return;
        }

        if (preset_modal_open_) {
            if (preset_input_rect_.contains(mx, my)) { set_x11_cursor(CursorKind::IBeam); return; }
            for (const auto& b : buttons_) {
                if ((b.id == "pr_save" || b.id == "pr_cancel") && b.rect.contains(mx, my)) {
                    set_x11_cursor(CursorKind::Hand); return;
                }
            }
            set_x11_cursor(CursorKind::Arrow);
            return;
        }

        if (library_modal_open_) {
            if (library_search_rect_.contains(mx, my)) { set_x11_cursor(CursorKind::IBeam); return; }
            if (library_list_rect_.contains(mx, my) && !library_filtered_.empty()) {
                set_x11_cursor(CursorKind::Hand); return;
            }
            for (const auto& b : buttons_) {
                if (b.id.rfind("lib_", 0) == 0 && b.rect.contains(mx, my)) {
                    set_x11_cursor(CursorKind::Hand); return;
                }
            }
            set_x11_cursor(CursorKind::Arrow);
            return;
        }

        for (const auto& b : buttons_) {
            if (b.rect.contains(mx, my)) { set_x11_cursor(CursorKind::Hand); return; }
        }

        if (studio_mode_) {
            if (eq_canvas_rect_.contains(mx, my) || pitch_slider_rect_.contains(mx, my) ||
                pace_slider_rect_.contains(mx, my) || vol_slider_rect_.contains(mx, my)) {
                set_x11_cursor(CursorKind::Hand);
                return;
            }
        } else {
            if (chapters_.size() > 1 && bookmark_strip_rect_.contains(mx, my)) {
                set_x11_cursor(CursorKind::Hand);
                return;
            }
            if (engine_.is_playing() || active_speak_chunk_.has_value()) {
                for (const auto& sh : sentence_hits_) {
                    if (sh.rect.contains(mx, my)) { set_x11_cursor(CursorKind::Hand); return; }
                }
            } else if (reader_card_rect_.contains(mx, my)) {
                set_x11_cursor(CursorKind::IBeam);
                return;
            }
        }

        set_x11_cursor(CursorKind::Arrow);
    }

    void apply_eq_canvas_drag(double mx, double my) {
        const double x0 = eq_canvas_rect_.x + 68.0;
        const double x1 = eq_canvas_rect_.x + eq_canvas_rect_.w - 52.0;
        const double y0 = eq_canvas_rect_.y + 28.0;
        const double y1 = eq_canvas_rect_.y + eq_canvas_rect_.h - 58.0;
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

            case FocusIn:
                window_focused_ = true;
                reset_caret_blink();
                needs_redraw_ = true;
                break;

            case FocusOut:
                window_focused_ = false;
                needs_redraw_ = true;
                break;

            case LeaveNotify:
                mouse_x_ = -1.0;
                mouse_y_ = -1.0;
                hover_eq_band_ = -1;
                needs_redraw_ = true;
                break;

            case ConfigureNotify:
                if (ev.xconfigure.width != width_ || ev.xconfigure.height != height_) {
                    width_ = std::max(760, ev.xconfigure.width);
                    height_ = std::max(520, ev.xconfigure.height);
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
                } else if (drag_target_ == DragTarget::Pitch) {
                    apply_hslider_drag(pitch_slider_rect_, -30, 30, active_tuning_.pitch_hz, mouse_x_);
                } else if (drag_target_ == DragTarget::Pace) {
                    apply_hslider_drag(pace_slider_rect_, -30, 40, active_tuning_.rate_pct, mouse_x_);
                } else if (drag_target_ == DragTarget::Volume) {
                    apply_hslider_drag(vol_slider_rect_, -25, 25, active_tuning_.volume_pct, mouse_x_);
                } else if (studio_mode_ && eq_canvas_rect_.contains(mouse_x_, mouse_y_)) {
                    const double x0 = eq_canvas_rect_.x + 68.0;
                    const double x1 = eq_canvas_rect_.x + eq_canvas_rect_.w - 52.0;
                    int hov = -1;
                    for (size_t i = 0; i < lume::kNumEqBands; ++i) {
                        double bx = x0 + (static_cast<double>(i) / static_cast<double>(lume::kNumEqBands - 1)) * (x1 - x0);
                        if (std::fabs(bx - mouse_x_) <= 26.0) { hov = static_cast<int>(i); break; }
                    }
                    hover_eq_band_ = hov;
                } else {
                    hover_eq_band_ = -1;
                }
                update_hover_cursor(mouse_x_, mouse_y_);
                needs_redraw_ = true;
                break;
            }

            case ButtonPress: {
                double bx = ev.xbutton.x;
                double by = ev.xbutton.y;
                mouse_x_ = bx;
                mouse_y_ = by;
                needs_redraw_ = true;

                if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                    int dir = (ev.xbutton.button == Button4) ? -1 : 1;
                    if (dropdown_open_ != DropdownKind::None) {
                        dropdown_scroll_ = std::max(0, dropdown_scroll_ + dir * 2);
                    } else if (library_modal_open_) {
                        library_scroll_ = std::max(0, library_scroll_ + dir * 2);
                    } else if (!studio_mode_) {
                        double max_s = std::max(0.0, reader_content_h_ - (reader_card_rect_.h - 44.0));
                        reader_scroll_y_ = std::clamp(reader_scroll_y_ + dir * 48.0, 0.0, max_s);
                    }
                    break;
                }

                if (ev.xbutton.button != Button1) break;

                // 0. Native CSD Window Edge/Corner Resize
                int rdir = hit_resize_direction(bx, by);
                if (rdir >= 0) {
                    trigger_wm_moveresize(ev.xbutton.x_root, ev.xbutton.y_root, rdir);
                    break;
                }

                // 1. Dropdown Overlay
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

                // 2. Preset Modal
                if (preset_modal_open_) {
                    if (preset_input_rect_.contains(bx, by)) {
                        focus_field_ = FocusField::PresetName;
                        reset_caret_blink();
                        return true;
                    }
                    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
                        if ((it->id == "pr_save" || it->id == "pr_cancel") && it->rect.contains(bx, by)) {
                            it->action();
                            return !close_requested_;
                        }
                    }
                    break;
                }

                // 3. Library Modal
                if (library_modal_open_) {
                    if (library_search_rect_.contains(bx, by)) {
                        focus_field_ = FocusField::LibrarySearch;
                        reset_caret_blink();
                        return true;
                    }
                    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
                        if (it->id.rfind("lib_", 0) == 0 && it->rect.contains(bx, by)) {
                            it->action();
                            return !close_requested_;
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

                // 4. Buttons (HeaderBar switcher, window controls, transport, etc.)
                for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
                    if (it->rect.contains(bx, by)) {
                        it->action();
                        return !close_requested_;
                    }
                }

                // 5. Unified HeaderBar native window move & double-click maximize
                if (by <= kHeaderHeight) {
                    if (ev.xbutton.time - last_header_click_time_ < 320) {
                        last_header_click_time_ = 0;
                        toggle_window_maximize();
                    } else {
                        last_header_click_time_ = ev.xbutton.time;
                        trigger_wm_moveresize(ev.xbutton.x_root, ev.xbutton.y_root, 8);
                    }
                    break;
                }

                // 6. Content interactions
                if (studio_mode_) {
                    focus_field_ = FocusField::None;
                    if (eq_canvas_rect_.contains(bx, by)) {
                        drag_target_ = DragTarget::EqCanvas;
                        drag_eq_band_ = -1;
                        apply_eq_canvas_drag(bx, by);
                        break;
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
                    if (chapters_.size() > 1 && bookmark_strip_rect_.contains(bx, by)) {
                        double rel = std::clamp(
                            (by - bookmark_strip_rect_.y) / std::max(1.0, bookmark_strip_rect_.h), 0.0, 0.9999);
                        select_chapter(static_cast<int>(rel * chapters_.size()));
                        break;
                    }
                    if (engine_.is_playing() || active_speak_chunk_.has_value()) {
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
                    } else if (reader_card_rect_.contains(bx, by)) {
                        focus_field_ = FocusField::Editor;
                        editor_select_all_ = false;
                        reset_caret_blink();
                        if (win_surface_) {
                            cairo_t* tcr = api_.cairo_create(win_surface_);
                            editor_cursor_ = static_cast<size_t>(editor_byte_index_at(tcr, bx, by));
                            api_.cairo_destroy(tcr);
                        }
                    } else {
                        focus_field_ = FocusField::None;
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
                reset_caret_blink();

                if (ks == XK_Escape) {
                    if (dropdown_open_ != DropdownKind::None) {
                        dropdown_open_ = DropdownKind::None;
                    } else if (preset_modal_open_) {
                        preset_modal_open_ = false;
                        focus_field_ = FocusField::None;
                    } else if (library_modal_open_) {
                        library_modal_open_ = false;
                        focus_field_ = FocusField::Editor;
                    } else if (engine_.is_playing() || preview_engine_.is_playing()) {
                        stop_playback();
                    } else if (editor_select_all_) {
                        editor_select_all_ = false;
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
                    focus_field_ = studio_mode_ ? FocusField::None : FocusField::Editor;
                    break;
                }

                if (preset_modal_open_) {
                    if (ks == XK_Return || ks == XK_KP_Enter) {
                        if (!preset_name_input_.empty()) {
                            active_tuning_.voice_id = current_voice_opt().voice_id;
                            store_.save_custom_profile(preset_name_input_, active_tuning_);
                            rebuild_voice_options(true);
                        }
                        preset_modal_open_ = false;
                        focus_field_ = FocusField::None;
                    } else if (ks == XK_BackSpace) {
                        utf8_pop_back(preset_name_input_);
                    } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32 && !ctrl) {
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
                        if (library_selected_ >= library_scroll_ + 9) library_scroll_ = library_selected_ - 8;
                    } else if ((ks == XK_Return || ks == XK_KP_Enter) && !library_filtered_.empty()) {
                        std::string p = library_filtered_[static_cast<size_t>(library_selected_)].path;
                        library_modal_open_ = false;
                        focus_field_ = FocusField::Editor;
                        load_book_path(p);
                    } else if (ks == XK_BackSpace) {
                        utf8_pop_back(library_query_);
                        filter_library_entries();
                    } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32 && !ctrl) {
                        library_query_.append(buf, static_cast<size_t>(len));
                        filter_library_entries();
                    }
                    break;
                }

                if (!studio_mode_) {
                    if (engine_.is_playing()) {
                        if (ks == XK_Left) { skip_sentence(-1); break; }
                        if (ks == XK_Right) { skip_sentence(1); break; }
                        if (ks == XK_space) { toggle_play_pause(); break; }
                    } else {
                        focus_field_ = FocusField::Editor;
                        if (ctrl && (ks == XK_a || ks == XK_A)) {
                            if (has_user_text_ && !editor_text_.empty()) {
                                editor_select_all_ = true;
                                editor_cursor_ = editor_text_.size();
                            }
                            break;
                        }
                        if (ctrl && (ks == XK_v || ks == XK_V)) {
                            std::string clip = read_system_clipboard();
                            if (!clip.empty()) {
                                insert_at_editor_cursor(clip);
                            }
                            break;
                        }
                        if (ks == XK_Left) {
                            editor_select_all_ = false;
                            editor_cursor_ = utf8_prev_pos(editor_text_, editor_cursor_);
                        } else if (ks == XK_Right) {
                            editor_select_all_ = false;
                            editor_cursor_ = utf8_next_pos(editor_text_, editor_cursor_);
                        } else if (ks == XK_Home) {
                            editor_select_all_ = false;
                            if (ctrl) {
                                editor_cursor_ = 0;
                            } else {
                                size_t pos = utf8_clamp_pos(editor_text_, editor_cursor_);
                                while (pos > 0 && editor_text_[pos - 1] != '\n') --pos;
                                editor_cursor_ = pos;
                            }
                        } else if (ks == XK_End) {
                            editor_select_all_ = false;
                            if (ctrl) {
                                editor_cursor_ = editor_text_.size();
                            } else {
                                size_t pos = utf8_clamp_pos(editor_text_, editor_cursor_);
                                while (pos < editor_text_.size() && editor_text_[pos] != '\n') ++pos;
                                editor_cursor_ = pos;
                            }
                        } else if (ks == XK_BackSpace) {
                            if (has_user_text_ && !editor_text_.empty()) {
                                if (editor_select_all_) {
                                    editor_text_.clear();
                                    editor_cursor_ = 0;
                                    editor_select_all_ = false;
                                } else if (editor_cursor_ > 0) {
                                    size_t prev = utf8_prev_pos(editor_text_, editor_cursor_);
                                    editor_text_.erase(prev, editor_cursor_ - prev);
                                    editor_cursor_ = prev;
                                }
                                if (editor_text_.empty()) has_user_text_ = false;
                            }
                        } else if (ks == XK_Delete) {
                            if (has_user_text_ && !editor_text_.empty()) {
                                if (editor_select_all_) {
                                    editor_text_.clear();
                                    editor_cursor_ = 0;
                                    editor_select_all_ = false;
                                } else if (editor_cursor_ < editor_text_.size()) {
                                    size_t nxt = utf8_next_pos(editor_text_, editor_cursor_);
                                    editor_text_.erase(editor_cursor_, nxt - editor_cursor_);
                                }
                                if (editor_text_.empty()) has_user_text_ = false;
                            }
                        } else if (ks == XK_Return || ks == XK_KP_Enter) {
                            insert_at_editor_cursor("\n");
                        } else if (len > 0 && static_cast<unsigned char>(buf[0]) >= 32 && !ctrl) {
                            insert_at_editor_cursor(std::string_view(buf, static_cast<size_t>(len)));
                        }
                    }
                }
                break;
            }

            default:
                break;
        }
        return !close_requested_;
    }
};

void print_gui_help() {
    std::cout
        << "usage: lume-gui [options]\n\n"
        << "Lume " << LUME_VERSION_STRING << " Desktop Voice Reader and Equalizer\n\n"
        << "options:\n"
        << "  -h, --help                         Show this help message and exit\n"
        << "  --book PATH                        Pre-load a TXT, MD, EPUB, PDF, or chapter folder\n"
        << "  --studio                           Open directly onto the Equalizer view\n"
        << "  --self-test                        Run deterministic UI, Cairo/Pango, and DSP self-test\n"
        << "  --render-screenshots R.png S.png   Render headless Reader and Equalizer PNG views\n";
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
