#include "lume/tts.hpp"

#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>

#if defined(__linux__) || defined(__APPLE__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace lume {
namespace {

constexpr const char* kSpeechHost = "speech.platform.bing.com";
constexpr const char* kTrustedToken = "6A5AA1D4EAFF4E9FB37E23D68491D6F4";
constexpr const char* kChromiumFullVer = "143.0.3650.75";
constexpr const char* kChromiumMajor = "143";
constexpr const char* kSecMsGecVer = "2-143.0.3650.75";
constexpr double kWinEpoch = 11644473600.0;

std::atomic<double> g_clock_skew_sec{0.0};
std::atomic<uint64_t> g_tts_cancel_epoch{0};
#if defined(__linux__) || defined(__APPLE__)
std::atomic<pid_t> g_active_tts_pgid{0};
#endif

// ── Exact C++20 Port of Edge Sec-MS-GEC v2 (CS64 + Salted SHA-256) ───────────

constexpr std::array<uint32_t, 8> kSha256Initial{{
    0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
    0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
}};

constexpr std::array<uint32_t, 8> kSha256State{{
    0xFD9FBEA2U, 0x91243CE7U, 0xBE499094U, 0xCD2E1E0AU,
    0x6C006F49U, 0x04BD35ABU, 0xFEB0A7E4U, 0x03EFFBD2U,
}};

constexpr std::array<uint32_t, 14> kSha256Schedule{{
    0xEB24BF9EU, 0x1558691FU, 0xA0C09EE2U, 0x0CFA32BAU, 0xA622EE8CU,
    0xD1DD9491U, 0xC0DD25A0U, 0xF9E70AB6U, 0xF0C31573U, 0x7058CE4EU,
    0x7188E606U, 0x00E5AB33U, 0xD258B060U, 0x72766564U,
}};

constexpr std::array<uint32_t, 64> kSha256RoundConstants{{
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U, 0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U, 0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU, 0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U, 0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U, 0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U, 0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U, 0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U, 0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U,
}};

constexpr uint32_t kSha256Adjustment = 0xC9DC06A7U;
constexpr uint32_t kSha256Sigma0Adjustment = 0x059C0B80U;
constexpr uint32_t kSha256Sigma1Adjustment = 0x000B92C0U;

constexpr std::array<std::pair<uint32_t, uint32_t>, 14> kCs64Coeffs{{
    {0xE82E91B1U, 0xB32700D0U}, {0x44DE24C6U, 0x88DFF51DU},
    {0x3BEB65BCU, 0x29514038U}, {0xC89C5933U, 0xB328CBDFU},
    {0x8D1EC211U, 0xD405B4D5U}, {0x314EF5D5U, 0x26E55F3CU},
    {0xE92491B1U, 0x607801C6U}, {0xF0A5B9D5U, 0x82B2C1FBU},
    {0x06064CF3U, 0xFA51A3DAU}, {0xDA79FA60U, 0x207CC464U},
    {0xBED20560U, 0x3C3C74F3U}, {0x89F9C9F8U, 0xD2D14B61U},
    {0x35FA38C6U, 0xBB04A2C1U}, {0xCB49E3C6U, 0xC5626167U},
}};

constexpr uint32_t kCs64Factor = 0x82893933U;
constexpr uint32_t kCs64Adj0 = 0xF2F90B1AU;
constexpr uint32_t kCs64Adj1 = 0x0B1A0000U;

constexpr uint32_t rotr32(uint32_t v, unsigned int n) noexcept {
    return (v >> n) | (v << (32U - n));
}

constexpr uint32_t rol16(uint32_t v) noexcept {
    return (v << 16U) | (v >> 16U);
}

constexpr uint32_t sigma0(uint32_t v) noexcept {
    return rotr32(v, 7) ^ rotr32(v, 18) ^ (v >> 3U);
}

constexpr uint32_t sigma1(uint32_t v) noexcept {
    return rotr32(v, 17) ^ rotr32(v, 19) ^ (v >> 10U);
}

void expand_sha256_schedule(std::array<uint32_t, 64>& w, size_t first_word) noexcept {
    for (size_t i = first_word; i < 64; ++i) {
        w[i] = sigma1(w[i - 2]) + w[i - 7] + sigma0(w[i - 15]) + w[i - 16];
    }
}

std::array<uint32_t, 8> sha256_rounds(
    const std::array<uint32_t, 8>& state,
    const std::array<uint32_t, 64>& words,
    size_t first_round) noexcept {
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (size_t idx = first_round; idx < 64; ++idx) {
        uint32_t k = (first_round == 14 && idx == 14) ? kSha256Adjustment : kSha256RoundConstants[idx];
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = g ^ (e & (f ^ g));
        uint32_t t1 = h + S1 + ch + k + words[idx];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) | (c & (a | b));
        uint32_t t2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    return {a, b, c, d, e, f, g, h};
}

std::array<uint8_t, 32> gec_sha256_digest(std::string_view data) {
    if (data.size() < 7) {
        throw std::invalid_argument("Sec-MS-GEC input must be >= 7 bytes");
    }
    std::array<uint32_t, 64> w0{};
    w0[14] = (static_cast<uint32_t>(static_cast<uint8_t>(data[0])) << 16U) |
             (static_cast<uint32_t>(static_cast<uint8_t>(data[1])) << 8U) |
             static_cast<uint32_t>(static_cast<uint8_t>(data[2]));
    w0[15] = (static_cast<uint32_t>(static_cast<uint8_t>(data[3])) << 24U) |
             (static_cast<uint32_t>(static_cast<uint8_t>(data[4])) << 16U) |
             (static_cast<uint32_t>(static_cast<uint8_t>(data[5])) << 8U) |
             static_cast<uint32_t>(static_cast<uint8_t>(data[6]));

    for (size_t idx = 16; idx < 30; ++idx) {
        uint32_t val = kSha256Schedule[idx - 16];
        if (idx - 2 >= 14) {
            val += (idx == 16) ? (sigma1(w0[idx - 2]) ^ kSha256Sigma1Adjustment) : sigma1(w0[idx - 2]);
        }
        if (idx - 7 >= 14) {
            val += w0[idx - 7];
        }
        if (idx - 15 >= 14) {
            val += (idx == 29) ? (sigma0(w0[idx - 15]) ^ kSha256Sigma0Adjustment) : sigma0(w0[idx - 15]);
        }
        w0[idx] = val;
    }
    w0[30] = sigma1(w0[28]) + w0[23] + sigma0(w0[15]) + w0[14] + kSha256Adjustment - kSha256RoundConstants[14];
    expand_sha256_schedule(w0, 31);

    auto work0 = sha256_rounds(kSha256State, w0, 14);
    std::array<uint32_t, 8> state{};
    for (size_t i = 0; i < 8; ++i) state[i] = kSha256Initial[i] + work0[i];

    const uint64_t total_len = 57ULL + data.size();
    std::vector<uint8_t> padded(data.begin() + 7, data.end());
    padded.push_back(0x80U);
    size_t pad_zeros = (64 - ((total_len + 9) % 64)) % 64;
    padded.insert(padded.end(), pad_zeros, 0x00U);
    uint64_t bit_len = total_len * 8ULL;
    for (int shift = 56; shift >= 0; shift -= 8) {
        padded.push_back(static_cast<uint8_t>((bit_len >> shift) & 0xFFU));
    }

    for (size_t off = 0; off < padded.size(); off += 64) {
        std::array<uint32_t, 64> w{};
        for (size_t j = 0; j < 16; ++j) {
            const uint8_t* p = padded.data() + off + j * 4;
            w[j] = (static_cast<uint32_t>(p[0]) << 24U) |
                   (static_cast<uint32_t>(p[1]) << 16U) |
                   (static_cast<uint32_t>(p[2]) << 8U) |
                   static_cast<uint32_t>(p[3]);
        }
        expand_sha256_schedule(w, 16);
        auto work = sha256_rounds(state, w, 0);
        for (size_t i = 0; i < 8; ++i) state[i] += work[i];
    }

    std::array<uint8_t, 32> digest{};
    for (size_t i = 0; i < 8; ++i) {
        digest[i * 4 + 0] = static_cast<uint8_t>((state[i] >> 24U) & 0xFFU);
        digest[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16U) & 0xFFU);
        digest[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8U) & 0xFFU);
        digest[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xFFU);
    }
    return digest;
}

