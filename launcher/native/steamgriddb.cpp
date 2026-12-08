#include "steamgriddb.hpp"

#include "platform.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace mhf::launcher::steamgriddb {

namespace fs = std::filesystem;

namespace {

#ifndef MHF_VERSION_STRING
#define MHF_VERSION_STRING "dev"
#endif

constexpr const char *kDefaultApiBase = "https://www.steamgriddb.com/api/v2";
constexpr const char *kStatusMarker = "MHF_HTTP_STATUS:";
constexpr int kMaxImageSide = 8192;
constexpr int kReencodeMaxSide = 1920;
constexpr std::size_t kMaxCandidatesToTry = 3;

std::string normalize_lang(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c : raw) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (out == "jp") return "ja";
    return out;
}

int language_rank(const std::string &candidate_lang, const std::string &preferred_lang) {
    if (preferred_lang.empty()) return 0;
    if (candidate_lang == preferred_lang) return 2;
    if (candidate_lang.empty() || candidate_lang == "all") return 1;
    return 0;
}

std::atomic<std::uint64_t> g_temp_seq{0};

std::string env_string(const char *name) {
#if defined(_WIN32)
    char *buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || buf == nullptr) return {};
    std::string out(buf);
    std::free(buf);
    return out;
#else
    const char *v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
#endif
}

std::uint64_t current_pid() {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

std::optional<fs::path> find_curl() {
    std::error_code ec;
#if defined(_WIN32)
    const std::string root = env_string("SystemRoot");
    const fs::path candidate = fs::path(root.empty() ? std::string("C:\\Windows") : root) / "System32" / "curl.exe";
    if (fs::is_regular_file(candidate, ec)) return candidate;
#else
    for (const char *dir : {"/usr/bin", "/bin", "/usr/local/bin"}) {
        const fs::path candidate = fs::path(dir) / "curl";
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
#endif
    return std::nullopt;
}

struct ScopedTempFile {
    fs::path path;
    ~ScopedTempFile() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove(path, ec);
        }
    }
};

fs::path unique_temp_path(const fs::path &work_dir, const char *prefix, const char *ext) {
    const std::uint64_t seq = ++g_temp_seq;
    return work_dir / (std::string(prefix) + "-" + std::to_string(current_pid()) + "-" + std::to_string(seq) + ext);
}

bool write_private_file(const fs::path &path, const std::string &content) {
#if defined(_WIN32)
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    return static_cast<bool>(out);
#else
    const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return false;
    std::size_t written = 0;
    while (written < content.size()) {
        const ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n <= 0) {
            ::close(fd);
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    return ::close(fd) == 0;
#endif
}

std::optional<std::vector<std::uint8_t>> read_file_bytes(const fs::path &path, std::size_t max_bytes) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size == 0 || size > max_bytes) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) return std::nullopt;
    return bytes;
}

std::string read_file_text(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool is_png_magic(const std::vector<std::uint8_t> &raw) {
    static constexpr std::uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return raw.size() >= sizeof(kPngMagic) && std::memcmp(raw.data(), kPngMagic, sizeof(kPngMagic)) == 0;
}

bool is_jpeg_magic(const std::vector<std::uint8_t> &raw) {
    return raw.size() >= 3 && raw[0] == 0xFF && raw[1] == 0xD8 && raw[2] == 0xFF;
}

bool valid_candidate_url(const std::string &url, bool allow_file_urls) {
    if (url.empty() || url.size() > 2048) return false;
    const bool is_https = url.rfind("https://", 0) == 0;
    const bool is_file = allow_file_urls && url.rfind("file://", 0) == 0;
    if (!is_https && !is_file) return false;
    return std::all_of(url.begin(), url.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x21 && u <= 0x7E && c != '"' && c != '\\';
    });
}

