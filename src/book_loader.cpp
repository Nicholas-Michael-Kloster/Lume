#include "lume/book_loader.hpp"
#include "lume/json.hpp"
#include "lume/profiles.hpp"

#include <libxml/HTMLparser.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <zip.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace lume {
namespace {

std::string to_lower_s(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trim_s(std::string_view sv) {
    size_t s = 0;
    while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s]))) ++s;
    size_t e = sv.size();
    while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(s, e - s));
}

std::string title_case_slug(std::string_view slug) {
    std::string out;
    out.reserve(slug.size());
    bool cap_next = true;
    for (unsigned char c : slug) {
        if (c == '-' || c == '_') {
            out.push_back(' ');
            cap_next = true;
        } else {
            out.push_back(static_cast<char>(cap_next ? std::toupper(c) : c));
            cap_next = std::isspace(c) != 0;
        }
    }
    return trim_s(out);
}

const std::set<std::string>& skip_frontmatter_names() {
    static const std::set<std::string> kSkip{
        "toc", "cover", "nav", "ncx", "opf", "copyright", "title", "titlepage",
        "colophon", "halftitle", "fm", "fm2", "ata", "gla", "ack", "contents",
        "dedication", "about", "copy", "pre",
    };
    return kSkip;
}

std::string read_file_all(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

// Extract clean readable prose and first heading from HTML/XHTML using libxml2
void extract_html_dom_text(xmlNode* node, std::string& prose, std::string& first_heading, bool in_heading = false) {
    for (xmlNode* cur = node; cur; cur = cur->next) {
        if (cur->type == XML_ELEMENT_NODE) {
            std::string tag = cur->name ? to_lower_s(reinterpret_cast<const char*>(cur->name)) : "";
            if (tag == "script" || tag == "style" || tag == "nav" || tag == "head" || tag == "svg") {
                continue;
            }
            bool is_hdr = (tag == "h1" || tag == "h2" || tag == "h3");
            bool is_block = is_hdr || tag == "p" || tag == "div" || tag == "li" ||
                            tag == "blockquote" || tag == "section" || tag == "article" ||
                            tag == "tr" || tag == "pre" || tag == "h4";
            if (tag == "br") {
                prose.push_back('\n');
                continue;
            }
            if (is_block && !prose.empty() && prose.back() != '\n') {
                prose.push_back('\n');
            }
            std::string hdr_capture;
            if (is_hdr && first_heading.empty()) {
                extract_html_dom_text(cur->children, hdr_capture, first_heading, true);
                first_heading = trim_s(hdr_capture);
                prose += first_heading + "\n\n";
            } else {
                extract_html_dom_text(cur->children, prose, first_heading, in_heading);
            }
            if (is_block && !prose.empty() && prose.back() != '\n') {
                prose += "\n";
            }
        } else if (cur->type == XML_TEXT_NODE || cur->type == XML_CDATA_SECTION_NODE) {
            if (cur->content) {
                std::string_view sv(reinterpret_cast<const char*>(cur->content));
                for (unsigned char c : sv) {
                    if (c == '\r' || c == '\t' || c == '\n') {
                        if (!prose.empty() && prose.back() != ' ' && prose.back() != '\n') {
                            prose.push_back(' ');
                        }
                    } else {
                        prose.push_back(static_cast<char>(c));
                    }
                }
            }
        }
    }
}

std::pair<std::string, std::string> parse_html_to_prose(std::string_view html_raw) {
    htmlDocPtr doc = htmlReadMemory(
        html_raw.data(),
        static_cast<int>(html_raw.size()),
        "chapter.xhtml",
        "UTF-8",
        HTML_PARSE_RECOVER | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING | HTML_PARSE_NONET);
    if (!doc) return {"", ""};

    std::string prose;
    std::string heading;
    xmlNode* root = xmlDocGetRootElement(doc);
    if (root) {
        extract_html_dom_text(root, prose, heading, false);
    }
    xmlFreeDoc(doc);

    // Collapse 3+ consecutive newlines into clean paragraph breaks
    std::string cleaned;
    cleaned.reserve(prose.size());
    int nl_run = 0;
    for (char c : prose) {
        if (c == '\n') {
            ++nl_run;
            if (nl_run <= 2) cleaned.push_back('\n');
        } else {
            nl_run = 0;
            cleaned.push_back(c);
        }
    }
    return {trim_s(heading), trim_s(cleaned)};
}

std::string read_zip_entry(zip_t* za, const std::string& entry_name) {
    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_stat(za, entry_name.c_str(), 0, &st) != 0) {
        return {};
    }
    zip_file_t* zf = zip_fopen(za, entry_name.c_str(), 0);
    if (!zf) return {};

    std::string out;
    if ((st.valid & ZIP_STAT_SIZE) && st.size < 64 * 1024 * 1024) {
        out.resize(static_cast<size_t>(st.size));
        zip_int64_t got = zip_fread(zf, out.data(), out.size());
        if (got >= 0) out.resize(static_cast<size_t>(got));
        else out.clear();
    } else {
        char buf[8192];
        while (true) {
            zip_int64_t n = zip_fread(zf, buf, sizeof(buf));
            if (n <= 0) break;
            out.append(buf, static_cast<size_t>(n));
        }
    }
    zip_fclose(zf);
    return out;
}