std::pair<uint32_t, uint32_t> gec_cs64_digest(std::string_view data, const std::array<uint8_t, 32>& digest) {
    auto u32_le = [](const uint8_t* p) -> uint32_t {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8U) |
               (static_cast<uint32_t>(p[2]) << 16U) |
               (static_cast<uint32_t>(p[3]) << 24U);
    };
    uint32_t key_a = u32_le(digest.data()) | 1U;
    uint32_t key_b = u32_le(digest.data() + 4) | 1U;
    uint32_t factors[2] = {key_a * kCs64Factor, key_b * kCs64Factor};

    std::vector<uint32_t> terms;
    std::vector<uint32_t> offsets;
    terms.reserve(32);
    offsets.reserve(32);
    for (size_t i = 0; i < kCs64Coeffs.size(); ++i) {
        terms.push_back(kCs64Coeffs[i].first * factors[i % 2]);
        offsets.push_back(kCs64Coeffs[i].second);
    }

    std::vector<uint8_t> prefixed;
    prefixed.reserve(1 + data.size() + 8);
    prefixed.push_back(0x00U);
    prefixed.insert(prefixed.end(), data.begin(), data.end());
    while ((prefixed.size() % 4) != 0) prefixed.push_back(0x00U);
    size_t word_count = prefixed.size() / 4;
    if (word_count % 2 != 0) {
        prefixed.insert(prefixed.end(), 4, 0x00U);
        ++word_count;
    }

    for (size_t i = 0; i < word_count; ++i) {
        uint32_t word = u32_le(prefixed.data() + i * 4);
        uint32_t term = word * ((i % 2 == 0) ? key_a : key_b);
        uint32_t off = rol16(word) * ((i % 2 == 0) ? 0xEF0569FBU : 0xC31713DBU);
        if (i == 0) {
            term += kCs64Adj0 * factors[0];
            off += kCs64Adj1;
        }
        terms.push_back(term);
        offsets.push_back(off);
    }

    uint32_t swap_acc = 0, swap_last = 0, state = 0, acc = 0;
    for (size_t i = 0; i < terms.size(); i += 2) {
        uint32_t x = terms[i];
        uint32_t y = terms[i + 1];

        uint32_t t = rol16(offsets[i] + x);
        uint32_t q = t * 0x76F50F34U;
        swap_acc += (rol16(q) * 0xC3EFEA97U + q);

        t = rol16(offsets[i + 1] + y);
        q = t * 0x1881CE3CU;
        swap_last = (rol16(q) * 0x35BD1EC9U + q);
        swap_acc += swap_last;

        state = state * key_a + x;
        state = rol16(state) * 0xCF98B111U;
        state = rol16(state) * 0x87085B9FU;
        state = rol16(state) * 0x12CEB96DU;
        state = rol16(state) * 0x257E1D83U;
        acc += state;

        t = state * key_b + y;
        t = rol16(t) * 0xA27416F5U;
        t = rol16(t) * 0xD38396FFU;
        state = rol16(rol16(t) * 0x7C932B89U) * 0xBFA49F69U;
        acc += state;
    }
    return {swap_last ^ state, swap_acc ^ acc};
}

std::string hex_upper(const uint8_t* bytes, size_t len) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[2 * i] = kHex[(bytes[i] >> 4U) & 0x0FU];
        out[2 * i + 1] = kHex[bytes[i] & 0x0FU];
    }
    return out;
}

std::string random_hex(size_t num_bytes, bool upper = false) {
    std::vector<uint8_t> buf(num_bytes);
    if (RAND_bytes(buf.data(), static_cast<int>(num_bytes)) != 1) {
        for (size_t i = 0; i < num_bytes; ++i) buf[i] = static_cast<uint8_t>((i * 131 + 17) & 0xFF);
    }
    std::string h = hex_upper(buf.data(), buf.size());
    if (!upper) {
        std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
    }
    return h;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    std::string out(((len + 2) / 3) * 4, '\0');
    int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), data, static_cast<int>(len));
    if (n >= 0) out.resize(static_cast<size_t>(n));
    return out;
}

std::string js_utc_timestamp() {
    std::time_t now = std::time(nullptr);
    std::tm gmt{};
#if defined(_WIN32)
    gmtime_s(&gmt, &now);
#else
    gmtime_r(&now, &gmt);
#endif
    char buf[128];
    std::strftime(buf, sizeof(buf), "%a %b %d %Y %H:%M:%S GMT+0000 (Coordinated Universal Time)", &gmt);
    return buf;
}

std::string xml_escape_clean(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 32);
    for (unsigned char c : sv) {
        if (c <= 8 || c == 11 || c == 12 || (c >= 14 && c <= 31)) {
            out.push_back(' ');
            continue;
        }
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '\'': out += "&apos;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(static_cast<char>(c)); break;
        }
    }
    return out;
}

// ── RAII OpenSSL TLS 1.3 Socket & RFC 6455 WebSocket Client ──────────────────

class TlsSocket {
public:
    TlsSocket() = default;
    ~TlsSocket() { close(); }
    TlsSocket(const TlsSocket&) = delete;
    TlsSocket& operator=(const TlsSocket&) = delete;

    bool connect_host(
        const char* host,
        const char* port,
        int timeout_ms = 6500,
        const std::function<bool()>& cancel_fn = {}) {
#if defined(__linux__) || defined(__APPLE__)
        timeout_ms_ = std::max(200, timeout_ms);
        start_epoch_ = g_tts_cancel_epoch.load(std::memory_order_acquire);
        cancel_fn_ = cancel_fn;

        if (cancelled()) {
            return false;
        }

        struct addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (::getaddrinfo(host, port, &hints, &res) != 0 || !res) {
            return false;
        }

        int sock = -1;
        for (auto* p = res; p != nullptr; p = p->ai_next) {
            if (cancelled()) break;
            int fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (fd < 0) continue;
            int flags = ::fcntl(fd, F_GETFL, 0);
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
            int rc = ::connect(fd, p->ai_addr, p->ai_addrlen);
            if (rc == 0) {
                sock = fd;
                break;
            }
            if (errno == EINPROGRESS) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms_);
                while (std::chrono::steady_clock::now() < deadline) {
                    if (cancelled()) {
                        break;
                    }
                    struct pollfd pfd{fd, POLLOUT, 0};
                    int pr = ::poll(&pfd, 1, 15);
                    if (pr < 0) {
                        if (errno == EINTR) continue;
                        break;
                    }
                    if (pr == 0) continue;
                    int so_err = 0;
                    socklen_t slen = sizeof(so_err);
                    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
                        sock = fd;
                    }
                    break;
                }
            }
            if (sock >= 0) break;
            ::close(fd);
        }
        ::freeaddrinfo(res);
        if (sock < 0) return false;

        ctx_ = SSL_CTX_new(TLS_client_method());
        if (!ctx_) {
            ::close(sock);
            return false;
        }
        SSL_CTX_set_default_verify_paths(ctx_);
        ssl_ = SSL_new(ctx_);
        if (!ssl_) {
            ::close(sock);
            close();
            return false;
        }
        fd_ = sock;
        SSL_set_fd(ssl_, fd_);
        SSL_set_tlsext_host_name(ssl_, host);

        const auto hs_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms_);
        while (true) {
            if (cancelled()) {
                close();
                return false;
            }
            int rc = SSL_connect(ssl_);
            if (rc == 1) break;
            int err = SSL_get_error(ssl_, rc);
            if (err == SSL_ERROR_WANT_READ) {
                if (!wait_io(false, hs_deadline)) {
                    close();
                    return false;
                }
            } else if (err == SSL_ERROR_WANT_WRITE) {
                if (!wait_io(true, hs_deadline)) {
                    close();
                    return false;
                }
            } else {
                close();
                return false;
            }
        }
        return true;
#else
        (void)host; (void)port; (void)timeout_ms; (void)cancel_fn;
        return false;
#endif
    }

    bool write_all(const void* buf, size_t len) {
        if (!ssl_) return false;
        const auto* p = static_cast<const uint8_t*>(buf);
        size_t sent = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms_);
        while (sent < len) {
            if (cancelled()) return false;
            int n = SSL_write(ssl_, p + sent, static_cast<int>(len - sent));
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            int err = SSL_get_error(ssl_, n);
            if (err == SSL_ERROR_WANT_READ) {
                if (!wait_io(false, deadline)) return false;
            } else if (err == SSL_ERROR_WANT_WRITE) {
                if (!wait_io(true, deadline)) return false;
            } else {
                return false;
            }
        }
        return true;
    }

    int read_some(void* buf, size_t max_len) {
        if (!ssl_) return -1;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms_);
        while (true) {
            if (cancelled()) return -1;
            int n = SSL_read(ssl_, buf, static_cast<int>(max_len));
            if (n > 0) return n;
            int err = SSL_get_error(ssl_, n);
            if (err == SSL_ERROR_ZERO_RETURN) return 0;
            if (err == SSL_ERROR_WANT_READ) {
                if (!wait_io(false, deadline)) return -1;
            } else if (err == SSL_ERROR_WANT_WRITE) {
                if (!wait_io(true, deadline)) return -1;
            } else {
                return -1;
            }
        }
    }

    bool read_exact(void* buf, size_t len) {
        auto* p = static_cast<uint8_t*>(buf);
        size_t got = 0;
        while (got < len) {
            int n = read_some(p + got, len - got);
            if (n <= 0) return false;
            got += static_cast<size_t>(n);
        }
        return true;
    }

    void close() noexcept {
        if (ssl_) {
            SSL_shutdown(ssl_);
            SSL_free(ssl_);
            ssl_ = nullptr;
        }
        if (ctx_) {
            SSL_CTX_free(ctx_);
            ctx_ = nullptr;
        }
#if defined(__linux__) || defined(__APPLE__)
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
#endif
    }