std::vector<std::uint8_t> resize_rgb_bilinear(const std::vector<std::uint8_t> &src, int src_w, int src_h, int dst_w,
                                              int dst_h) {
    std::vector<std::uint8_t> dst(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 3u);
    const double scale_x = dst_w > 1 ? static_cast<double>(src_w - 1) / static_cast<double>(dst_w - 1) : 0.0;
    const double scale_y = dst_h > 1 ? static_cast<double>(src_h - 1) / static_cast<double>(dst_h - 1) : 0.0;
    for (int y = 0; y < dst_h; ++y) {
        const double sy = y * scale_y;
        const int y0 = std::clamp(static_cast<int>(sy), 0, src_h - 1);
        const int y1 = std::min(y0 + 1, src_h - 1);
        const double fy = sy - y0;
        for (int x = 0; x < dst_w; ++x) {
            const double sx = x * scale_x;
            const int x0 = std::clamp(static_cast<int>(sx), 0, src_w - 1);
            const int x1 = std::min(x0 + 1, src_w - 1);
            const double fx = sx - x0;
            const std::size_t i00 = (static_cast<std::size_t>(y0) * static_cast<std::size_t>(src_w) + static_cast<std::size_t>(x0)) * 3u;
            const std::size_t i10 = (static_cast<std::size_t>(y0) * static_cast<std::size_t>(src_w) + static_cast<std::size_t>(x1)) * 3u;
            const std::size_t i01 = (static_cast<std::size_t>(y1) * static_cast<std::size_t>(src_w) + static_cast<std::size_t>(x0)) * 3u;
            const std::size_t i11 = (static_cast<std::size_t>(y1) * static_cast<std::size_t>(src_w) + static_cast<std::size_t>(x1)) * 3u;
            const std::size_t out = (static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) + static_cast<std::size_t>(x)) * 3u;
            for (int c = 0; c < 3; ++c) {
                const double top = src[i00 + c] * (1.0 - fx) + src[i10 + c] * fx;
                const double bot = src[i01 + c] * (1.0 - fx) + src[i11 + c] * fx;
                const double val = top * (1.0 - fy) + bot * fy;
                dst[out + c] = static_cast<std::uint8_t>(std::clamp(std::lround(val), 0L, 255L));
            }
        }
    }
    return dst;
}

void write_jpeg_cb(void *ctx, void *data, int size) {
    if (size <= 0) return;
    auto *out = static_cast<std::vector<std::uint8_t> *>(ctx);
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    out->insert(out->end(), bytes, bytes + size);
}

struct CurlRunResult {
    bool launched = false;
    bool cancelled = false;
    int exit_code = -1;
    std::string log;
    std::string launch_error;
};