std::string normalize_zip_rel_path(const std::string& base_dir, const std::string& href) {
    std::string clean_href = href;
    auto hash_pos = clean_href.find('#');
    if (hash_pos != std::string::npos) clean_href.resize(hash_pos);
    auto q_pos = clean_href.find('?');
    if (q_pos != std::string::npos) clean_href.resize(q_pos);

    std::string combined = base_dir.empty() ? clean_href : (base_dir + "/" + clean_href);
    std::vector<std::string> parts;
    std::stringstream ss(combined);
    std::string seg;
    while (std::getline(ss, seg, '/')) {
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(seg);
        }
    }
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return out;
}

void find_xml_elements(xmlNode* node, std::string_view local_name, std::vector<xmlNode*>& out) {
    for (xmlNode* cur = node; cur; cur = cur->next) {
        if (cur->type == XML_ELEMENT_NODE && cur->name) {
            if (to_lower_s(reinterpret_cast<const char*>(cur->name)) == local_name) {
                out.push_back(cur);
            }
        }
        if (cur->children) {
            find_xml_elements(cur->children, local_name, out);
        }
    }
}

std::string xml_attr(xmlNode* node, const char* attr_name) {
    if (!node) return {};
    xmlChar* val = xmlGetProp(node, reinterpret_cast<const xmlChar*>(attr_name));
    if (!val) return {};
    std::string s(reinterpret_cast<const char*>(val));
    xmlFree(val);
    return s;
}