private:
    [[nodiscard]] bool cancelled() const noexcept {
        return g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch_ ||
               (cancel_fn_ && cancel_fn_());
    }

    bool wait_io(bool want_write, std::chrono::steady_clock::time_point deadline) const noexcept {
#if defined(__linux__) || defined(__APPLE__)
        if (fd_ < 0) return false;
        while (std::chrono::steady_clock::now() < deadline) {
            if (cancelled()) return false;
            struct pollfd pfd{fd_, static_cast<short>(want_write ? POLLOUT : POLLIN), 0};
            int pr = ::poll(&pfd, 1, 15);
            if (pr < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (pr > 0) return true;
        }
        return false;
#else
        (void)want_write; (void)deadline;
        return false;
#endif
    }

    int fd_ = -1;
    SSL_CTX* ctx_ = nullptr;
    SSL* ssl_ = nullptr;
    int timeout_ms_ = 6500;
    uint64_t start_epoch_ = 0;
    std::function<bool()> cancel_fn_{};
};

bool ws_send_text(TlsSocket& tls, std::string_view payload) {
    const size_t len = payload.size();
    const size_t hdr_len = (len < 126) ? 2 : (len <= 0xFFFFU ? 4 : 10);
    std::vector<uint8_t> frame(hdr_len + 4 + len, 0);
    frame[0] = 0x81U;  // FIN + text opcode
    if (len < 126) {
        frame[1] = static_cast<uint8_t>(0x80U | len);
    } else if (len <= 0xFFFFU) {
        frame[1] = 0x80U | 126U;
        frame[2] = static_cast<uint8_t>((len >> 8U) & 0xFFU);
        frame[3] = static_cast<uint8_t>(len & 0xFFU);
    } else {
        frame[1] = 0x80U | 127U;
        for (int s = 0; s < 8; ++s) {
            frame[2 + static_cast<size_t>(s)] =
                static_cast<uint8_t>((static_cast<uint64_t>(len) >> (56 - 8 * s)) & 0xFFU);
        }
    }
    uint8_t mask[4];
    if (RAND_bytes(mask, 4) != 1) {
        mask[0] = 0x37; mask[1] = 0xFA; mask[2] = 0x21; mask[3] = 0x3D;
    }
    std::memcpy(frame.data() + hdr_len, mask, 4);
    uint8_t* dst = frame.data() + hdr_len + 4;
    for (size_t i = 0; i < len; ++i) {
        dst[i] = static_cast<uint8_t>(payload[i]) ^ mask[i & 3U];
    }
    return tls.write_all(frame.data(), frame.size());
}

bool synthesize_edge_mp3(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    std::vector<uint8_t>& out_mp3,
    const std::function<bool()>& cancel_fn = {}) {
    out_mp3.clear();
    if (cancel_fn && cancel_fn()) return false;
    double now_unix = static_cast<double>(std::time(nullptr)) + g_clock_skew_sec.load();
    std::string gec = generate_sec_ms_gec_v2(now_unix);
    std::string conn_id = random_hex(16, false);
    std::string muid = random_hex(16, true);

    uint8_t ws_key_raw[16];
    RAND_bytes(ws_key_raw, 16);
    std::string ws_key = base64_encode(ws_key_raw, 16);

    TlsSocket tls;
    if (!tls.connect_host(kSpeechHost, "443", 6500, cancel_fn)) {
        return false;
    }

    std::ostringstream req;
    req << "GET /consumer/speech/synthesize/readaloud/edge/v1?TrustedClientToken=" << kTrustedToken
        << "&ConnectionId=" << conn_id
        << "&Sec-MS-GEC=" << gec
        << "&Sec-MS-GEC-Version=" << kSecMsGecVer << " HTTP/1.1\r\n"
        << "Host: " << kSpeechHost << "\r\n"
        << "Upgrade: websocket\r\n"
        << "Connection: Upgrade\r\n"
        << "Sec-WebSocket-Key: " << ws_key << "\r\n"
        << "Sec-WebSocket-Version: 13\r\n"
        << "Pragma: no-cache\r\n"
        << "Cache-Control: no-cache\r\n"
        << "Origin: chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold\r\n"
        << "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
        << "(KHTML, like Gecko) Chrome/" << kChromiumMajor << ".0.0.0 Safari/537.36 Edg/"
        << kChromiumMajor << ".0.0.0\r\n"
        << "Accept-Language: en-US,en;q=0.9\r\n"
        << "Cookie: MUID=" << muid << ";\r\n\r\n";

    std::string req_s = req.str();
    if (!tls.write_all(req_s.data(), req_s.size())) {
        return false;
    }

    // Read HTTP 101 Switching Protocols header byte-by-byte until \r\n\r\n so no WS frame bytes are lost
    std::string resp_hdr;
    resp_hdr.reserve(512);
    char ch = 0;
    while (resp_hdr.size() < 8192) {
        if (tls.read_some(&ch, 1) <= 0) return false;
        resp_hdr.push_back(ch);
        if (resp_hdr.size() >= 4 && resp_hdr.compare(resp_hdr.size() - 4, 4, "\r\n\r\n") == 0) {
            break;
        }
    }
    if (resp_hdr.find(" 101 ") == std::string::npos) {
        return false;
    }

    std::string ts = js_utc_timestamp();
    std::string cfg_msg =
        "X-Timestamp:" + ts + "\r\n"
        "Content-Type:application/json; charset=utf-8\r\n"
        "Path:speech.config\r\n\r\n"
        "{\"context\":{\"synthesis\":{\"audio\":{\"metadataoptions\":{"
        "\"sentenceBoundaryEnabled\":\"true\",\"wordBoundaryEnabled\":\"false\"},"
        "\"outputFormat\":\"audio-24khz-48kbitrate-mono-mp3\"}}}}\r\n";
    if (!ws_send_text(tls, cfg_msg)) return false;

    std::string ssml =
        "<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'>"
        "<voice name='" + std::string(voice_id) + "'>"
        "<prosody pitch='" + format_pitch(pitch_hz) + "' rate='" + format_rate(rate_pct) +
        "' volume='" + format_volume(volume_pct) + "'>" +
        xml_escape_clean(text) +
        "</prosody></voice></speak>";

    std::string ssml_msg =
        "X-RequestId:" + random_hex(16, false) + "\r\n"
        "Content-Type:application/ssml+xml\r\n"
        "X-Timestamp:" + ts + "Z\r\n"
        "Path:ssml\r\n\r\n" + ssml;
    if (!ws_send_text(tls, ssml_msg)) return false;

    // Receive WebSocket frames until Path:turn.end
    std::vector<uint8_t> msg_buf;
    uint8_t msg_opcode = 0;

    while (true) {
        uint8_t hdr[2];
        if (!tls.read_exact(hdr, 2)) break;
        bool fin = (hdr[0] & 0x80U) != 0;
        uint8_t opcode = hdr[0] & 0x0FU;
        bool masked = (hdr[1] & 0x80U) != 0;
        uint64_t plen = hdr[1] & 0x7FU;

        if (plen == 126) {
            uint8_t ext[2];
            if (!tls.read_exact(ext, 2)) break;
            plen = (static_cast<uint64_t>(ext[0]) << 8U) | ext[1];
        } else if (plen == 127) {
            uint8_t ext[8];
            if (!tls.read_exact(ext, 8)) break;
            plen = 0;
            for (int i = 0; i < 8; ++i) plen = (plen << 8U) | ext[i];
        }
        if (plen > 32 * 1024 * 1024) break;

        uint8_t mask_key[4] = {0, 0, 0, 0};
        if (masked && !tls.read_exact(mask_key, 4)) break;

        std::vector<uint8_t> payload(static_cast<size_t>(plen));
        if (plen > 0 && !tls.read_exact(payload.data(), payload.size())) break;
        if (masked) {
            for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask_key[i & 3U];
        }

        if (opcode == 0x8) {  // Close
            break;
        }
        if (opcode == 0x9) {  // Ping -> Pong
            uint8_t pong[2] = {0x8AU, 0x80U};
            uint8_t pm[4] = {0, 0, 0, 0};
            tls.write_all(pong, 2);
            tls.write_all(pm, 4);
            continue;
        }

        if (opcode != 0x0) {
            msg_opcode = opcode;
            msg_buf = std::move(payload);
        } else {
            msg_buf.insert(msg_buf.end(), payload.begin(), payload.end());
        }
        if (!fin) continue;

        if (msg_opcode == 0x1) {  // Text
            std::string_view sv(reinterpret_cast<const char*>(msg_buf.data()), msg_buf.size());
            if (sv.find("Path:turn.end") != std::string_view::npos) {
                break;
            }
        } else if (msg_opcode == 0x2) {  // Binary audio frame
            if (msg_buf.size() >= 2) {
                size_t hlen = (static_cast<size_t>(msg_buf[0]) << 8U) | msg_buf[1];
                if (hlen + 2 <= msg_buf.size()) {
                    std::string_view hview(reinterpret_cast<const char*>(msg_buf.data() + 2), hlen);
                    if (hview.find("Path:audio") != std::string_view::npos &&
                        hview.find("Content-Type:audio/mpeg") != std::string_view::npos) {
                        out_mp3.insert(out_mp3.end(), msg_buf.begin() + 2 + static_cast<ptrdiff_t>(hlen), msg_buf.end());
                    }
                }
            }
        }
    }

    return !out_mp3.empty();
}

