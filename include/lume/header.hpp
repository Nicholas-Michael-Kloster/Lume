#pragma once

#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace lume {

[[nodiscard]] bool terminal_supports_color();
[[nodiscard]] std::vector<std::string> render_gem_lines(bool color = true);
[[nodiscard]] std::string render_terminal_header(
    std::string_view title = "",
    std::string_view subtitle = "",
    std::string_view detail = "",
    std::string_view voice_line = "",
    int color_mode = -1);  // -1 = auto, 0 = plain, 1 = truecolor

void print_terminal_header(
    std::ostream& os,
    std::string_view title = "",
    std::string_view subtitle = "",
    std::string_view detail = "",
    std::string_view voice_line = "",
    int color_mode = -1);

}  // namespace lume