std::vector<BookChapter> load_epub_native(const std::filesystem::path& path) {
    int zerr = 0;
    zip_t* za = zip_open(path.string().c_str(), ZIP_RDONLY, &zerr);
    if (!za) {
        return {BookChapter{"Error", "Could not open EPUB archive: " + path.string()}};
    }

    // Step 1: Locate OPF package path from META-INF/container.xml (or scan for *.opf)
    std::string opf_path;
    std::string container_xml = read_zip_entry(za, "META-INF/container.xml");
    if (!container_xml.empty()) {
        xmlDocPtr cdoc = xmlReadMemory(
            container_xml.data(), static_cast<int>(container_xml.size()),
            "container.xml", nullptr, XML_PARSE_RECOVER | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_NONET);
        if (cdoc) {
            std::vector<xmlNode*> rootfiles;
            find_xml_elements(xmlDocGetRootElement(cdoc), "rootfile", rootfiles);
            for (xmlNode* rf : rootfiles) {
                std::string fp = xml_attr(rf, "full-path");
                if (!fp.empty()) {
                    opf_path = fp;
                    break;
                }
            }
            xmlFreeDoc(cdoc);
        }
    }

    zip_int64_t num_entries = zip_get_num_entries(za, 0);
    if (opf_path.empty()) {
        for (zip_int64_t i = 0; i < num_entries; ++i) {
            const char* nm = zip_get_name(za, static_cast<zip_uint64_t>(i), 0);
            if (nm) {
                std::string s(nm);
                if (to_lower_s(s).ends_with(".opf")) {
                    opf_path = s;
                    break;
                }
            }
        }
    }

    // Step 2: Parse OPF <manifest> id->href and <spine> reading order!
    std::vector<std::string> ordered_entries;
    if (!opf_path.empty()) {
        std::string opf_xml = read_zip_entry(za, opf_path);
        std::string opf_dir;
        auto slash = opf_path.rfind('/');
        if (slash != std::string::npos) opf_dir = opf_path.substr(0, slash);

        if (!opf_xml.empty()) {
            xmlDocPtr odoc = xmlReadMemory(
                opf_xml.data(), static_cast<int>(opf_xml.size()),
                "content.opf", nullptr, XML_PARSE_RECOVER | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_NONET);
            if (odoc) {
                std::map<std::string, std::string> id_to_href;
                std::vector<xmlNode*> items;
                find_xml_elements(xmlDocGetRootElement(odoc), "item", items);
                for (xmlNode* it : items) {
                    std::string id = xml_attr(it, "id");
                    std::string href = xml_attr(it, "href");
                    if (!id.empty() && !href.empty()) {
                        id_to_href[id] = normalize_zip_rel_path(opf_dir, href);
                    }
                }
                std::vector<xmlNode*> itemrefs;
                find_xml_elements(xmlDocGetRootElement(odoc), "itemref", itemrefs);
                for (xmlNode* ir : itemrefs) {
                    if (to_lower_s(xml_attr(ir, "linear")) == "no") continue;
                    std::string idref = xml_attr(ir, "idref");
                    auto mit = id_to_href.find(idref);
                    if (mit != id_to_href.end()) {
                        ordered_entries.push_back(mit->second);
                    }
                }
                xmlFreeDoc(odoc);
            }
        }
    }

    // Fallback if non-standard EPUB lacks OPF spine
    if (ordered_entries.empty()) {
        for (zip_int64_t i = 0; i < num_entries; ++i) {
            const char* nm = zip_get_name(za, static_cast<zip_uint64_t>(i), 0);
            if (!nm) continue;
            std::string s(nm);
            std::string low = to_lower_s(s);
            if (low.ends_with(".xhtml") || low.ends_with(".html") || low.ends_with(".htm")) {
                ordered_entries.push_back(s);
            }
        }
        std::sort(ordered_entries.begin(), ordered_entries.end());
    }

    std::vector<BookChapter> chapters;
    const auto& skip_set = skip_frontmatter_names();
    for (const auto& ent : ordered_entries) {
        std::string stem = std::filesystem::path(ent).stem().string();
        if (skip_set.count(to_lower_s(stem)) > 0) continue;

        std::string raw_html = read_zip_entry(za, ent);
        if (raw_html.empty()) continue;
        auto [heading, text] = parse_html_to_prose(raw_html);
        if (text.size() < 160) continue;

        std::string title = heading.empty() ? title_case_slug(stem) : heading;
        chapters.push_back(BookChapter{std::move(title), std::move(text)});
    }

    zip_close(za);
    return chapters;
}