// ── Local Loopback Kokoro-82M / Zoe-Voice Studio (:8766) HTTP Client ─────────

bool http_loopback_request_port(
    uint16_t port,
    const char* method,
    const std::string& path,
    const std::string& body_json,
    std::vector<uint8_t>& out_body,
    int timeout_ms = 2500,
    const std::function<bool()>& cancel_fn = {}) {
    out_body.clear();
#if defined(__linux__) || defined(__APPLE__)
    const uint64_t start_epoch = g_tts_cancel_epoch.load(std::memory_order_acquire);
    if (cancel_fn && cancel_fn()) return false;

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    const auto now = std::chrono::steady_clock::now();
    const auto deadline = now + std::chrono::milliseconds(timeout_ms);
    const auto connect_deadline = std::min(deadline, now + std::chrono::milliseconds(220));

    int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    if (rc != 0) {
        if (errno != EINPROGRESS) { ::close(fd); return false; }
        bool connected = false;
        while (std::chrono::steady_clock::now() < connect_deadline) {
            if (g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch ||
                (cancel_fn && cancel_fn())) {
                ::close(fd);
                return false;
            }
            struct pollfd pfd{fd, POLLOUT, 0};
            int pr = ::poll(&pfd, 1, 15);
            if (pr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (pr == 0) continue;
            int so_err = 0;
            socklen_t slen = sizeof(so_err);
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
                connected = true;
            }
            break;
        }
        if (!connected) {
            ::close(fd);
            return false;
        }
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << port << "\r\n"
        << "Connection: close\r\n";
    if (!body_json.empty()) {
        req << "Content-Type: application/json\r\n"
            << "Content-Length: " << body_json.size() << "\r\n";
    }
    req << "\r\n" << body_json;
    std::string req_s = req.str();

    size_t sent = 0;
    while (sent < req_s.size()) {
        if (g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch ||
            (cancel_fn && cancel_fn()) ||
            std::chrono::steady_clock::now() >= deadline) {
            ::close(fd);
            return false;
        }
        struct pollfd pfd{fd, POLLOUT, 0};
        int pr = ::poll(&pfd, 1, 15);
        if (pr < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return false;
        }
        if (pr == 0) continue;
        ssize_t n = ::send(fd, req_s.data() + sent, req_s.size() - sent, 0);
        if (n > 0) sent += static_cast<size_t>(n);
        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        else { ::close(fd); return false; }
    }

    std::vector<uint8_t> raw;
    uint8_t buf[16384];
    bool aborted = false;
    while (true) {
        if (g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch ||
            (cancel_fn && cancel_fn()) ||
            std::chrono::steady_clock::now() >= deadline) {
            aborted = true;
            break;
        }
        struct pollfd pfd{fd, POLLIN, 0};
        int pr = ::poll(&pfd, 1, 15);
        if (pr < 0) {
            if (errno == EINTR) continue;
            aborted = true;
            break;
        }
        if (pr == 0) continue;
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0) raw.insert(raw.end(), buf, buf + n);
        else if (n == 0) break;
        else if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
        else { aborted = true; break; }
    }
    ::close(fd);
    if (aborted) return false;

    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    size_t hdr_end = sv.find("\r\n\r\n");
    if (hdr_end == std::string_view::npos || sv.substr(0, 15).find(" 200 ") == std::string_view::npos) {
        return false;
    }
    out_body.assign(raw.begin() + static_cast<ptrdiff_t>(hdr_end + 4), raw.end());
    return !out_body.empty();
#else
    (void)port; (void)method; (void)path; (void)body_json; (void)timeout_ms; (void)cancel_fn;
    return false;
#endif
}

bool http_loopback_request(
    const char* method,
    const std::string& path,
    const std::string& body_json,
    std::vector<uint8_t>& out_body,
    int timeout_ms = 2500,
    const std::function<bool()>& cancel_fn = {}) {
    return http_loopback_request_port(8766, method, path, body_json, out_body, timeout_ms, cancel_fn);
}

bool synthesize_via_kokoro_8766(
    std::string_view text,
    StereoBuffer& out,
    const std::function<bool()>& cancel_fn = {}) {
    if (cancel_fn && cancel_fn()) return false;
    JsonValue::Object payload;
    payload["text"] = JsonValue(text);
    payload["spatial_3d"] = JsonValue(true);
    std::vector<uint8_t> resp;
    if (!http_loopback_request("POST", "/api/perform", JsonValue(std::move(payload)).dump(-1), resp, 6000, cancel_fn)) {
        return false;
    }
    try {
        JsonValue doc = JsonValue::parse(std::string_view(reinterpret_cast<const char*>(resp.data()), resp.size()));
        std::string audio_url = doc.get("audio_url").as_string("");
        if (audio_url.empty()) return false;
        std::vector<uint8_t> wav_bytes;
        if (!http_loopback_request("GET", audio_url, "", wav_bytes, 4000, cancel_fn)) return false;
        StereoBuffer decoded;
        if (!decode_wav_bytes(wav_bytes.data(), wav_bytes.size(), decoded)) return false;
        out = resample_stereo_linear(decoded, kStudioSampleRate);
        return !out.empty();
    } catch (...) {
        return false;
    }
}

// ── Pipe Helper for ffmpeg MP3 -> 44.1 kHz Stereo f32le & espeak-ng Fallback ─