CurlRunResult run_curl(const fs::path &curl_exe, const std::vector<std::string> &args, const fs::path &work_dir,
                       const std::atomic<bool> *cancel) {
    CurlRunResult res;
    if (cancel != nullptr && cancel->load()) {
        res.cancelled = true;
        return res;
    }
    ScopedTempFile log_file{unique_temp_path(work_dir, "sgdb-curl", ".log")};
    auto proc = platform::Process::start(curl_exe, args, work_dir, log_file.path, res.launch_error);
    if (!proc) return res;
    res.launched = true;
    std::optional<int> code;
    while (!(code = proc->poll())) {
        if (cancel != nullptr && cancel->load()) {
            proc->terminate();
            res.cancelled = true;
            return res;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    res.exit_code = *code;
    res.log = read_file_text(log_file.path);
    return res;
}

struct ApiQueryResult {
    std::optional<Json> body;
    ErrorCode error_code = ErrorCode::None;
    std::string error;
};

ApiQueryResult query_api_json(const fs::path &curl_exe, const std::string &url, const std::string &sanitized_key,
                              bool allow_file_proto, bool is_file_url, const fs::path &work_dir,
                              const std::atomic<bool> *cancel) {
    ApiQueryResult out;
    if (cancel != nullptr && cancel->load()) {
        out.error_code = ErrorCode::NetworkError;
        out.error = "Artwork download cancelled.";
        return out;
    }
    ScopedTempFile cfg_file{unique_temp_path(work_dir, "sgdb-cfg", ".cfg")};
    ScopedTempFile body_file{unique_temp_path(work_dir, "sgdb-body", ".json")};

    const std::string cfg_content = "header = \"Authorization: Bearer " + sanitized_key + "\"\n";
    if (!write_private_file(cfg_file.path, cfg_content)) {
        out.error_code = ErrorCode::NetworkError;
        out.error = "Could not create temporary request configuration.";
        return out;
    }

    const std::vector<std::string> args =
        build_api_curl_args(url, platform::to_utf8(body_file.path), platform::to_utf8(cfg_file.path), allow_file_proto);

    const CurlRunResult run = run_curl(curl_exe, args, work_dir, cancel);
    if (run.cancelled) {
        out.error_code = ErrorCode::NetworkError;
        out.error = "Artwork download cancelled.";
        return out;
    }
    if (!run.launched) {
        out.error_code = ErrorCode::NetworkError;
        out.error = "Could not start curl to contact SteamGridDB.";
        return out;
    }

    const std::optional<int> status = parse_http_status(run.log);
    if (!is_file_url) {
        if (status && (*status == 401 || *status == 403)) {
            out.error_code = ErrorCode::Unauthorized;
            out.error = "SteamGridDB rejected your API key. Check it in Settings.";
            return out;
        }
        if (status && *status == 429) {
            out.error_code = ErrorCode::RateLimited;
            out.error = "SteamGridDB rate limit reached. Try again in a moment.";
            return out;
        }
        if (status && *status == 404) {
            out.error_code = ErrorCode::NotFound;
            out.error = "No SteamGridDB entry was found for this game.";
            return out;
        }
        if (run.exit_code != 0 || !status || *status < 200 || *status >= 300) {
            out.error_code = ErrorCode::NetworkError;
            out.error = "Could not reach SteamGridDB. Check your connection and try again.";
            return out;
        }
    } else if (run.exit_code != 0) {
        out.error_code = ErrorCode::NetworkError;
        out.error = "Could not read SteamGridDB response.";
        return out;
    }

    const std::string text = read_file_text(body_file.path);
    auto parsed = Json::parse(text);
    if (!parsed || !parsed->is_object()) {
        out.error_code = ErrorCode::NetworkError;
        out.error = "SteamGridDB returned an unexpected response.";
        return out;
    }
    out.body = std::move(*parsed);
    return out;
}

std::optional<std::vector<std::uint8_t>> download_image(const fs::path &curl_exe, const std::string &url,
                                                        bool allow_file_proto, const fs::path &work_dir,
                                                        const std::atomic<bool> *cancel) {
    if (cancel != nullptr && cancel->load()) return std::nullopt;
    ScopedTempFile img_file{unique_temp_path(work_dir, "sgdb-img", ".bin")};
    const std::vector<std::string> args = build_download_curl_args(url, platform::to_utf8(img_file.path), allow_file_proto);
    const CurlRunResult run = run_curl(curl_exe, args, work_dir, cancel);
    if (run.cancelled || !run.launched || run.exit_code != 0) return std::nullopt;
    return read_file_bytes(img_file.path, kMaxDownloadBytes);
}

std::optional<int> safe_positive_int(const Json &value) {
    if (!value.is_number()) return std::nullopt;
    const double n = value.as_number();
    if (!std::isfinite(n) || n <= 0.0 || n > static_cast<double>(std::numeric_limits<int>::max())) return std::nullopt;
    return static_cast<int>(n);
}

int safe_clamped_int(const Json &value) {
    if (!value.is_number()) return 0;
    const double n = value.as_number();
    if (!std::isfinite(n)) return 0;
    constexpr double kLo = static_cast<double>(std::numeric_limits<int>::min());
    constexpr double kHi = static_cast<double>(std::numeric_limits<int>::max());
    if (n <= kLo) return std::numeric_limits<int>::min();
    if (n >= kHi) return std::numeric_limits<int>::max();
    return static_cast<int>(n);
}

std::uint64_t safe_uint64(const Json &value) {
    if (!value.is_number()) return 0;
    const double n = value.as_number();
    constexpr double kMaxExact = 9007199254740992.0; // 2^53
    if (!std::isfinite(n) || n < 0.0) return 0;
    if (n >= kMaxExact) return static_cast<std::uint64_t>(kMaxExact);
    return static_cast<std::uint64_t>(n);
}

} // namespace

const char *error_code_name(ErrorCode code) {
    switch (code) {
        case ErrorCode::None: return "none";
        case ErrorCode::MissingApiKey: return "missing_api_key";
        case ErrorCode::MissingCurl: return "missing_curl";
        case ErrorCode::Unauthorized: return "unauthorized";
        case ErrorCode::RateLimited: return "rate_limited";
        case ErrorCode::NotFound: return "not_found";
        case ErrorCode::NetworkError: return "network_error";
        case ErrorCode::NoArtwork: return "no_artwork";
        case ErrorCode::InvalidImage: return "invalid_image";
    }
    return "network_error";
}

std::optional<std::string> sanitize_api_key(std::string_view raw) {
    std::size_t begin = 0;
    std::size_t end = raw.size();
    const auto is_trim = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (begin < end && is_trim(raw[begin])) ++begin;
    while (end > begin && is_trim(raw[end - 1])) --end;
    const std::string_view trimmed = raw.substr(begin, end - begin);
    if (trimmed.empty()) return std::string{};
    if (trimmed.size() > 128) return std::nullopt;
    for (const char c : trimmed) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x21 || u > 0x7E || c == '"' || c == '\\') return std::nullopt;
    }
    return std::string(trimmed);
}