std::vector<BookChapter> load_pdf_native(const std::filesystem::path& path) {
    std::vector<BookChapter> chapters;
#if defined(__linux__) || defined(__APPLE__)
    // Extract full PDF text with form-feed (\f) page delimiters via poppler pdftotext
    int out_pipe[2] = {-1, -1};
    if (::pipe(out_pipe) == 0) {
        pid_t pid = ::fork();
        if (pid == 0) {
            ::dup2(out_pipe[1], STDOUT_FILENO);
            int dn = ::open("/dev/null", O_WRONLY);
            if (dn >= 0) { ::dup2(dn, STDERR_FILENO); ::close(dn); }
            ::close(out_pipe[0]); ::close(out_pipe[1]);
            ::execlp("pdftotext", "pdftotext", path.string().c_str(), "-", static_cast<char*>(nullptr));
            _exit(127);
        }
        ::close(out_pipe[1]);
        if (pid > 0) {
            std::string all_text;
            char buf[16384];
            while (true) {
                ssize_t n = ::read(out_pipe[0], buf, sizeof(buf));
                if (n <= 0) break;
                all_text.append(buf, static_cast<size_t>(n));
            }
            ::close(out_pipe[0]);
            int st = 0;
            ::waitpid(pid, &st, 0);

            if (!all_text.empty()) {
                std::vector<std::string> pages;
                size_t start = 0;
                while (start <= all_text.size()) {
                    size_t ff = all_text.find('\f', start);
                    if (ff == std::string::npos) {
                        std::string tail = trim_s(std::string_view(all_text).substr(start));
                        if (!tail.empty()) pages.push_back(std::move(tail));
                        break;
                    }
                    pages.push_back(trim_s(std::string_view(all_text).substr(start, ff - start)));
                    start = ff + 1;
                }
                constexpr size_t kPagesPerChunk = 8;
                for (size_t i = 0; i < pages.size(); i += kPagesPerChunk) {
                    size_t end = std::min(i + kPagesPerChunk, pages.size());
                    std::string chunk;
                    for (size_t p = i; p < end; ++p) {
                        if (!pages[p].empty()) {
                            if (!chunk.empty()) chunk += "\n\n";
                            chunk += pages[p];
                        }
                    }
                    if (!chunk.empty()) {
                        chapters.push_back(BookChapter{
                            "Pages " + std::to_string(i + 1) + "-" + std::to_string(end),
                            std::move(chunk),
                        });
                    }
                }
            }
        } else {
            ::close(out_pipe[0]);
        }
    }
#endif
    if (chapters.empty()) {
        chapters.push_back(BookChapter{"Document", "Could not extract readable text from PDF."});
    }
    return chapters;
}

std::vector<BookChapter> chunk_plain_words(const std::string& stem, const std::string& text, size_t max_words = 1500) {
    std::istringstream iss(text);
    std::vector<std::string> words;
    std::string w;
    while (iss >> w) words.push_back(std::move(w));
    if (words.empty()) {
        std::string t = trim_s(text);
        if (t.empty()) return {};
        return {BookChapter{stem, std::move(t)}};
    }

    std::vector<BookChapter> out;
    for (size_t i = 0; i < words.size(); i += max_words) {
        size_t end = std::min(i + max_words, words.size());
        std::string joined;
        for (size_t k = i; k < end; ++k) {
            if (k > i) joined.push_back(' ');
            joined += words[k];
        }
        out.push_back(BookChapter{
            stem + " - Part " + std::to_string(i / max_words + 1),
            std::move(joined),
        });
    }
    return out;
}