bool run_process_pipe(
    const std::vector<std::string>& argv,
    const uint8_t* stdin_data,
    size_t stdin_len,
    std::vector<uint8_t>& stdout_data,
    int timeout_ms = 25000,
    bool cancellable = false,
    const std::function<bool()>& cancel_fn = {}) {
    stdout_data.clear();
#if defined(__linux__) || defined(__APPLE__)
    const uint64_t start_epoch = g_tts_cancel_epoch.load(std::memory_order_acquire);
    if ((cancellable && is_tts_cancelled(start_epoch)) || (cancel_fn && cancel_fn())) {
        return false;
    }

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    if (::pipe(in_pipe) != 0) return false;
    if (::pipe(out_pipe) != 0) {
        ::close(in_pipe[0]);
        ::close(in_pipe[1]);
        return false;
    }

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(in_pipe[0]); ::close(in_pipe[1]);
        ::close(out_pipe[0]); ::close(out_pipe[1]);
        return false;
    }
    if (pid == 0) {
        // Isolate child + any grandchildren in a dedicated process group so cancellation kills the entire tree.
        ::setpgid(0, 0);
        ::dup2(in_pipe[0], STDIN_FILENO);
        ::dup2(out_pipe[1], STDOUT_FILENO);
        int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        ::close(in_pipe[0]); ::close(in_pipe[1]);
        ::close(out_pipe[0]); ::close(out_pipe[1]);
        long max_fd = ::sysconf(_SC_OPEN_MAX);
        if (max_fd < 0 || max_fd > 4096) max_fd = 4096;
        for (int fd = 3; fd < static_cast<int>(max_fd); ++fd) {
            ::close(fd);
        }
        std::vector<char*> c_args;
        c_args.reserve(argv.size() + 1);
        for (const auto& s : argv) c_args.push_back(const_cast<char*>(s.c_str()));
        c_args.push_back(nullptr);
        ::execvp(c_args[0], c_args.data());
        _exit(127);
    }

    ::setpgid(pid, pid);
    if (cancellable) {
        g_active_tts_pgid.store(pid, std::memory_order_release);
    }

    ::close(in_pipe[0]);
    ::close(out_pipe[1]);

    ::fcntl(in_pipe[1], F_SETFL, ::fcntl(in_pipe[1], F_GETFL, 0) | O_NONBLOCK);
    ::fcntl(out_pipe[0], F_SETFL, ::fcntl(out_pipe[0], F_GETFL, 0) | O_NONBLOCK);

    size_t written = 0;
    bool in_open = true;
    bool out_open = true;
    bool aborted = false;
    if (!stdin_data || stdin_len == 0) {
        ::close(in_pipe[1]);
        in_open = false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(500, timeout_ms));
    uint8_t rbuf[16384];
    while (in_open || out_open) {
        if ((cancellable && g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch) ||
            (cancel_fn && cancel_fn()) ||
            std::chrono::steady_clock::now() >= deadline) {
            aborted = true;
            break;
        }
        struct pollfd pfds[2];
        int nfds = 0;
        int in_idx = -1, out_idx = -1;
        if (in_open) {
            in_idx = nfds;
            pfds[nfds++] = {in_pipe[1], POLLOUT, 0};
        }
        if (out_open) {
            out_idx = nfds;
            pfds[nfds++] = {out_pipe[0], POLLIN, 0};
        }
        int pr = ::poll(pfds, static_cast<nfds_t>(nfds), 15);
        if (pr < 0) {
            if (errno == EINTR) continue;
            aborted = true;
            break;
        }
        if (pr == 0) continue;

        if (in_idx >= 0 && (pfds[in_idx].revents & (POLLOUT | POLLERR | POLLHUP))) {
            ssize_t nw = ::write(in_pipe[1], stdin_data + written, stdin_len - written);
            if (nw > 0) {
                written += static_cast<size_t>(nw);
                if (written >= stdin_len) {
                    ::close(in_pipe[1]);
                    in_open = false;
                }
            } else if (nw < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                // wait
            } else {
                ::close(in_pipe[1]);
                in_open = false;
            }
        }
        if (out_idx >= 0 && (pfds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t nr = ::read(out_pipe[0], rbuf, sizeof(rbuf));
            if (nr > 0) {
                stdout_data.insert(stdout_data.end(), rbuf, rbuf + nr);
            } else if (nr == 0 || (nr < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                ::close(out_pipe[0]);
                out_open = false;
            }
        }
    }
    if (in_open) ::close(in_pipe[1]);
    if (out_open) ::close(out_pipe[0]);

    int status = 0;
    if (aborted) {
        // Terminate entire child process group quickly so Stop / timeout NEVER hangs GUI!
        ::kill(-pid, SIGTERM);
        bool reaped = false;
        for (int tries = 0; tries < 4; ++tries) {
            if (::waitpid(pid, &status, WNOHANG) == pid) {
                reaped = true;
                break;
            }
            ::usleep(10000);
        }
        if (!reaped) {
            ::kill(-pid, SIGKILL);
            ::waitpid(pid, &status, 0);
        }
        stdout_data.clear();
    } else {
        ::waitpid(pid, &status, 0);
    }

    if (cancellable) {
        pid_t expected = pid;
        g_active_tts_pgid.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
    }
    return !aborted && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#else
    (void)argv; (void)stdin_data; (void)stdin_len; (void)timeout_ms; (void)cancellable; (void)cancel_fn;
    return false;
#endif
}

std::string to_lower_str(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::filesystem::path find_local_tts_script() {
    if (const char* env_p = std::getenv("LUME_LOCAL_TTS_SCRIPT"); env_p && *env_p) {
        std::filesystem::path p(env_p);
        if (std::filesystem::is_regular_file(p)) return p;
    }
    std::vector<std::filesystem::path> candidates;
#if defined(__linux__)
    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && exe.has_parent_path()) {
        auto dir = exe.parent_path();
        candidates.push_back(dir / "lume_local_tts.py");
        candidates.push_back(dir.parent_path() / "lume_local_tts.py");
        candidates.push_back(dir.parent_path() / "python" / "lume_local_tts.py");
        candidates.push_back(dir.parent_path() / "share" / "lume" / "lume_local_tts.py");
    }
#endif
    candidates.push_back(std::filesystem::current_path() / "lume_local_tts.py");
    candidates.push_back(std::filesystem::current_path() / "python" / "lume_local_tts.py");
    candidates.push_back("/usr/share/lume/lume_local_tts.py");
#ifdef LUME_DEFAULT_DATA_DIR
    candidates.push_back(std::filesystem::path(LUME_DEFAULT_DATA_DIR) / "python" / "lume_local_tts.py");
#endif
    for (const auto& cand : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec)) return cand;
    }
    return {};
}

std::string find_local_tts_python() {
    std::vector<std::string> candidates;
    if (const char* env_py = std::getenv("LUME_TTS_PYTHON"); env_py && *env_py) {
        candidates.emplace_back(env_py);
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        candidates.push_back(std::string(home) + "/.local/share/lume/venv/bin/python");
        candidates.push_back(std::string(home) + "/security-tools/bin/python3");
    }
    candidates.emplace_back("python3");
    for (const auto& cand : candidates) {
        if (cand == "python3") return cand;
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec)) return cand;
    }
    return "python3";
}

std::atomic<int64_t> g_last_warm_spawn_sec{0};

bool is_fast_warm_local_voice(std::string_view voice_id) noexcept {
    auto starts = [voice_id](std::string_view pref) {
        if (voice_id.size() < pref.size()) return false;
        for (size_t i = 0; i < pref.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(voice_id[i])) != pref[i]) return false;
        }
        return true;
    };
    return starts("kokoro:") || starts("pocket:");
}

