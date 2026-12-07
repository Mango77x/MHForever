// Offline tests for the native SteamGridDB artwork client (no network access, no game data).

#include "json.hpp"
#include "platform.hpp"
#include "steamgriddb.hpp"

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

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace mhf::launcher;
using namespace mhf::launcher::steamgriddb;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);                                     \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

namespace {

void write_vec_cb(void *ctx, void *data, int size) {
    auto *out = static_cast<std::vector<std::uint8_t> *>(ctx);
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    out->insert(out->end(), bytes, bytes + size);
}

std::vector<std::uint8_t> make_png(int w, int h, bool noisy, std::uint8_t alpha = 255) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    std::uint32_t seed = 0x12345678u;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        if (noisy) {
            seed = seed * 1664525u + 1013904223u;
            rgba[i + 0] = static_cast<std::uint8_t>(seed >> 24);
            seed = seed * 1664525u + 1013904223u;
            rgba[i + 1] = static_cast<std::uint8_t>(seed >> 24);
            seed = seed * 1664525u + 1013904223u;
            rgba[i + 2] = static_cast<std::uint8_t>(seed >> 24);
        } else {
            rgba[i + 0] = 64;
            rgba[i + 1] = 128;
            rgba[i + 2] = 200;
        }
        rgba[i + 3] = alpha;
    }
    std::vector<std::uint8_t> out;
    stbi_write_png_to_func(write_vec_cb, &out, w, h, 4, rgba.data(), w * 4);
    return out;
}

std::vector<std::uint8_t> make_jpeg(int w, int h) {
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3, 120);
    std::vector<std::uint8_t> out;
    stbi_write_jpg_to_func(write_vec_cb, &out, w, h, 3, rgb.data(), 85);
    return out;
}

void write_bytes(const fs::path &path, const std::vector<std::uint8_t> &bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void write_text(const fs::path &path, const std::string &text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string to_file_url(const fs::path &path) {
    std::error_code ec;
    std::string generic = fs::weakly_canonical(path, ec).generic_string();
    if (generic.empty()) generic = path.generic_string();
    std::string encoded;
    for (const char c : generic) {
        if (c == ' ') encoded += "%20";
        else encoded.push_back(c);
    }
    if (!encoded.empty() && encoded[0] == '/') return "file://" + encoded;
    return "file:///" + encoded;
}

struct ScopedEnv {
    std::string name;
    bool had_old = false;
    std::string old_value;

    ScopedEnv(std::string n, const std::string &value) : name(std::move(n)) {
#if defined(_WIN32)
        char *buf = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&buf, &len, name.c_str()) == 0 && buf != nullptr) {
            had_old = true;
            old_value = buf;
            std::free(buf);
        }
        _putenv_s(name.c_str(), value.c_str());
#else
        if (const char *old = std::getenv(name.c_str())) {
            had_old = true;
            old_value = old;
        }
        setenv(name.c_str(), value.c_str(), 1);
#endif
    }

    ~ScopedEnv() {
#if defined(_WIN32)
        _putenv_s(name.c_str(), had_old ? old_value.c_str() : "");
#else
        if (had_old) setenv(name.c_str(), old_value.c_str(), 1);
        else unsetenv(name.c_str());
#endif
    }
};

} // namespace