std::vector<BookChapter> load_txt_or_archive(const std::filesystem::path& path) {
    std::string raw = read_file_all(path);
    std::string stem = path.stem().string();
    std::string ext = to_lower_s(path.extension().string());

    if (ext == ".html" || ext == ".htm" || ext == ".xhtml") {
        auto [hdr, prose] = parse_html_to_prose(raw);
        return chunk_plain_words(hdr.empty() ? stem : hdr, prose);
    }

    // Multi-file archive bundle: ===== FILE N/M: filename =====
    const std::string marker = "\n===== FILE ";
    if (raw.find(marker) != std::string::npos) {
        std::vector<BookChapter> chapters;
        const auto& skip_set = skip_frontmatter_names();
        size_t pos = 0;
        while ((pos = raw.find(marker, pos)) != std::string::npos) {
            size_t colon = raw.find(": ", pos);
            size_t end_hdr = raw.find(" =====\n", pos);
            if (colon == std::string::npos || end_hdr == std::string::npos || colon > end_hdr) {
                pos += marker.size();
                continue;
            }
            std::string fname = trim_s(std::string_view(raw).substr(colon + 2, end_hdr - (colon + 2)));
            size_t content_start = end_hdr + 7;
            size_t next_pos = raw.find(marker, content_start);
            std::string content = trim_s(
                std::string_view(raw).substr(
                    content_start,
                    next_pos == std::string::npos ? (raw.size() - content_start) : (next_pos - content_start)));
            pos = (next_pos == std::string::npos) ? raw.size() : next_pos;

            if (content.size() < 200) continue;
            std::string fstem = std::filesystem::path(fname).stem().string();
            std::string fstem_low = to_lower_s(fstem);
            bool skip = false;
            for (const auto& sk : skip_set) {
                if (fstem_low == sk) { skip = true; break; }
            }
            if (skip) continue;
            chapters.push_back(BookChapter{title_case_slug(fstem), std::move(content)});
        }
        if (!chapters.empty()) return chapters;
    }

    // Split on explicit Chapter / Part / Section lines
    std::vector<size_t> cuts{0};
    std::istringstream lss(raw);
    std::string line;
    size_t offset = 0;
    while (std::getline(lss, line)) {
        std::string tl = trim_s(line);
        std::string low = to_lower_s(tl);
        auto starts_kw = [&](std::string_view kw) {
            if (low.size() <= kw.size() || low.rfind(kw, 0) != 0) return false;
            size_t p = kw.size();
            if (!std::isspace(static_cast<unsigned char>(low[p]))) return false;
            while (p < low.size() && std::isspace(static_cast<unsigned char>(low[p]))) ++p;
            return p < low.size() && std::isdigit(static_cast<unsigned char>(low[p]));
        };
        if (offset > 0 && (starts_kw("chapter") || starts_kw("part") || starts_kw("section"))) {
            cuts.push_back(offset);
        }
        offset += line.size() + 1;
    }

    if (cuts.size() > 2) {
        std::vector<BookChapter> chapters;
        for (size_t i = 0; i < cuts.size(); ++i) {
            size_t s = cuts[i];
            size_t e = (i + 1 < cuts.size()) ? cuts[i + 1] : raw.size();
            std::string body = trim_s(std::string_view(raw).substr(s, e - s));
            if (body.empty()) continue;
            size_t nl = body.find('\n');
            std::string first_ln = trim_s(std::string_view(body).substr(0, nl == std::string::npos ? body.size() : nl));
            if (first_ln.size() > 72) first_ln.resize(72);
            chapters.push_back(BookChapter{
                first_ln.empty() ? ("Section " + std::to_string(i + 1)) : first_ln,
                std::move(body),
            });
        }
        if (!chapters.empty()) return chapters;
    }

    return chunk_plain_words(stem, raw);
}

std::vector<BookChapter> load_book_directory(const std::filesystem::path& dir) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = to_lower_s(entry.path().extension().string());
        if (ext == ".md" || ext == ".txt" || ext == ".html" || ext == ".xhtml") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    std::vector<BookChapter> chapters;
    const auto& skip_set = skip_frontmatter_names();

    for (const auto& f : files) {
        std::string stem = f.stem().string();
        // Strip leading numeric prefix like "005_" or "01-"
        size_t p = 0;
        while (p < stem.size() && std::isdigit(static_cast<unsigned char>(stem[p]))) ++p;
        if (p > 0 && p < stem.size() && (stem[p] == '-' || stem[p] == '_')) {
            stem = stem.substr(p + 1);
        }
        if (skip_set.count(to_lower_s(stem)) > 0) continue;

        std::string raw = read_file_all(f);
        std::string ext = to_lower_s(f.extension().string());
        std::string title;
        std::string prose;
        if (ext == ".html" || ext == ".xhtml") {
            auto [h, pr] = parse_html_to_prose(raw);
            title = h.empty() ? title_case_slug(stem) : h;
            prose = std::move(pr);
        } else {
            title = title_case_slug(stem);
            prose = trim_s(raw);
        }
        if (prose.size() < 150) continue;
        chapters.push_back(BookChapter{std::move(title), std::move(prose)});
    }

    if (chapters.empty()) {
        for (const auto& f : files) {
            std::string raw = trim_s(read_file_all(f));
            if (raw.size() > 40) {
                chapters.push_back(BookChapter{title_case_slug(f.stem().string()), std::move(raw)});
            }
        }
    }
    return chapters;
}

}  // namespace

