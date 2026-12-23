#include "lume/header.hpp"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    int color_mode = -1;
    std::string title;
    std::string subtitle;
    std::string detail;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--no-color") {
            color_mode = 0;
        } else if (arg == "--color") {
            color_mode = 1;
        } else if (arg == "--title" && i + 1 < argc) {
            title = argv[++i];
        } else if (arg == "--subtitle" && i + 1 < argc) {
            subtitle = argv[++i];
        } else if (arg == "--detail" && i + 1 < argc) {
            detail = argv[++i];
        } else if (arg == "-h" || arg == "--help") {
            std::cout << "usage: lume-header [--color|--no-color] [--title T] [--subtitle S] [--detail D]\n";
            return 0;
        }
    }

    lume::print_terminal_header(std::cout, title, subtitle, detail, "", color_mode);
    return 0;
}