std::optional<int> parse_http_status(std::string_view log_text) {
    const std::size_t pos = log_text.rfind(kStatusMarker);
    if (pos == std::string_view::npos) return std::nullopt;
    std::size_t i = pos + std::strlen(kStatusMarker);
    int value = 0;
    int digits = 0;
    while (i < log_text.size() && log_text[i] >= '0' && log_text[i] <= '9' && digits < 3) {
        value = value * 10 + (log_text[i] - '0');
        ++i;
        ++digits;
    }
    if (digits == 0) return std::nullopt;
    if (i < log_text.size() && log_text[i] != '\n' && log_text[i] != '\r' && log_text[i] != ' ' && log_text[i] != '\t') {
        return std::nullopt;
    }
    return value;
}

std::vector<Candidate> rank_candidates(const Json &api_response, Kind kind, bool allow_file_urls,
                                       std::string_view preferred_language) {
    std::vector<Candidate> out;
    if (!api_response.is_object() || !api_response["success"].is_bool() || !api_response["success"].as_bool()) return out;
    const Json &data = api_response["data"];
    if (!data.is_array()) return out;

    struct RankedItem {
        Candidate candidate;
        std::size_t api_index = 0;
    };
    const std::string pref = normalize_lang(preferred_language);
    std::vector<RankedItem> items;
    std::size_t idx = 0;

    for (const Json &item : data.as_array()) {
        const std::size_t current_idx = idx++;
        if (!item.is_object()) continue;
        if (item["nsfw"].is_bool() && item["nsfw"].as_bool()) continue;
        if (item["humor"].is_bool() && item["humor"].as_bool()) continue;
        if (item["epilepsy"].is_bool() && item["epilepsy"].as_bool()) continue;

        const std::string mime = item["mime"].as_string();
        if (mime != "image/jpeg" && mime != "image/png") continue;

        const std::string url = item["url"].as_string();
        if (!valid_candidate_url(url, allow_file_urls)) continue;

        const auto width = safe_positive_int(item["width"]);
        const auto height = safe_positive_int(item["height"]);
        if (!width || !height) continue;
        if (kind == Kind::Cover && *height <= *width) continue;
        if (kind == Kind::Banner && *width <= *height) continue;

        Candidate c;
        c.id = safe_uint64(item["id"]);
        c.upvotes = safe_clamped_int(item["upvotes"]);
        c.downvotes = safe_clamped_int(item["downvotes"]);
        if (item["score"].is_number()) {
            c.score = safe_clamped_int(item["score"]);
        } else {
            const std::int64_t diff = static_cast<std::int64_t>(c.upvotes) - static_cast<std::int64_t>(c.downvotes);
            c.score = static_cast<int>(std::clamp<std::int64_t>(diff, std::numeric_limits<int>::min(),
                                                                std::numeric_limits<int>::max()));
        }
        c.width = *width;
        c.height = *height;
        if (item["language"].is_string()) c.language = normalize_lang(item["language"].as_string());
        c.mime = mime;
        c.url = url;
        items.push_back({std::move(c), current_idx});
    }

    std::sort(items.begin(), items.end(), [&](const RankedItem &a, const RankedItem &b) {
        const int lang_a = language_rank(a.candidate.language, pref);
        const int lang_b = language_rank(b.candidate.language, pref);
        if (lang_a != lang_b) return lang_a > lang_b;
        if (a.candidate.score != b.candidate.score) return a.candidate.score > b.candidate.score;
        if (a.candidate.upvotes != b.candidate.upvotes) return a.candidate.upvotes > b.candidate.upvotes;
        // Preserve SteamGridDB's native popularity order on ties (API v2 commonly returns score=0 / upvotes=0).
        return a.api_index < b.api_index;
    });

    out.reserve(items.size());
    for (auto &it : items) out.push_back(std::move(it.candidate));
    return out;
}