std::vector<BookChapter> BookLoader::load(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        return load_book_directory(path);
    }
    if (!std::filesystem::is_regular_file(path, ec)) {
        return {};
    }
    std::string ext = to_lower_s(path.extension().string());
    if (ext == ".epub") {
        return load_epub_native(path);
    }
    if (ext == ".pdf") {
        return load_pdf_native(path);
    }
    return load_txt_or_archive(path);
}

std::vector<LibraryEntry> BookLoader::scan_local_library(const std::map<std::string, int>& progress) {
    std::filesystem::path lib_dir;
    if (const char* env = std::getenv("LUME_LIBRARY_DIR"); env && *env) {
        lib_dir = env;
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        lib_dir = std::filesystem::path(home) / "VDT" / "books";
    }

    std::vector<LibraryEntry> entries;
    std::error_code ec;
    if (!lib_dir.empty() && std::filesystem::is_directory(lib_dir, ec)) {
        std::vector<std::filesystem::path> top_dirs;
        for (const auto& e : std::filesystem::directory_iterator(lib_dir, ec)) {
            if (e.is_directory(ec)) top_dirs.push_back(e.path());
        }
        std::sort(top_dirs.begin(), top_dirs.end());

        for (const auto& entry : top_dirs) {
            std::vector<std::filesystem::path> subdirs;
            bool has_files = false;
            for (const auto& sub : std::filesystem::directory_iterator(entry, ec)) {
                if (sub.is_directory(ec)) {
                    subdirs.push_back(sub.path());
                } else if (sub.is_regular_file(ec)) {
                    std::string ext = to_lower_s(sub.path().extension().string());
                    if (ext == ".md" || ext == ".txt" || ext == ".epub" || ext == ".pdf") {
                        has_files = true;
                    }
                }
            }
            std::sort(subdirs.begin(), subdirs.end());

            if (has_files && subdirs.empty()) {
                std::string p_str = entry.string();
                auto pit = progress.find(p_str);
                int ch = (pit != progress.end()) ? pit->second : 0;
                entries.push_back(LibraryEntry{
                    "Library / " + title_case_slug(entry.filename().string()),
                    p_str,
                    ch,
                });
            } else {
                std::string cat = title_case_slug(entry.filename().string());
                for (const auto& bdir : subdirs) {
                    std::string p_str = bdir.string();
                    auto pit = progress.find(p_str);
                    int ch = (pit != progress.end()) ? pit->second : 0;
                    entries.push_back(LibraryEntry{
                        cat + " / " + title_case_slug(bdir.filename().string()),
                        p_str,
                        ch,
                    });
                }
            }
        }
    }
    return entries;
}

ProgressStore::ProgressStore(std::filesystem::path file_path)
    : path_(file_path.empty() ? (get_user_config_dir() / "progress.json") : std::move(file_path)) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(path_, ec)) {
        try {
            JsonValue doc = JsonValue::parse(read_file_all(path_));
            if (doc.is_object()) {
                for (const auto& [k, v] : doc.as_object()) {
                    map_[k] = std::max(0, v.as_int(0));
                }
            }
        } catch (...) {
            map_.clear();
        }
    }
}

int ProgressStore::get_chapter(const std::string& book_path) const {
    auto it = map_.find(book_path);
    return (it != map_.end()) ? it->second : 0;
}

void ProgressStore::save_chapter(const std::string& book_path, int chapter_idx) {
    if (book_path.empty()) return;
    map_[book_path] = std::max(0, chapter_idx);
    try {
        if (path_.has_parent_path()) {
            std::filesystem::create_directories(path_.parent_path());
        }
        JsonValue::Object obj;
        for (const auto& [k, v] : map_) obj[k] = JsonValue(v);
        std::filesystem::path tmp = path_;
        tmp += ".tmp";
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            std::string body = JsonValue(std::move(obj)).dump(2) + "\n";
            ofs.write(body.data(), static_cast<std::streamsize>(body.size()));
        }
        std::filesystem::rename(tmp, path_);
    } catch (...) {
    }
}

}  // namespace lume