void maybe_spawn_warm_local_tts_daemon(const std::filesystem::path& script, const std::string& py) noexcept {
#if defined(__linux__) || defined(__APPLE__)
    const int64_t now_s = static_cast<int64_t>(std::time(nullptr));
    int64_t prev = g_last_warm_spawn_sec.load(std::memory_order_acquire);
    if (now_s - prev < 15) return;
    if (!g_last_warm_spawn_sec.compare_exchange_strong(prev, now_s, std::memory_order_acq_rel)) return;

    pid_t pid = ::fork();
    if (pid == 0) {
        ::setsid();
        pid_t grand = ::fork();
        if (grand == 0) {
            int dn = ::open("/dev/null", O_RDWR);
            if (dn >= 0) {
                ::dup2(dn, STDIN_FILENO);
                ::dup2(dn, STDOUT_FILENO);
                ::dup2(dn, STDERR_FILENO);
                if (dn > 2) ::close(dn);
            }
            long max_fd = ::sysconf(_SC_OPEN_MAX);
            if (max_fd < 0 || max_fd > 4096) max_fd = 4096;
            for (int fd = 3; fd < static_cast<int>(max_fd); ++fd) {
                ::close(fd);
            }
            std::string script_s = script.string();
            char* args[] = {
                const_cast<char*>(py.c_str()),
                const_cast<char*>(script_s.c_str()),
                const_cast<char*>("serve"),
                const_cast<char*>("--host"),
                const_cast<char*>("127.0.0.1"),
                const_cast<char*>("--port"),
                const_cast<char*>("8779"),
                const_cast<char*>("--idle-timeout"),
                const_cast<char*>("600"),
                nullptr,
            };
            ::execvp(args[0], args);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int st = 0;
        ::waitpid(pid, &st, 0);
    }
#else
    (void)script; (void)py;
#endif
}

bool synthesize_via_open_weight_local(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    StereoBuffer& out,
    const std::function<bool()>& cancel_fn = {}) {
    out.samples.clear();
    const bool fast_warm = is_fast_warm_local_voice(voice_id);
    const uint64_t start_epoch = g_tts_cancel_epoch.load(std::memory_order_acquire);
    if (cancel_fn && cancel_fn()) {
        return false;
    }

    // Fast path 1: Warm loopback local TTS server (127.0.0.1:8779) for Kokoro (~100 ms) and Pocket TTS (~400 ms).
    // Heavy models (qwen3, orpheus, chatterbox) always run in an isolated cancellable process group
    // so Stop/Cancel kills them in <150 ms and process exit returns 100% of RAM immediately.
    if (fast_warm) {
        JsonValue::Object payload;
        payload["voice"] = JsonValue(voice_id);
        payload["text"] = JsonValue(text);
        payload["rate"] = JsonValue(static_cast<double>(rate_pct));
        payload["pitch"] = JsonValue(static_cast<double>(pitch_hz));
        payload["volume"] = JsonValue(static_cast<double>(volume_pct));
        std::vector<uint8_t> warm_wav;
        if (http_loopback_request_port(8779, "POST", "/synthesize", JsonValue(std::move(payload)).dump(-1), warm_wav, 25000, cancel_fn) &&
            warm_wav.size() >= 44) {
            StereoBuffer decoded;
            if (decode_wav_bytes(warm_wav.data(), warm_wav.size(), decoded)) {
                out = resample_stereo_linear(decoded, kStudioSampleRate);
                return !out.empty();
            }
        }
        if (g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch ||
            (cancel_fn && cancel_fn())) {
            return false;
        }
    }

    auto script = find_local_tts_script();
    if (script.empty()) return false;
    std::string py = find_local_tts_python();
    if (fast_warm) {
        maybe_spawn_warm_local_tts_daemon(script, py);
    }

    std::vector<uint8_t> wav_bytes;
    std::vector<std::string> argv{
        py,
        script.string(),
        "speak",
        "--voice", std::string(voice_id),
        "--text", std::string(text),
        "--rate", std::to_string(rate_pct),
        "--pitch", std::to_string(pitch_hz),
        "--volume", std::to_string(volume_pct),
        "--stdout-wav",
    };
    const int timeout_ms = fast_warm ? 30000 : 45000;
    if (!run_process_pipe(argv, nullptr, 0, wav_bytes, timeout_ms, true, cancel_fn) || wav_bytes.size() < 44) {
        return false;
    }
    StereoBuffer decoded;
    if (!decode_wav_bytes(wav_bytes.data(), wav_bytes.size(), decoded)) {
        return false;
    }
    out = resample_stereo_linear(decoded, kStudioSampleRate);
    return !out.empty();
}

StereoBuffer decode_audio_to_stereo_44k_cancellable(
    const std::vector<uint8_t>& audio_bytes,
    bool cancellable,
    const std::function<bool()>& cancel_fn) {
    StereoBuffer buf;
    if (audio_bytes.empty() || (cancel_fn && cancel_fn())) return buf;

    if (audio_bytes.size() >= 12 && std::memcmp(audio_bytes.data(), "RIFF", 4) == 0) {
        if (decode_wav_bytes(audio_bytes.data(), audio_bytes.size(), buf)) {
            return resample_stereo_linear(buf, kStudioSampleRate);
        }
    }

    std::vector<uint8_t> raw_f32;
    if (run_process_pipe(
            {"ffmpeg", "-hide_banner", "-loglevel", "error", "-i", "pipe:0",
             "-ac", "2", "-ar", "44100", "-f", "f32le", "pipe:1"},
            audio_bytes.data(),
            audio_bytes.size(),
            raw_f32,
            25000,
            cancellable,
            cancel_fn) &&
        raw_f32.size() >= sizeof(float) * 2) {
        size_t count = raw_f32.size() / sizeof(float);
        count &= ~static_cast<size_t>(1);
        buf.sample_rate = kStudioSampleRate;
        buf.samples.resize(count);
        std::memcpy(buf.samples.data(), raw_f32.data(), count * sizeof(float));
        return buf;
    }
    return buf;
}

}  // namespace

void cancel_active_tts() noexcept {
    g_tts_cancel_epoch.fetch_add(1, std::memory_order_acq_rel);
#if defined(__linux__) || defined(__APPLE__)
    pid_t pgid = g_active_tts_pgid.load(std::memory_order_acquire);
    if (pgid > 0) {
        ::kill(-pgid, SIGTERM);
    }
#endif
}

uint64_t current_tts_cancel_epoch() noexcept {
    return g_tts_cancel_epoch.load(std::memory_order_acquire);
}

bool is_tts_cancelled(uint64_t start_epoch) noexcept {
    return g_tts_cancel_epoch.load(std::memory_order_acquire) != start_epoch;
}

bool is_open_weight_local_voice(std::string_view voice_id) noexcept {
    auto starts = [voice_id](std::string_view pref) {
        if (voice_id.size() < pref.size()) return false;
        for (size_t i = 0; i < pref.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(voice_id[i])) != pref[i]) return false;
        }
        return true;
    };
    return starts("kokoro:") || starts("pocket:") || starts("chatterbox:") ||
           starts("qwen3:") || starts("orpheus:");
}

int run_local_model_hub_command(const std::vector<std::string>& args) {
    auto script = find_local_tts_script();
    if (script.empty()) {
        std::fprintf(stderr, "lume: lume_local_tts.py was not found.\n");
        return 1;
    }
#if defined(__linux__) || defined(__APPLE__)
    std::string py = find_local_tts_python();
    std::vector<std::string> full_argv;
    full_argv.push_back(py);
    full_argv.push_back(script.string());
    full_argv.insert(full_argv.end(), args.begin(), args.end());

    pid_t pid = ::fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        std::vector<char*> c_args;
        c_args.reserve(full_argv.size() + 1);
        for (const auto& s : full_argv) c_args.push_back(const_cast<char*>(s.c_str()));
        c_args.push_back(nullptr);
        ::execvp(c_args[0], c_args.data());
        _exit(127);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#else
    (void)args;
    return 1;
#endif
}

std::string generate_sec_ms_gec_v2(double unix_timestamp_sec) {
    double ticks = unix_timestamp_sec + kWinEpoch;
    ticks -= std::fmod(ticks, 300.0);
    ticks *= 1e7;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%.0f%s", ticks, kTrustedToken);
    std::string_view sv(buf);

    auto sha = gec_sha256_digest(sv);
    auto [cs0, cs1] = gec_cs64_digest(sv, sha);
    uint8_t cs_bytes[8] = {
        static_cast<uint8_t>(cs0 & 0xFFU),
        static_cast<uint8_t>((cs0 >> 8U) & 0xFFU),
        static_cast<uint8_t>((cs0 >> 16U) & 0xFFU),
        static_cast<uint8_t>((cs0 >> 24U) & 0xFFU),
        static_cast<uint8_t>(cs1 & 0xFFU),
        static_cast<uint8_t>((cs1 >> 8U) & 0xFFU),
        static_cast<uint8_t>((cs1 >> 16U) & 0xFFU),
        static_cast<uint8_t>((cs1 >> 24U) & 0xFFU),
    };
    return hex_upper(cs_bytes, 8) + "-" + hex_upper(sha.data(), sha.size());
}