std::optional<std::pair<std::vector<std::uint8_t>, bool>> prepare_image_bytes(
    const std::vector<std::uint8_t> &raw, std::size_t max_bytes) {
    if (raw.empty() || raw.size() > kMaxDownloadBytes) return std::nullopt;
    const bool png = is_png_magic(raw);
    const bool jpeg = !png && is_jpeg_magic(raw);
    if (!png && !jpeg) return std::nullopt;

    int w = 0, h = 0, comp = 0;
    if (stbi_info_from_memory(raw.data(), static_cast<int>(raw.size()), &w, &h, &comp) != 1) return std::nullopt;
    if (w <= 0 || h <= 0 || w > kMaxImageSide || h > kMaxImageSide) return std::nullopt;

    if (raw.size() <= max_bytes) {
        return std::make_pair(raw, png);
    }

    int dec_w = 0, dec_h = 0, dec_comp = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgba(
        stbi_load_from_memory(raw.data(), static_cast<int>(raw.size()), &dec_w, &dec_h, &dec_comp, 4),
        &stbi_image_free);
    if (!rgba || dec_w <= 0 || dec_h <= 0 || dec_w > kMaxImageSide || dec_h > kMaxImageSide) return std::nullopt;

    // Composite alpha over the launcher's dark ground (#0b0c10) before JPEG encoding.
    constexpr int kBgR = 11;
    constexpr int kBgG = 12;
    constexpr int kBgB = 16;
    const std::size_t pixels = static_cast<std::size_t>(dec_w) * static_cast<std::size_t>(dec_h);
    std::vector<std::uint8_t> rgb(pixels * 3u);
    const stbi_uc *src = rgba.get();
    for (std::size_t i = 0; i < pixels; ++i) {
        const int a = src[i * 4u + 3u];
        const int inv = 255 - a;
        rgb[i * 3u + 0u] = static_cast<std::uint8_t>((src[i * 4u + 0u] * a + kBgR * inv + 127) / 255);
        rgb[i * 3u + 1u] = static_cast<std::uint8_t>((src[i * 4u + 1u] * a + kBgG * inv + 127) / 255);
        rgb[i * 3u + 2u] = static_cast<std::uint8_t>((src[i * 4u + 2u] * a + kBgB * inv + 127) / 255);
    }

    int enc_w = dec_w;
    int enc_h = dec_h;
    if (std::max(enc_w, enc_h) > kReencodeMaxSide) {
        const double factor = static_cast<double>(kReencodeMaxSide) / static_cast<double>(std::max(enc_w, enc_h));
        enc_w = std::max(1, static_cast<int>(std::lround(enc_w * factor)));
        enc_h = std::max(1, static_cast<int>(std::lround(enc_h * factor)));
        rgb = resize_rgb_bilinear(rgb, dec_w, dec_h, enc_w, enc_h);
    }

    for (const int quality : {90, 82, 72}) {
        std::vector<std::uint8_t> encoded;
        if (stbi_write_jpg_to_func(write_jpeg_cb, &encoded, enc_w, enc_h, 3, rgb.data(), quality) != 0 &&
            !encoded.empty() && encoded.size() <= max_bytes) {
            return std::make_pair(std::move(encoded), false);
        }
    }
    return std::nullopt;
}

std::vector<std::string> build_api_curl_args(const std::string &url, const std::string &body_path,
                                             const std::string &cfg_path, bool allow_file_proto) {
    const std::string user_agent = std::string("MHForever/") + MHF_VERSION_STRING;
    const std::string proto = allow_file_proto ? "=https,file" : "=https";
    return {
        "-q", // must be first: ignore ~/.curlrc and _curlrc so user config cannot log headers or alter output
        "--silent",
        "--show-error",
        "--location",
        "--proto", proto,
        "--proto-redir", proto,
        "--max-redirs", "5",
        "--connect-timeout", "10",
        "--max-time", "20",
        "--user-agent", user_agent,
        "-w", std::string("\n") + kStatusMarker + "%{http_code}\n",
        "-o", body_path,
        "-K", cfg_path,
        "--",
        url,
    };
}

std::vector<std::string> build_download_curl_args(const std::string &url, const std::string &img_path,
                                                  bool allow_file_proto) {
    const std::string user_agent = std::string("MHForever/") + MHF_VERSION_STRING;
    const std::string proto = allow_file_proto ? "=https,file" : "=https";
    // Never pass -K or Authorization to CDN image hosts.
    return {
        "-q", // must be first: ignore ~/.curlrc and _curlrc
        "--silent",
        "--show-error",
        "--fail",
        "--location",
        "--proto", proto,
        "--proto-redir", proto,
        "--max-redirs", "5",
        "--connect-timeout", "10",
        "--max-time", "30",
        "--max-filesize", std::to_string(kMaxDownloadBytes),
        "--user-agent", user_agent,
        "-o", img_path,
        "--",
        url,
    };
}

