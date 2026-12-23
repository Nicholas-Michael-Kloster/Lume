#include "lume/header.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>

#if defined(__linux__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace lume {
namespace {

constexpr std::array<std::string_view, 18> kZoeGemPixels{{
    ".....OOOOOOOOOOOOO.....",
    "....OHHHHHHHHHHHHHO....",
    "...ORRFFFFFFFFFFFDDO...",
    "..ORRFLWEWWWWWEWKFDDO..",
    ".ORRFLWEWEWWWEWEWKFDDO.",
    "OFFFFFFFFFFEFFFFFFFFFFO",
    ".OCCFQQQQQQFSSSSSSFBBO.",
    "..OCCFQQQQQFSSSSSFBBO..",
    "...OCCFQQQQFSSSSFBBO...",
    "....OCCFQQQFSSSFBBO....",
    ".....OCCFQQFSSFBBO.....",
    "......OCCFQFSFBBO......",
    ".......OCCFFFBBO.......",
    "........OCCFBBO........",
    ".........OCDBO.........",
    "..........ODO..........",
    "...........O...........",
    ".......................",
}};

constexpr std::array<std::string_view, 9> kPlainGemLines{{
    "     /===========\\     ",
    "    / .---------. \\    ",
    "   /  |  \xe2\x97\xa0 \xe2\x97\xa1 \xe2\x97\xa0  |  \\   ",
    "  (---+----+----+---)  ",
    "   \\  \\    |    /  /   ",
    "    \\  \\   |   /  /    ",
    "     \\  '--+--'  /     ",
    "      \\    |    /      ",
    "       \\___v___/       ",
}};

struct Rgb {
    int r, g, b;
    bool valid;
};

Rgb palette_lookup(char ch) noexcept {
    switch (ch) {
        case 'O': return {249, 184, 200, true};
        case 'F': return {255, 224, 234, true};
        case 'H': return {243, 86, 112, true};
        case 'R': return {235, 62, 94, true};
        case 'D': return {190, 26, 58, true};
        case 'L': return {244, 138, 160, true};
        case 'W': return {251, 182, 198, true};
        case 'K': return {236, 104, 130, true};
        case 'C': return {232, 58, 92, true};
        case 'B': return {218, 44, 78, true};
        case 'Q': return {246, 150, 170, true};
        case 'S': return {236, 110, 136, true};
        case 'E': return {59, 36, 46, true};
        default: return {0, 0, 0, false};
    }
}

std::string fg_seq(Rgb c) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "\x1b[38;2;%d;%d;%dm", c.r, c.g, c.b);
    return buf;
}

std::string bg_seq(Rgb c) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "\x1b[48;2;%d;%d;%dm", c.r, c.g, c.b);
    return buf;
}

}  // namespace

bool terminal_supports_color() {
    if (const char* nc = std::getenv("NO_COLOR"); nc && *nc) return false;
#if defined(__linux__) || defined(__APPLE__)
    return ::isatty(STDOUT_FILENO) != 0;
#else
    return true;
#endif
}

std::vector<std::string> render_gem_lines(bool color) {
    std::vector<std::string> out;
    if (!color) {
        for (auto sv : kPlainGemLines) out.emplace_back(sv);
        return out;
    }

    const size_t width = kZoeGemPixels[0].size();
    for (size_t r = 0; r < kZoeGemPixels.size(); r += 2) {
        std::string_view top = kZoeGemPixels[r];
        std::string_view bot = (r + 1 < kZoeGemPixels.size()) ? kZoeGemPixels[r + 1] : ".......................";
        std::string line;
        std::string active_seq;

        for (size_t c = 0; c < width; ++c) {
            Rgb tc = palette_lookup(top[c]);
            Rgb bc = palette_lookup(bot[c]);
            if (!tc.valid && !bc.valid) {
                if (!active_seq.empty()) {
                    line += "\x1b[0m";
                    active_seq.clear();
                }
                line.push_back(' ');
            } else if (tc.valid && !bc.valid) {
                std::string seq = fg_seq(tc);
                if (active_seq != seq) {
                    if (!active_seq.empty()) line += "\x1b[0m";
                    line += seq;
                    active_seq = seq;
                }
                line += "\xe2\x96\x80";  // Upper half block
            } else if (!tc.valid && bc.valid) {
                std::string seq = fg_seq(bc);
                if (active_seq != seq) {
                    if (!active_seq.empty()) line += "\x1b[0m";
                    line += seq;
                    active_seq = seq;
                }
                line += "\xe2\x96\x84";  // Lower half block
            } else {
                std::string seq = fg_seq(tc) + bg_seq(bc);
                if (active_seq != seq) {
                    line += seq;
                    active_seq = seq;
                }
                line += "\xe2\x96\x80";
            }
        }
        if (!active_seq.empty()) {
            line += "\x1b[0m";
        }
        out.push_back(std::move(line));
    }
    return out;
}

std::string render_terminal_header(
    std::string_view title,
    std::string_view subtitle,
    std::string_view detail,
    std::string_view voice_line,
    int color_mode) {
    bool use_color = (color_mode < 0) ? terminal_supports_color() : (color_mode > 0);
    auto gem = render_gem_lines(use_color);

    std::vector<std::string_view> extras;
    for (auto sv : {subtitle, detail, voice_line}) {
        if (!sv.empty()) extras.push_back(sv);
    }

    size_t title_row = extras.empty() ? 3 : 2;
    std::map<size_t, std::string> meta;
    if (!title.empty()) {
        meta[title_row] = use_color
            ? ("\x1b[1;3;38;2;243;86;112m" + std::string(title) + "\x1b[0m")
            : std::string(title);
    }
    size_t start_off = title.empty() ? 0 : 1;
    for (size_t i = 0; i < extras.size(); ++i) {
        meta[title_row + start_off + i] = use_color
            ? ("\x1b[3;38;2;148;156;196m" + std::string(extras[i]) + "\x1b[0m")
            : std::string(extras[i]);
    }

    std::string out = "\n";
    for (size_t idx = 0; idx < gem.size(); ++idx) {
        out += "  " + gem[idx];
        auto it = meta.find(idx);
        if (it != meta.end() && !it->second.empty()) {
            out += "   " + it->second;
        }
        out.push_back('\n');
    }
    return out;
}

void print_terminal_header(
    std::ostream& os,
    std::string_view title,
    std::string_view subtitle,
    std::string_view detail,
    std::string_view voice_line,
    int color_mode) {
    os << render_terminal_header(title, subtitle, detail, voice_line, color_mode) << "\n";
}

}  // namespace lume