int main() {
    // 1. API key sanitization (trimming + config-injection rejection).
    {
        auto empty = sanitize_api_key("");
        CHECK(empty.has_value() && empty->empty());
        auto spaces = sanitize_api_key("  \t\r\n  ");
        CHECK(spaces.has_value() && spaces->empty());
        auto trimmed = sanitize_api_key("  0123456789abcdefABCDEF_- \r\n");
        CHECK(trimmed.has_value() && *trimmed == "0123456789abcdefABCDEF_-");
        CHECK(!sanitize_api_key("abc def").has_value());
        CHECK(!sanitize_api_key("abc\"def").has_value());
        CHECK(!sanitize_api_key("abc\\def").has_value());
        CHECK(!sanitize_api_key("abc\ndef").has_value());
        CHECK(!sanitize_api_key(std::string(129, 'a')).has_value());
        CHECK(sanitize_api_key(std::string(128, 'a')).has_value());
    }

    // 2. HTTP status sentinel parsing with curl stderr noise.
    {
        CHECK(parse_http_status("MHF_HTTP_STATUS:200\n") == 200);
        CHECK(parse_http_status("curl: (22) error\nMHF_HTTP_STATUS:401\r\n") == 401);
        CHECK(parse_http_status("MHF_HTTP_STATUS:000\n") == 0);
        CHECK(parse_http_status("MHF_HTTP_STATUS:200\nMHF_HTTP_STATUS:429\n") == 429);
        CHECK(!parse_http_status("no status here").has_value());
        CHECK(!parse_http_status("MHF_HTTP_STATUS:abc\n").has_value());
    }

    // 3. Candidate filtering and deterministic ranking.
    {
        const auto parsed = Json::parse(R"({
            "success": true,
            "data": [
                {"id": 10, "score": 5, "upvotes": 10, "downvotes": 5, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/10.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 20, "score": 99, "upvotes": 99, "downvotes": 0, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/nsfw.png", "nsfw": true, "humor": false, "epilepsy": false},
                {"id": 21, "score": 99, "upvotes": 99, "downvotes": 0, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/humor.png", "nsfw": false, "humor": true, "epilepsy": false},
                {"id": 22, "score": 99, "upvotes": 99, "downvotes": 0, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/epi.png", "nsfw": false, "humor": false, "epilepsy": true},
                {"id": 23, "score": 99, "upvotes": 99, "downvotes": 0, "width": 600, "height": 900, "mime": "image/webp", "url": "https://cdn.example/anim.webp", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 24, "score": 99, "upvotes": 99, "downvotes": 0, "width": 1920, "height": 620, "mime": "image/png", "url": "https://cdn.example/landscape.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 25, "score": 99, "upvotes": 99, "downvotes": 0, "width": 600, "height": 900, "mime": "image/png", "url": "http://cdn.example/insecure.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 26, "score": 99, "upvotes": 99, "downvotes": 0, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/bad\"url.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 12, "score": 10, "upvotes": 12, "downvotes": 2, "width": 600, "height": 900, "mime": "image/jpeg", "url": "https://cdn.example/12.jpg", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 11, "score": 10, "upvotes": 15, "downvotes": 5, "width": 600, "height": 900, "mime": "image/jpeg", "url": "https://cdn.example/11.jpg", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 9,  "score": 10, "upvotes": 15, "downvotes": 5, "width": 600, "height": 900, "mime": "image/jpeg", "url": "https://cdn.example/9.jpg", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 30, "upvotes": 25, "downvotes": 5, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/fallback-score.png", "nsfw": false, "humor": false, "epilepsy": false}
            ]
        })");
        CHECK(parsed.has_value());
        const auto ranked = rank_candidates(*parsed, Kind::Cover, false);
        CHECK(ranked.size() == 5);
        if (ranked.size() == 5) {
            CHECK(ranked[0].id == 30); // score fallback 25 - 5 = 20
            CHECK(ranked[1].id == 9);  // score 10, upvotes 15, smaller id 9 < 11
            CHECK(ranked[2].id == 11); // score 10, upvotes 15, id 11
            CHECK(ranked[3].id == 12); // score 10, upvotes 12
            CHECK(ranked[4].id == 10); // score 5
        }
        // Banner picks landscape only.
        const auto banners = rank_candidates(*parsed, Kind::Banner, false);
        CHECK(banners.size() == 1 && banners[0].id == 24);
    }

    // 4. Image validation and >2 MiB RGBA PNG -> JPEG re-encode fallback.
    {
        const auto small_png = make_png(64, 96, false);
        const auto ok_png = prepare_image_bytes(small_png);
        CHECK(ok_png.has_value() && ok_png->second && ok_png->first == small_png);

        const auto small_jpg = make_jpeg(160, 64);
        const auto ok_jpg = prepare_image_bytes(small_jpg);
        CHECK(ok_jpg.has_value() && !ok_jpg->second && ok_jpg->first == small_jpg);

        const std::vector<std::uint8_t> html = {'<', 'h', 't', 'm', 'l', '>', '4', '0', '4'};
        CHECK(!prepare_image_bytes(html).has_value());
        CHECK(!prepare_image_bytes({}).has_value());

        // >2 MiB noisy semi-transparent RGBA PNG larger than 1920px wide.
        const auto big_png = make_png(2200, 1000, true, 180);
        CHECK(big_png.size() > 2u * 1024u * 1024u);
        const auto encoded = prepare_image_bytes(big_png);
        CHECK(encoded.has_value());
        if (encoded) {
            CHECK(!encoded->second); // re-encoded as JPEG
            CHECK(encoded->first.size() <= 2u * 1024u * 1024u);
            CHECK(encoded->first.size() >= 3 && encoded->first[0] == 0xFF && encoded->first[1] == 0xD8 && encoded->first[2] == 0xFF);
            int w = 0, h = 0, comp = 0;
            CHECK(stbi_info_from_memory(encoded->first.data(), static_cast<int>(encoded->first.size()), &w, &h, &comp) == 1);
            CHECK(w == 1920 && h > 0 && h < 1000);
        }
    }

    // 5. Offline fetch_best via MHF_STEAMGRIDDB_URL=file://... (including candidate fallback + temp cleanup).
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root = fs::temp_directory_path() / ("mhf-sgdb-test-" + std::to_string(stamp));
        const fs::path mock_api = root / "api";
        const fs::path work = root / "work";
        fs::create_directories(mock_api / "grids");
        fs::create_directories(mock_api / "heroes");
        fs::create_directories(work);

        const auto cover_bytes = make_png(300, 450, false);
        const auto banner_bytes = make_jpeg(640, 240);
        const fs::path cover_file = root / "cdn" / "cover-good.png";
        const fs::path corrupt_file = root / "cdn" / "cover-corrupt.png";
        const fs::path banner_file = root / "cdn" / "banner-good.jpg";
        write_bytes(cover_file, cover_bytes);
        write_text(corrupt_file, "<html>not an image</html>");
        write_bytes(banner_file, banner_bytes);

        write_text(mock_api / "grids" / "21192.json",
                   "{\"success\":true,\"data\":["
                   "{\"id\":1,\"score\":50,\"upvotes\":50,\"downvotes\":0,\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(corrupt_file) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false},"
                   "{\"id\":2,\"score\":40,\"upvotes\":40,\"downvotes\":0,\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(cover_file) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}"
                   "]}");
        write_text(mock_api / "heroes" / "21192.json",
                   "{\"success\":true,\"data\":["
                   "{\"id\":10,\"score\":25,\"upvotes\":25,\"downvotes\":0,\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(banner_file) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}"
                   "]}");

        ScopedEnv env("MHF_STEAMGRIDDB_URL", to_file_url(mock_api));

        // Guard checks.
        const auto no_key = fetch_best(21192, Kind::Cover, "", work);
        CHECK(no_key.error_code == ErrorCode::MissingApiKey);
        const auto no_id = fetch_best(0, Kind::Cover, "testkey123", work);
        CHECK(no_id.error_code == ErrorCode::NotFound);

        // Candidate #1 is corrupt HTML -> must fall back to candidate #2.
        const auto cover = fetch_best(21192, Kind::Cover, "testkey123", work);
        CHECK(cover.error_code == ErrorCode::None);
        CHECK(cover.is_png && cover.bytes == cover_bytes);

        // Banner succeeds directly.
        const auto banner = fetch_best(21192, Kind::Banner, "testkey123", work);
        CHECK(banner.error_code == ErrorCode::None);
        CHECK(!banner.is_png && banner.bytes == banner_bytes);

        // Temp config / response files must be cleaned up.
        int leftover = 0;
        for (const auto &entry : fs::directory_iterator(work)) {
            (void)entry;
            ++leftover;
        }
        CHECK(leftover == 0);

        std::error_code ec;
        fs::remove_all(root, ec);
    }

    if (failures == 0) std::printf("steamgriddb tests passed\n");
    return failures == 0 ? 0 : 1;
}