std::vector<VoiceInfo> list_available_voices() {
    std::vector<VoiceInfo> out;
    std::vector<std::string> seen_ids;
    auto push_unique = [&](VoiceInfo vi) {
        if (std::find(seen_ids.begin(), seen_ids.end(), vi.short_name) != seen_ids.end()) return;
        seen_ids.push_back(vi.short_name);
        out.push_back(std::move(vi));
    };

    // Optional machine-local exclusive voices from ~/.config/lume/local_voices.json (stays local only)
    {
        std::error_code lec;
        auto local_manifest = get_user_config_dir() / "local_voices.json";
        if (std::filesystem::is_regular_file(local_manifest, lec)) {
            try {
                std::ifstream ifs(local_manifest, std::ios::binary);
                std::ostringstream oss;
                oss << ifs.rdbuf();
                JsonValue doc = JsonValue::parse(oss.str());
                for (const auto& item : doc.get("voices").as_array()) {
                    std::string vid = item.get("id").as_string("");
                    if (vid.empty()) continue;
                    std::string dn = item.get("display_name").as_string(vid);
                    std::string gen = item.get("gender").as_string("Female");
                    std::string loc = item.get("locale").as_string("en-US");
                    push_unique({vid, dn, gen, loc, true});
                }
            } catch (...) {
            }
        }
    }

    // Core Zoe 3D & offline native voices
    push_unique({"ZoeNatasha-3D", "Zoe x Natasha (Native 3D Fusion)", "Female", "en-AU", true});
    push_unique({"ZoeNative-3D", "Zoe Native (C++20 44.1kHz 3D)", "Female", "en-US", true});
    push_unique({"ZoeNative-Mono", "Zoe Native (C++20 Dry Mono)", "Female", "en-US", true});
    push_unique({"KokoroLocal-3D", "Kokoro Local Studio (:8766 3D)", "Female", "en-US", true});

    // All 78 open-weight local voices across Kokoro-82M (5 blends + 31 presets),
    // Kyutai Pocket TTS v4 (21), Chatterbox Turbo ONNX (4), Qwen3-TTS 0.6B (9), and Orpheus 3B GGUF (8)
    const std::vector<VoiceInfo> kAllOpenWeight{
        // Kokoro-82M Signature Blends (Apache 2.0)
        {"kokoro:lume_velvet", "Lume Velvet (Kokoro Blend)", "Female", "en-US", true},
        {"kokoro:lume_midnight", "Lume Midnight (Kokoro Blend)", "Female", "en-US", true},
        {"kokoro:lume_hearth", "Lume Hearth (Kokoro Blend)", "Female", "en-US", true},
        {"kokoro:lume_starlight", "Lume Starlight (Kokoro Blend)", "Female", "en-US", true},
        {"kokoro:lume_baritone", "Lume Baritone (Kokoro Blend)", "Male", "en-GB", true},
        // Kokoro-82M US & UK Presets + v1.1 English extras (Apache 2.0)
        {"kokoro:af_heart", "Heart (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_bella", "Bella (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_nicole", "Nicole (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_sarah", "Sarah (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_sky", "Sky (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_aoede", "Aoede (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_kore", "Kore (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_nova", "Nova (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_river", "River (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_alloy", "Alloy (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_jessica", "Jessica (Kokoro US)", "Female", "en-US", true},
        {"kokoro:af_maple", "Maple (Kokoro v1.1 US)", "Female", "en-US", true},
        {"kokoro:af_sol", "Sol (Kokoro v1.1 US)", "Female", "en-US", true},
        {"kokoro:bf_emma", "Emma (Kokoro UK)", "Female", "en-GB", true},
        {"kokoro:bf_lily", "Lily (Kokoro UK)", "Female", "en-GB", true},
        {"kokoro:bf_alice", "Alice (Kokoro UK)", "Female", "en-GB", true},
        {"kokoro:bf_isabella", "Isabella (Kokoro UK)", "Female", "en-GB", true},
        {"kokoro:bf_vale", "Vale (Kokoro v1.1 UK)", "Female", "en-GB", true},
        {"kokoro:am_michael", "Michael (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_adam", "Adam (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_echo", "Echo (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_eric", "Eric (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_fenrir", "Fenrir (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_liam", "Liam (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_onyx", "Onyx (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_puck", "Puck (Kokoro US)", "Male", "en-US", true},
        {"kokoro:am_santa", "Santa (Kokoro US)", "Male", "en-US", true},
        {"kokoro:bm_george", "George (Kokoro UK)", "Male", "en-GB", true},
        {"kokoro:bm_daniel", "Daniel (Kokoro UK)", "Male", "en-GB", true},
        {"kokoro:bm_fable", "Fable (Kokoro UK)", "Male", "en-GB", true},
        {"kokoro:bm_lewis", "Lewis (Kokoro UK)", "Male", "en-GB", true},
        // Kyutai Pocket TTS v4 (21 CPU-streaming presets)
        {"pocket:alba", "Alba (Pocket TTS)", "Female", "en-US", true},
        {"pocket:cosette", "Cosette (Pocket TTS)", "Female", "en-US", true},
        {"pocket:eponine", "Eponine (Pocket TTS)", "Female", "en-US", true},
        {"pocket:fantine", "Fantine (Pocket TTS)", "Female", "en-US", true},
        {"pocket:azelma", "Azelma (Pocket TTS)", "Female", "en-US", true},
        {"pocket:anna", "Anna (Pocket TTS)", "Female", "en-US", true},
        {"pocket:eve", "Eve (Pocket TTS)", "Female", "en-US", true},
        {"pocket:jane", "Jane (Pocket TTS)", "Female", "en-US", true},
        {"pocket:mary", "Mary (Pocket TTS)", "Female", "en-US", true},
        {"pocket:vera", "Vera (Pocket TTS)", "Female", "en-US", true},
        {"pocket:caro_davy", "Caro Davy (Pocket TTS)", "Female", "en-US", true},
        {"pocket:marius", "Marius (Pocket TTS)", "Male", "en-US", true},
        {"pocket:javert", "Javert (Pocket TTS)", "Male", "en-US", true},
        {"pocket:jean", "Jean (Pocket TTS)", "Male", "en-US", true},
        {"pocket:george", "George (Pocket TTS)", "Male", "en-GB", true},
        {"pocket:charles", "Charles (Pocket TTS)", "Male", "en-GB", true},
        {"pocket:michael", "Michael (Pocket TTS)", "Male", "en-US", true},
        {"pocket:paul", "Paul (Pocket TTS)", "Male", "en-US", true},
        {"pocket:bill_boerst", "Bill Boerst (Pocket TTS)", "Male", "en-US", true},
        {"pocket:peter_yearsley", "Peter Yearsley (Pocket TTS)", "Male", "en-GB", true},
        {"pocket:stuart_bell", "Stuart Bell (Pocket TTS)", "Male", "en-GB", true},
        // Chatterbox Turbo ONNX (MIT, verified CC0 reference voices)
        {"chatterbox:clara", "Clara (Chatterbox Turbo)", "Female", "en-US", true},
        {"chatterbox:elena", "Elena (Chatterbox Turbo)", "Female", "en-US", true},
        {"chatterbox:marcus", "Marcus (Chatterbox Turbo)", "Male", "en-US", true},
        {"chatterbox:julian", "Julian (Chatterbox Turbo)", "Male", "en-US", true},
        // Qwen3-TTS 0.6B CustomVoice (Apache 2.0)
        {"qwen3:serena", "Serena (Qwen3-TTS)", "Female", "en-US", true},
        {"qwen3:vivian", "Vivian (Qwen3-TTS)", "Female", "en-US", true},
        {"qwen3:ono_anna", "Ono Anna (Qwen3-TTS)", "Female", "ja-JP", true},
        {"qwen3:sohee", "Sohee (Qwen3-TTS)", "Female", "ko-KR", true},
        {"qwen3:ryan", "Ryan (Qwen3-TTS)", "Male", "en-US", true},
        {"qwen3:aiden", "Aiden (Qwen3-TTS)", "Male", "en-US", true},
        {"qwen3:eric", "Eric (Qwen3-TTS)", "Male", "en-US", true},
        {"qwen3:dylan", "Dylan (Qwen3-TTS)", "Male", "en-US", true},
        {"qwen3:uncle_fu", "Uncle Fu (Qwen3-TTS)", "Male", "zh-CN", true},
        // Orpheus 3B Q4_K_M GGUF + SNAC ONNX (Apache 2.0)
        {"orpheus:tara", "Tara (Orpheus 3B)", "Female", "en-US", true},
        {"orpheus:leah", "Leah (Orpheus 3B)", "Female", "en-US", true},
        {"orpheus:jess", "Jess (Orpheus 3B)", "Female", "en-US", true},
        {"orpheus:mia", "Mia (Orpheus 3B)", "Female", "en-US", true},
        {"orpheus:zoe", "Zoe (Orpheus 3B)", "Female", "en-US", true},
        {"orpheus:leo", "Leo (Orpheus 3B)", "Male", "en-US", true},
        {"orpheus:dan", "Dan (Orpheus 3B)", "Male", "en-US", true},
        {"orpheus:zac", "Zac (Orpheus 3B)", "Male", "en-US", true},
    };
    for (const auto& ov : kAllOpenWeight) {
        push_unique(ov);
    }

    // Calibrated cloud neural female voices
    ProfileStore store;
    for (const auto& [vid, prof] : store.list_female_profiles()) {
        if (is_open_weight_local_voice(vid)) continue;
        std::string loc = "en-US";
        auto d1 = vid.find('-');
        if (d1 != std::string::npos) {
            auto d2 = vid.find('-', d1 + 1);
            if (d2 != std::string::npos) loc = vid.substr(0, d2);
        }
        std::string friendly = prof.display_name.empty() ? vid : prof.display_name;
        push_unique(VoiceInfo{vid, friendly, "Female", loc, false});
    }
    const std::array<std::pair<const char*, const char*>, 10> kMales{{
        {"en-US-BrianMultilingualNeural", "Brian (ML)"},
        {"en-US-BrianNeural", "Brian"},
        {"en-US-ChristopherNeural", "Christopher"},
        {"en-US-EricNeural", "Eric"},
        {"en-US-GuyNeural", "Guy"},
        {"en-US-SteffanNeural", "Steffan"},
        {"en-GB-RyanNeural", "Ryan"},
        {"en-GB-OliverNeural", "Oliver"},
        {"en-AU-WilliamNeural", "William"},
        {"en-IE-ConnorNeural", "Connor"},
    }};
    for (const auto& [vid, label] : kMales) {
        std::string s(vid);
        push_unique(VoiceInfo{s, label, "Male", s.substr(0, 5), false});
    }
    return out;
}