FetchImageResult fetch_best(std::uint32_t steamgriddb_id, Kind kind, const std::string &api_key,
                            const fs::path &work_dir, const std::atomic<bool> *cancel,
                            std::string_view preferred_language, std::uint32_t fallback_steamgriddb_id) {
    FetchImageResult result;
    if (cancel != nullptr && cancel->load()) {
        result.error_code = ErrorCode::NetworkError;
        result.error = "Artwork download cancelled.";
        return result;
    }
    if (steamgriddb_id == 0) {
        result.error_code = ErrorCode::NotFound;
        result.error = "No SteamGridDB ID is configured for this game.";
        return result;
    }
    const auto key = sanitize_api_key(api_key);
    if (!key || key->empty()) {
        result.error_code = ErrorCode::MissingApiKey;
        result.error = "Add a SteamGridDB API key in Settings first.";
        return result;
    }
    const auto curl_exe = find_curl();
    if (!curl_exe) {
        result.error_code = ErrorCode::MissingCurl;
        result.error = "curl was not found on this system.";
        return result;
    }

    std::error_code ec;
    fs::create_directories(work_dir, ec);
    if (ec) {
        result.error_code = ErrorCode::NetworkError;
        result.error = "Could not prepare temporary artwork folder.";
        return result;
    }

    const std::string env_base = env_string("MHF_STEAMGRIDDB_URL");
    std::string base = env_base.empty() ? std::string(kDefaultApiBase) : env_base;
    while (!base.empty() && base.back() == '/') base.pop_back();
    const bool is_file_base = base.rfind("file://", 0) == 0;
    const bool allow_file = is_file_base;

    const auto fetch_for_id = [&](std::uint32_t target_id) -> FetchImageResult {
        FetchImageResult out;
        std::vector<std::string> urls;
        const std::string id_str = std::to_string(target_id);
        if (is_file_base) {
            urls.push_back(base + (kind == Kind::Cover ? "/grids/" : "/heroes/") + id_str + ".json");
        } else if (kind == Kind::Cover) {
            urls.push_back(base + "/grids/game/" + id_str +
                           "?dimensions=600x900&types=static&nsfw=false&humor=false&mimes=image/jpeg,image/png");
            urls.push_back(base + "/grids/game/" + id_str +
                           "?types=static&nsfw=false&humor=false&mimes=image/jpeg,image/png");
        } else {
            urls.push_back(base + "/heroes/game/" + id_str +
                           "?types=static&nsfw=false&humor=false&mimes=image/jpeg,image/png");
        }

        std::vector<Candidate> candidates;
        for (const std::string &url : urls) {
            const ApiQueryResult query = query_api_json(*curl_exe, url, *key, allow_file, is_file_base, work_dir, cancel);
            if (query.error_code != ErrorCode::None) {
                out.error_code = query.error_code;
                out.error = query.error;
                return out;
            }
            if (query.body) {
                candidates = rank_candidates(*query.body, kind, allow_file, preferred_language);
                if (!candidates.empty()) break;
            }
        }

        if (candidates.empty()) {
            out.error_code = ErrorCode::NoArtwork;
            out.error = kind == Kind::Cover ? "No usable cover was found on SteamGridDB."
                                            : "No usable banner was found on SteamGridDB.";
            return out;
        }

        const std::size_t attempts = std::min(candidates.size(), kMaxCandidatesToTry);
        for (std::size_t i = 0; i < attempts; ++i) {
            if (cancel != nullptr && cancel->load()) {
                out.error_code = ErrorCode::NetworkError;
                out.error = "Artwork download cancelled.";
                return out;
            }
            const auto raw = download_image(*curl_exe, candidates[i].url, allow_file, work_dir, cancel);
            if (!raw) continue;
            auto prepared = prepare_image_bytes(*raw, kMaxArtBytes);
            if (!prepared) continue;
            out.bytes = std::move(prepared->first);
            out.is_png = prepared->second;
            out.error_code = ErrorCode::None;
            return out;
        }

        out.error_code = ErrorCode::InvalidImage;
        out.error = "Could not download a usable image from SteamGridDB.";
        return out;
    };

    result = fetch_for_id(steamgriddb_id);
    const bool can_fallback = fallback_steamgriddb_id != 0 && fallback_steamgriddb_id != steamgriddb_id &&
                              !(cancel != nullptr && cancel->load()) &&
                              (result.error_code == ErrorCode::NoArtwork || result.error_code == ErrorCode::NotFound ||
                               result.error_code == ErrorCode::InvalidImage);
    if (can_fallback) {
        return fetch_for_id(fallback_steamgriddb_id);
    }
    return result;
}

} // namespace mhf::launcher::steamgriddb
