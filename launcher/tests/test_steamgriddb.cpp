// Offline tests for the native SteamGridDB artwork client (no network access, no game data).

#include "json.hpp"
#include "launcher.hpp"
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

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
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
            CHECK(ranked[1].id == 11); // score 10, upvotes 15, preserves API order (11 appeared before 9)
            CHECK(ranked[2].id == 9);  // score 10, upvotes 15, appeared after 11
            CHECK(ranked[3].id == 12); // score 10, upvotes 12
            CHECK(ranked[4].id == 10); // score 5
        }
        // Banner picks landscape only.
        const auto banners = rank_candidates(*parsed, Kind::Banner, false);
        CHECK(banners.size() == 1 && banners[0].id == 24);

        // Live API v2 returns score=0 / upvotes=0 in popularity order: preserve API order (higher id #113176 beats older #48251)
        // and prefer the region's language ("en" vs "ja") with fallback when no preferred-language asset exists.
        const auto regional = Json::parse(R"({
            "success": true,
            "data": [
                {"id": 113176, "score": 0, "upvotes": 0, "downvotes": 0, "language": "en", "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/freedom.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 48251,  "score": 0, "upvotes": 0, "downvotes": 0, "language": "en", "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/older.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 99001,  "score": 0, "upvotes": 0, "downvotes": 0, "language": "ja", "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/portable-jp.png", "nsfw": false, "humor": false, "epilepsy": false}
            ]
        })");
        CHECK(regional.has_value());
        const auto en_ranked = rank_candidates(*regional, Kind::Cover, false, "en");
        CHECK(en_ranked.size() == 3 && en_ranked[0].id == 113176 && en_ranked[1].id == 48251 && en_ranked[2].id == 99001);
        const auto ja_ranked = rank_candidates(*regional, Kind::Cover, false, "ja");
        CHECK(ja_ranked.size() == 3 && ja_ranked[0].id == 99001 && ja_ranked[1].id == 113176);

        // When no "ja" hero exists, "ja" gracefully falls back to the top-ranked textless "en" hero.
        const auto heroes_only_en = Json::parse(R"({
            "success": true,
            "data": [
                {"id": 11873, "score": 0, "upvotes": 0, "downvotes": 0, "language": "en", "width": 1920, "height": 620, "mime": "image/png", "url": "https://cdn.example/hero1.png", "nsfw": false, "humor": false, "epilepsy": false}
            ]
        })");
        CHECK(heroes_only_en.has_value());
        const auto ja_heroes = rank_candidates(*heroes_only_en, Kind::Banner, false, "ja");
        CHECK(ja_heroes.size() == 1 && ja_heroes[0].id == 11873);

        // Out-of-range JSON numbers must be handled safely without float-to-int UB.
        const auto huge = Json::parse(R"({
            "success": true,
            "data": [
                {"id": 1e30, "score": 1e20, "upvotes": 1e20, "downvotes": -1e20, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/huge.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 2, "score": 5, "upvotes": 5, "downvotes": 0, "width": 1e20, "height": 1e21, "mime": "image/png", "url": "https://cdn.example/huge-dim.png", "nsfw": false, "humor": false, "epilepsy": false},
                {"id": 3, "score": 1, "upvotes": 1, "downvotes": 0, "width": 600, "height": 900, "mime": "image/png", "url": "https://cdn.example/normal.png", "nsfw": false, "humor": false, "epilepsy": false}
            ]
        })");
        CHECK(huge.has_value());
        const auto huge_ranked = rank_candidates(*huge, Kind::Cover, false);
        CHECK(huge_ranked.size() == 2); // huge-dim (>INT_MAX) rejected; huge score clamped safely
        CHECK(huge_ranked.back().id == 3);

        // Curl argument builders: -q must be first, -- must precede url, -K only on API calls, --proto-redir locked.
        const auto api_args = build_api_curl_args("https://www.steamgriddb.com/api/v2/grids/game/21192", "body.json", "cfg.cfg", false);
        CHECK(!api_args.empty() && api_args.front() == "-q");
        CHECK(api_args.size() >= 2 && api_args[api_args.size() - 2] == "--" && api_args.back() == "https://www.steamgriddb.com/api/v2/grids/game/21192");
        CHECK(std::find(api_args.begin(), api_args.end(), "-K") != api_args.end());
        CHECK(std::find(api_args.begin(), api_args.end(), "--proto-redir") != api_args.end());

        const auto dl_args = build_download_curl_args("https://cdn2.steamgriddb.com/grid/abc.png", "img.bin", false);
        CHECK(!dl_args.empty() && dl_args.front() == "-q");
        CHECK(dl_args.size() >= 2 && dl_args[dl_args.size() - 2] == "--" && dl_args.back() == "https://cdn2.steamgriddb.com/grid/abc.png");
        CHECK(std::find(dl_args.begin(), dl_args.end(), "-K") == dl_args.end());
        CHECK(std::find(dl_args.begin(), dl_args.end(), "--proto-redir") != dl_args.end());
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
        std::atomic<bool> already_cancelled{true};
        const auto cancelled = fetch_best(21192, Kind::Cover, "testkey123", work, &already_cancelled);
        CHECK(cancelled.error_code == ErrorCode::NetworkError);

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

    // 6. Launcher settings, should_auto_fetch_art, and fetch_game_art orchestration.
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root = fs::temp_directory_path() / ("mhf-sgdb-launcher-" + std::to_string(stamp));
        const fs::path base = root / "base";
        const fs::path data = root / "data";
        const fs::path mock_api = root / "api";
        fs::create_directories(base);
        fs::create_directories(data);
        fs::create_directories(mock_api / "grids");
        fs::create_directories(mock_api / "heroes");

        // Seed launcher.json with EU Freedom (38802, en), JP Portable (38802, ja), EU MHFU (21192, en),
        // FUComplete (5496601 -> fallback 21192), EU Freedom 2 (5270308, en), and Portable 3rd JP + EN (35988).
        const fs::path dummy_iso = root / "dummy.iso";
        write_text(dummy_iso, "iso");
        Json seed;
        Json games(Json::Array{});
        for (const char *disc : {"ULES01213", "ULJM05500-FUC", "ULES00318", "ULJM05066", "ULES00851", "ULJM05800", "ULJM05800-EN"}) {
            Json g;
            g["discId"] = disc;
            g["isoPath"] = platform::to_utf8(dummy_iso);
            g["verification"] = "verified";
            games.array().push_back(g);
        }
        seed["games"] = games;
        write_text(data / "launcher.json", seed.dump(true));

        const auto mhfu_cover = make_png(120, 180, false);
        const auto mhfu_banner = make_jpeg(320, 120);
        const auto fuc_cover = make_png(120, 180, true);
        const auto mhf1_en_cover = make_png(120, 180, false);
        const auto mhf1_ja_cover = make_png(120, 180, true);
        const auto mhf1_banner = make_jpeg(320, 120);
        const auto mhf2_cover = make_png(120, 180, false);
        const auto mhf2_banner = make_jpeg(320, 120);
        const auto mhp3_cover = make_png(120, 180, true);
        const auto mhp3_banner = make_jpeg(320, 120);
        const fs::path mhfu_cover_p = root / "cdn" / "mhfu-c.png";
        const fs::path mhfu_banner_p = root / "cdn" / "mhfu-b.jpg";
        const fs::path fuc_cover_p = root / "cdn" / "fuc-c.png";
        const fs::path mhf1_en_cover_p = root / "cdn" / "mhf1-en-c.png";
        const fs::path mhf1_ja_cover_p = root / "cdn" / "mhf1-ja-c.png";
        const fs::path mhf1_banner_p = root / "cdn" / "mhf1-b.jpg";
        const fs::path mhf2_cover_p = root / "cdn" / "mhf2-c.png";
        const fs::path mhf2_banner_p = root / "cdn" / "mhf2-b.jpg";
        const fs::path mhp3_cover_p = root / "cdn" / "mhp3-c.png";
        const fs::path mhp3_banner_p = root / "cdn" / "mhp3-b.jpg";
        write_bytes(mhfu_cover_p, mhfu_cover);
        write_bytes(mhfu_banner_p, mhfu_banner);
        write_bytes(fuc_cover_p, fuc_cover);
        write_bytes(mhf1_en_cover_p, mhf1_en_cover);
        write_bytes(mhf1_ja_cover_p, mhf1_ja_cover);
        write_bytes(mhf1_banner_p, mhf1_banner);
        write_bytes(mhf2_cover_p, mhf2_cover);
        write_bytes(mhf2_banner_p, mhf2_banner);
        write_bytes(mhp3_cover_p, mhp3_cover);
        write_bytes(mhp3_banner_p, mhp3_banner);

        write_text(mock_api / "grids" / "21192.json",
                   "{\"success\":true,\"data\":[{\"id\":1,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(mhfu_cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "heroes" / "21192.json",
                   "{\"success\":true,\"data\":[{\"id\":2,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(mhfu_banner_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        // FUComplete (5496601) has its own cover, but empty heroes -> must fall back to parent MHFU (21192) hero.
        write_text(mock_api / "grids" / "5496601.json",
                   "{\"success\":true,\"data\":[{\"id\":5,\"score\":0,\"upvotes\":0,\"downvotes\":0,\"language\":\"en\",\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(fuc_cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "heroes" / "5496601.json", "{\"success\":true,\"data\":[]}");
        write_text(mock_api / "grids" / "38802.json",
                   "{\"success\":true,\"data\":["
                   "{\"id\":300,\"score\":0,\"upvotes\":0,\"downvotes\":0,\"language\":\"en\",\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(mhf1_en_cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false},"
                   "{\"id\":301,\"score\":0,\"upvotes\":0,\"downvotes\":0,\"language\":\"ja\",\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(mhf1_ja_cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}"
                   "]}");
        write_text(mock_api / "heroes" / "38802.json",
                   "{\"success\":true,\"data\":[{\"id\":4,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(mhf1_banner_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "grids" / "5270308.json",
                   "{\"success\":true,\"data\":[{\"id\":6,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(mhf2_cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "heroes" / "5270308.json",
                   "{\"success\":true,\"data\":[{\"id\":7,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(mhf2_banner_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "grids" / "35988.json",
                   "{\"success\":true,\"data\":[{\"id\":8,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(mhp3_cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "heroes" / "35988.json",
                   "{\"success\":true,\"data\":[{\"id\":9,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"language\":\"en\",\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(mhp3_banner_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");

        ScopedEnv env("MHF_STEAMGRIDDB_URL", to_file_url(mock_api));

        Launcher l(base, data);
        CHECK(l.state()["settings"]["steamGridDbApiKey"].as_string().empty());
        CHECK(l.state()["settings"]["autoFetchArtwork"].as_bool());
        CHECK(!l.should_auto_fetch_art("ULES01213")); // no API key yet

        // Settings sanitization & persistence.
        Json partial;
        partial["steamGridDbApiKey"] = "  test_key_999 \n";
        l.set_settings(partial);
        CHECK(l.state()["settings"]["steamGridDbApiKey"].as_string() == "test_key_999");

        Json bad_partial;
        bad_partial["steamGridDbApiKey"] = "bad\"key";
        l.set_settings(bad_partial);
        CHECK(l.state()["settings"]["steamGridDbApiKey"].as_string() == "test_key_999"); // unchanged

        Json disable_auto;
        disable_auto["autoFetchArtwork"] = false;
        l.set_settings(disable_auto);
        CHECK(!l.should_auto_fetch_art("ULES01213"));
        disable_auto["autoFetchArtwork"] = true;
        l.set_settings(disable_auto);
        CHECK(l.should_auto_fetch_art("ULES01213"));

        // Batch fetch for all 7 copies (verifying regional en vs ja differentiation, FUComplete 5496601 + fallback 21192,
        // Freedom 2 5270308, and Portable 3rd JP + EN 35988).
        CHECK(l.should_auto_fetch_art("ULES00851"));
        CHECK(l.should_auto_fetch_art("ULJM05800"));
        CHECK(l.should_auto_fetch_art("ULJM05800-EN"));
        int progress_calls = 0;
        const auto batch = l.fetch_game_art("", false, [&](const std::string &, const std::string &, int, int, bool) {
            ++progress_calls;
        });
        CHECK(batch.error_code == ErrorCode::None);
        CHECK(batch.games_checked == 7);
        CHECK(batch.covers_updated == 7);
        CHECK(batch.banners_updated == 7);
        CHECK(batch.skipped_existing == 0);
        CHECK(progress_calls == 7);
        CHECK(!l.should_auto_fetch_art("ULES01213")); // both cover & banner now exist
        CHECK(!l.should_auto_fetch_art("ULES00851"));
        CHECK(!l.should_auto_fetch_art("ULJM05800"));
        CHECK(!l.should_auto_fetch_art("ULJM05800-EN"));

        const Json st = l.state();
        for (const auto &g : st["games"].as_array()) {
            CHECK(g["hasCover"].as_bool());
            CHECK(g["hasBanner"].as_bool());
            CHECK(g["coverVersion"].as_number() >= 1);
            CHECK(g["bannerVersion"].as_number() >= 1);
        }
        CHECK(l.game_art("ULES01213", "cover").rfind("data:image/png;base64,", 0) == 0);
        CHECK(l.game_art("ULES01213", "banner").rfind("data:image/jpeg;base64,", 0) == 0);
        CHECK(l.game_art("ULES00851", "cover").rfind("data:image/png;base64,", 0) == 0);
        CHECK(l.game_art("ULES00851", "banner").rfind("data:image/jpeg;base64,", 0) == 0);
        CHECK(l.game_art("ULJM05800", "cover").rfind("data:image/png;base64,", 0) == 0);
        CHECK(l.game_art("ULJM05800", "banner").rfind("data:image/jpeg;base64,", 0) == 0);
        CHECK(l.game_art("ULJM05800-EN", "cover") == l.game_art("ULJM05800", "cover"));
        CHECK(l.game_art("ULJM05800-EN", "banner") == l.game_art("ULJM05800", "banner"));
        // EU Freedom ("en") and JP Portable ("ja") share game ID 38802 but must receive different regional covers.
        CHECK(l.game_art("ULES00318", "cover") != l.game_art("ULJM05066", "cover"));
        // FUComplete (5496601) receives its own cover, distinct from standard MHFU (21192), and falls back to 21192's banner.
        CHECK(l.game_art("ULJM05500-FUC", "cover") != l.game_art("ULES01213", "cover"));
        CHECK(l.game_art("ULJM05500-FUC", "banner") == l.game_art("ULES01213", "banner"));

        // Second non-overwrite batch skips everything.
        const auto second = l.fetch_game_art("", false);
        CHECK(second.error_code == ErrorCode::None);
        CHECK(second.covers_updated == 0);
        CHECK(second.banners_updated == 0);
        CHECK(second.skipped_existing == 7);

        // Non-overwrite preserves manual cover while filling missing banner.
        l.set_game_art("ULES01213", "banner", "");
        const std::string manual_cover_url = "data:image/jpeg;base64,/9j/4AAQSkZJRgABAQEASABIAAD/2wBDAP//////////////////////////////////////////////////////////////////////////////////////wgALCAABAAEBAREA/8QAFBABAAAAAAAAAAAAAAAAAAAAAP/aAAgBAQABPxA=";
        l.set_game_art("ULES01213", "cover", manual_cover_url);
        const std::string saved_manual = l.game_art("ULES01213", "cover");
        const auto partial_fetch = l.fetch_game_art("ULES01213", false);
        CHECK(partial_fetch.error_code == ErrorCode::None);
        CHECK(partial_fetch.covers_updated == 0);
        CHECK(partial_fetch.banners_updated == 1);
        CHECK(l.game_art("ULES01213", "cover") == saved_manual);

        // Overwrite replaces both, and a failed overwrite never deletes existing artwork.
        const auto overwrite_ok = l.fetch_game_art("ULES01213", true);
        CHECK(overwrite_ok.error_code == ErrorCode::None);
        CHECK(overwrite_ok.covers_updated == 1);
        CHECK(overwrite_ok.banners_updated == 1);
        CHECK(l.game_art("ULES01213", "cover") != saved_manual);
        const std::string before_fail = l.game_art("ULES01213", "cover");
        {
            ScopedEnv broken("MHF_STEAMGRIDDB_URL", to_file_url(root / "missing-api"));
            const auto fail_res = l.fetch_game_art("ULES01213", true);
            CHECK(fail_res.error_code != ErrorCode::None);
            CHECK(l.game_art("ULES01213", "cover") == before_fail);
        }

        // Concurrent removal & manual upload during an in-flight batch (Review Focus #4).
        l.set_game_art("ULES01213", "cover", "");
        l.set_game_art("ULES01213", "banner", "");
        l.set_game_art("ULJM05500-FUC", "cover", "");
        l.set_game_art("ULJM05500-FUC", "banner", "");
        l.set_game_art("ULES00318", "cover", "");
        l.set_game_art("ULES00318", "banner", "");
        const auto race_res = l.fetch_game_art("", false, [&](const std::string &disc, const std::string &, int, int, bool) {
            if (disc == "ULES01213") {
                l.remove_game("ULJM05500-FUC");
                l.set_game_art("ULES00318", "cover", manual_cover_url);
            }
        });
        CHECK(race_res.error_code == ErrorCode::None);
        // Removed game must not get resurrected art files.
        CHECK(!fs::exists(data / "art" / "ULJM05500-FUC-cover.png"));
        CHECK(!fs::exists(data / "art" / "ULJM05500-FUC-cover.jpg"));
        // Manually uploaded cover on ULES00318 must stay intact while its missing banner is filled.
        CHECK(l.game_art("ULES00318", "cover") == saved_manual);
        CHECK(l.game_art("ULES00318", "banner").rfind("data:image/jpeg;base64,", 0) == 0);

        // Clearing API key resets setting to empty.
        std::atomic<bool> cancel_batch{true};
        l.set_game_art("ULES01213", "cover", "");
        const auto cancelled_batch = l.fetch_game_art("ULES01213", false, {}, &cancel_batch);
        CHECK(cancelled_batch.covers_updated == 0);
        CHECK(!fs::exists(data / "art" / "ULES01213-cover.png"));

        // Per-game fetch for a missing disc returns NotFound; a library entry with no SteamGridDB ID returns NoArtwork.
        const auto not_in_lib = l.fetch_game_art("NOTINLIB99", true);
        CHECK(not_in_lib.error_code == ErrorCode::NotFound);
        {
            const fs::path uncfg_data = root / "uncfg-data";
            fs::create_directories(uncfg_data);
            Json u_seed;
            u_seed["settings"]["steamGridDbApiKey"] = "test_key_999";
            Json u_games(Json::Array{});
            Json ug;
            ug["discId"] = "UNCONFIGURED01";
            ug["isoPath"] = platform::to_utf8(dummy_iso);
            ug["verification"] = "verified";
            u_games.array().push_back(ug);
            u_seed["games"] = u_games;
            write_text(uncfg_data / "launcher.json", u_seed.dump(true));
            Launcher uncfg(base, uncfg_data);
            const auto no_id = uncfg.fetch_game_art("UNCONFIGURED01", true);
            CHECK(no_id.error_code == ErrorCode::NoArtwork);
            CHECK(!no_id.error.empty());
        }

        Json clear_key;
        clear_key["steamGridDbApiKey"] = "";
        l.set_settings(clear_key);
        CHECK(l.state()["settings"]["steamGridDbApiKey"].as_string().empty());

        std::error_code ec;
        fs::remove_all(root, ec);
    }

    // 7. CLI support: --set (launcher-wide before install), --list key masking, and --fetch-artwork.
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root = fs::temp_directory_path() / ("mhf-sgdb-cli-" + std::to_string(stamp));
        const fs::path data = root / "data";
        const fs::path mock_api = root / "api";
        fs::create_directories(data);
        fs::create_directories(mock_api / "grids");
        fs::create_directories(mock_api / "heroes");

        const auto cover_bytes = make_png(120, 180, false);
        const auto banner_bytes = make_jpeg(320, 120);
        const fs::path cover_p = root / "cdn" / "c.png";
        const fs::path banner_p = root / "cdn" / "b.jpg";
        write_bytes(cover_p, cover_bytes);
        write_bytes(banner_p, banner_bytes);
        write_text(mock_api / "grids" / "21192.json",
                   "{\"success\":true,\"data\":[{\"id\":1,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "heroes" / "21192.json",
                   "{\"success\":true,\"data\":[{\"id\":2,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(banner_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");

        ScopedEnv data_env("MHF_DATA_DIR", platform::to_utf8(data));
        ScopedEnv api_env("MHF_STEAMGRIDDB_URL", to_file_url(mock_api));

        const fs::path cli_exe = platform::from_utf8(MHF_CLI_PATH);
        const auto run_cli = [&](const std::vector<std::string> &args, std::string &output) -> int {
            const fs::path log = root / "cli.log";
            std::string err;
            auto proc = platform::Process::start(cli_exe, args, root, log, err);
            if (!proc) return -1;
            std::optional<int> code;
            while (!(code = proc->poll())) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            std::ifstream in(log, std::ios::binary);
            output.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            return *code;
        };

        // Launcher-wide settings work even before any game is added.
        std::string out;
        CHECK(run_cli({"--set", "steamGridDbApiKey=secret_test_key_12345", "autoFetchArtwork=false"}, out) == 0);
        CHECK(out.find("secret_test_key_12345") == std::string::npos);

        // Invalid key characters exit 2.
        CHECK(run_cli({"--set", "steamGridDbApiKey=bad\"key"}, out) == 2);

        // Add two seeded copies (ULES01213 selected + ULES00318) and check --list masks the key.
        write_text(mock_api / "grids" / "38802.json",
                   "{\"success\":true,\"data\":[{\"id\":3,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"width\":600,\"height\":900,\"mime\":\"image/png\",\"url\":\"" +
                       to_file_url(cover_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        write_text(mock_api / "heroes" / "38802.json",
                   "{\"success\":true,\"data\":[{\"id\":4,\"score\":10,\"upvotes\":10,\"downvotes\":0,\"width\":1920,\"height\":620,\"mime\":\"image/jpeg\",\"url\":\"" +
                       to_file_url(banner_p) + "\",\"nsfw\":false,\"humor\":false,\"epilepsy\":false}]}");
        {
            const fs::path dummy_iso = root / "dummy.iso";
            write_text(dummy_iso, "iso");
            std::ifstream in(data / "launcher.json", std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            auto parsed = Json::parse(text);
            CHECK(parsed.has_value());
            if (parsed) {
                for (const char *disc : {"ULES01213", "ULES00318"}) {
                    Json g;
                    g["discId"] = disc;
                    g["isoPath"] = platform::to_utf8(dummy_iso);
                    g["verification"] = "verified";
                    (*parsed)["games"].array().push_back(g);
                }
                (*parsed)["selectedDisc"] = "ULES01213";
                write_text(data / "launcher.json", parsed->dump(true));
            }
        }
        CHECK(run_cli({"--list"}, out) == 0);
        CHECK(out.find("(set)") != std::string::npos);
        CHECK(out.find("autoFetchArtwork") != std::string::npos);
        CHECK(out.find("secret_test_key_12345") == std::string::npos);

        // The defense option uses the real CLI boolean parser and persists independently per copy.
        // Launcher-core tests separately ensure only verified MH3U Europe forwards the flag.
        CHECK(run_cli({"--help"}, out) == 0);
        CHECK(out.find("removeMh3uDefenseBonus: true or false") != std::string::npos);
        CHECK(out.find("Europe only, CTR-P-AMHP") != std::string::npos);
        CHECK(out.find("50 to 1 (49 fewer)") != std::string::npos);
        CHECK(run_cli({"--set", "removeMh3uDefenseBonus=true", "--disc", "ULES01213"}, out) == 0);
        {
            Launcher persisted(root, data);
            CHECK(persisted.select_game("ULES01213"));
            CHECK(persisted.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
            CHECK(persisted.select_game("ULES00318"));
            CHECK(!persisted.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        }
        CHECK(run_cli({"--set", "removeMh3uDefenseBonus=invalid", "--disc", "ULES01213"}, out) == 2);
        CHECK(out.find("removeMh3uDefenseBonus is true or false") != std::string::npos);
        {
            Launcher persisted(root, data);
            CHECK(persisted.select_game("ULES01213"));
            CHECK(persisted.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        }
        CHECK(run_cli({"--set", "removeMh3uDefenseBonus=false", "--disc", "ULES01213"}, out) == 0);
        {
            Launcher persisted(root, data);
            CHECK(persisted.select_game("ULES01213"));
            CHECK(!persisted.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        }

        // --fetch-artwork <discId> fetches only that copy and must NOT mutate selectedDisc.
        CHECK(run_cli({"--fetch-artwork", "ULES00318"}, out) == 0);
        CHECK(fs::is_regular_file(data / "art" / "ULES00318-cover.png"));
        CHECK(fs::is_regular_file(data / "art" / "ULES00318-banner.jpg"));
        CHECK(!fs::exists(data / "art" / "ULES01213-cover.png"));
        {
            Launcher check_sel(root, data);
            CHECK(check_sel.state()["selectedDisc"].as_string() == "ULES01213");
        }

        // --fetch-artwork downloads remaining missing artwork cleanly.
        CHECK(run_cli({"--fetch-artwork"}, out) == 0);
        CHECK(fs::is_regular_file(data / "art" / "ULES01213-cover.png"));
        CHECK(fs::is_regular_file(data / "art" / "ULES01213-banner.jpg"));

        // Clearing key makes --list show (not set) and --fetch-artwork exit 1.
        CHECK(run_cli({"--set", "steamGridDbApiKey="}, out) == 0);
        CHECK(run_cli({"--list"}, out) == 0);
        CHECK(out.find("(not set)") != std::string::npos);
        CHECK(run_cli({"--fetch-artwork"}, out) == 1);

        std::error_code ec;
        fs::remove_all(root, ec);
    }

    if (failures == 0) std::printf("steamgriddb tests passed\n");
    return failures == 0 ? 0 : 1;
}