std::optional<ResolvedVoice> resolve_voice_name(
    std::string_view name,
    const ProfileStore& store,
    const std::vector<VoiceInfo>* cached_voices) {
    if (auto custom = store.get_custom_profile(name)) {
        return ResolvedVoice{custom->voice_id, custom};
    }
    auto shortcuts = store.get_voice_shortcuts();
    std::string low = to_lower_str(name);
    if (low == "kokoro") {
        return ResolvedVoice{"kokoro:lume_velvet", std::nullopt};
    }
    if (low == "pocket") {
        return ResolvedVoice{"pocket:alba", std::nullopt};
    }
    if (low == "qwen3") {
        return ResolvedVoice{"qwen3:serena", std::nullopt};
    }
    if (low == "orpheus") {
        return ResolvedVoice{"orpheus:tara", std::nullopt};
    }
    auto it = shortcuts.find(low);
    if (it != shortcuts.end()) {
        return ResolvedVoice{it->second, std::nullopt};
    }
    if (name == "ZoeNatasha-3D" || name == "ZoeNative-3D" ||
        name == "ZoeNative-Mono" || name == "KokoroLocal-3D" ||
        is_open_weight_local_voice(name) ||
        name.find("Neural") != std::string_view::npos) {
        return ResolvedVoice{std::string(name), std::nullopt};
    }

    std::vector<VoiceInfo> local_list;
    const auto& voices = cached_voices ? *cached_voices : (local_list = list_available_voices());
    for (const auto& v : voices) {
        if (to_lower_str(v.short_name).rfind(low, 0) == 0) {
            return ResolvedVoice{v.short_name, std::nullopt};
        }
    }
    return std::nullopt;
}

StereoBuffer decode_audio_to_stereo_44k(const std::vector<uint8_t>& audio_bytes) {
    return decode_audio_to_stereo_44k_cancellable(audio_bytes, false, {});
}

StereoBuffer synthesize_chunk_stereo(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct) {
    const uint64_t start_epoch = current_tts_cancel_epoch();
    return synthesize_chunk_stereo(
        text, voice_id, rate_pct, pitch_hz, volume_pct,
        [start_epoch]() { return is_tts_cancelled(start_epoch); });
}

StereoBuffer synthesize_chunk_stereo(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    const std::function<bool()>& should_cancel) {
    const uint64_t epoch_before = current_tts_cancel_epoch();
    auto cancelled = [epoch_before, &should_cancel]() -> bool {
        return is_tts_cancelled(epoch_before) || (should_cancel && should_cancel());
    };
    if (cancelled()) {
        return {};
    }

    if (voice_id == "ZoeNative-3D" || voice_id == "ZoeNative-Mono") {
        return synthesize_zoe_native_speech(
            text,
            static_cast<float>(pitch_hz),
            static_cast<float>(rate_pct),
            static_cast<float>(volume_pct),
            voice_id == "ZoeNative-3D",
            cancelled);
    }

    if (is_open_weight_local_voice(voice_id)) {
        StereoBuffer local_ow;
        if (synthesize_via_open_weight_local(text, voice_id, rate_pct, pitch_hz, volume_pct, local_ow, cancelled)) {
            return local_ow;
        }
        // If user clicked Stop / switched voice, return immediately instead of falling through to network/fallback!
        if (cancelled()) {
            return {};
        }
        // If heavy CPU model failed/timed out (e.g. low RAM), fall back cleanly to fast local Kokoro Velvet!
        if (voice_id.rfind("kokoro:", 0) != 0) {
            if (synthesize_via_open_weight_local(text, "kokoro:lume_velvet", rate_pct, pitch_hz, volume_pct, local_ow, cancelled)) {
                return local_ow;
            }
            if (cancelled()) {
                return {};
            }
        }
    }

    if (voice_id == "KokoroLocal-3D") {
        StereoBuffer kokoro;
        if (synthesize_via_kokoro_8766(text, kokoro, cancelled)) {
            return kokoro;
        }
        if (cancelled()) return {};
        if (synthesize_via_open_weight_local(text, "kokoro:lume_velvet", rate_pct, pitch_hz, volume_pct, kokoro, cancelled)) {
            return kokoro;
        }
        if (cancelled()) return {};
    }

    const bool is_zoe_fusion = (voice_id == "ZoeNatasha-3D");
    const std::string target_neural = is_zoe_fusion ? "en-AU-NatashaNeural" : std::string(voice_id);

    std::vector<uint8_t> mp3;
    if (synthesize_edge_mp3(text, target_neural, rate_pct, pitch_hz, is_zoe_fusion ? 0 : volume_pct, mp3, cancelled)) {
        if (cancelled()) return {};
        StereoBuffer decoded = decode_audio_to_stereo_44k_cancellable(mp3, true, cancelled);
        if (!decoded.empty()) {
            if (is_zoe_fusion) {
                std::vector<float> mono(decoded.frames());
                for (size_t i = 0; i < mono.size(); ++i) {
                    mono[i] = 0.5f * (decoded.samples[2 * i] + decoded.samples[2 * i + 1]);
                }
                return fuse_with_zoe_native_3d_dsp(mono, kStudioSampleRate, static_cast<float>(volume_pct), cancelled);
            }
            return decoded;
        }
    }
    if (cancelled()) return {};

    // Automatic offline failover tier 1: Local Kokoro :8766 loopback studio or local Kokoro ONNX
    StereoBuffer kokoro_fallback;
    if (synthesize_via_kokoro_8766(text, kokoro_fallback, cancelled)) {
        return kokoro_fallback;
    }
    if (cancelled()) return {};
    if (synthesize_via_open_weight_local(text, "kokoro:lume_velvet", rate_pct, pitch_hz, volume_pct, kokoro_fallback, cancelled)) {
        return kokoro_fallback;
    }
    if (cancelled()) return {};

    // Automatic offline failover tier 2: Pure C++20 44.1 kHz Rosenberg-Klatt + Woodworth 3D Binaural
    return synthesize_zoe_native_speech(
        text,
        static_cast<float>(pitch_hz),
        static_cast<float>(rate_pct),
        static_cast<float>(volume_pct),
        true,
        cancelled);
}

void save_synthesized_audio(
    std::string_view text,
    std::string_view voice_id,
    int rate_pct,
    int pitch_hz,
    int volume_pct,
    bool apply_fx,
    const EqGains& eq,
    std::string_view effect_key,
    const std::filesystem::path& output_path) {
    if (output_path.has_parent_path()) {
        std::filesystem::create_directories(output_path.parent_path());
    }

    auto chunks = split_speech_chunks(text, 160, 360);
    StereoBuffer master;
    master.sample_rate = kStudioSampleRate;

    RealtimeStudioDsp dsp(kStudioSampleRate);
    dsp.set_enabled(apply_fx);
    dsp.set_eq(eq);
    dsp.set_effect(effect_key);
    dsp.set_volume_pct(0);
    dsp.reset();

    for (const auto& ch : chunks) {
        StereoBuffer seg = synthesize_chunk_stereo(ch.text, voice_id, rate_pct, pitch_hz, volume_pct);
        if (seg.empty()) continue;
        if (apply_fx) {
            dsp.process_interleaved_stereo(seg.samples.data(), seg.frames());
        }
        master.samples.insert(master.samples.end(), seg.samples.begin(), seg.samples.end());
    }

    std::vector<uint8_t> wav_bytes = encode_wav_pcm16(master);
    std::string ext = to_lower_str(output_path.extension().string());
    if (ext == ".mp3") {
        std::vector<uint8_t> mp3_bytes;
        if (run_process_pipe(
                {"ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", "pipe:0",
                 "-c:a", "libmp3lame", "-q:a", "2", "-f", "mp3", "pipe:1"},
                wav_bytes.data(),
                wav_bytes.size(),
                mp3_bytes) &&
            !mp3_bytes.empty()) {
            std::ofstream ofs(output_path, std::ios::binary | std::ios::trunc);
            ofs.write(reinterpret_cast<const char*>(mp3_bytes.data()), static_cast<std::streamsize>(mp3_bytes.size()));
            return;
        }
    }

    std::ofstream ofs(output_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        throw std::runtime_error("Cannot open output audio file: " + output_path.string());
    }
    ofs.write(reinterpret_cast<const char*>(wav_bytes.data()), static_cast<std::streamsize>(wav_bytes.size()));
}

}  // namespace lume
