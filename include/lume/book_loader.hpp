#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace lume {

struct BookChapter {
    std::string title;
    std::string text;
};

struct LibraryEntry {
    std::string label;
    std::string path;
    int saved_chapter = 0;
};

class BookLoader {
public:
    // Load TXT, Markdown, HTML, PDF, EPUB (in true OPF <spine> reading order), or chapter directory
    [[nodiscard]] static std::vector<BookChapter> load(const std::filesystem::path& path);

    // Discover local books under ~/VDT/books (or LUME_LIBRARY_DIR)
    [[nodiscard]] static std::vector<LibraryEntry> scan_local_library(
        const std::map<std::string, int>& progress);
};

class ProgressStore {
public:
    explicit ProgressStore(std::filesystem::path file_path = {});

    [[nodiscard]] int get_chapter(const std::string& book_path) const;
    void save_chapter(const std::string& book_path, int chapter_idx);
    [[nodiscard]] const std::map<std::string, int>& all() const noexcept { return map_; }

private:
    std::filesystem::path path_;
    std::map<std::string, int> map_;
};

}  // namespace lume
