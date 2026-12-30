#include "wiki_extract.hpp"

#include "ctr_image.hpp"
#include "mh3u/addresses.hpp"
#include "mh3u/wiki/wiki.hpp"
#include "mh4u/addresses.hpp"
#include "mh4u/wiki/wiki.hpp"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wunused-function"
#elif defined(_MSC_VER)
#pragma warning(disable : 4505) // a static function nobody uses
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG // which brings its zlib decoder
#define STBI_NO_STDIO
#include <stb_image.h>
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mhf::ctr {
namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMaxFile = 64 * 1024 * 1024; // far above any archive or resource read here

Bytes inflate(std::span<const std::uint8_t> data, std::size_t size) {
    if (size > kMaxFile || data.size() > kMaxFile) return {};
    Bytes out(size);
    const int got = stbi_zlib_decode_buffer(reinterpret_cast<char*>(out.data()), static_cast<int>(size),
                                            reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()));
    if (got != static_cast<int>(size)) out.clear();
    return out;
}

Bytes encode_png(std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
    if (rgba.size() < std::size_t{width} * height) return {};
    int size = 0;
    unsigned char* png = stbi_write_png_to_mem(reinterpret_cast<const unsigned char*>(rgba.data()), static_cast<int>(width * 4),
                                               static_cast<int>(width), static_cast<int>(height), 4, &size);
    if (png == nullptr) return {};
    Bytes out(png, png + size);
    STBIW_FREE(png);
    return out;
}

struct Result {
    std::string json;
    std::string summary; // for the log
};

// Each game's reader, by title; std::nullopt when it has none or does not know this release.
std::optional<Result> read_wiki(CtrImage& image) {
    const std::uint32_t text_size = image.exheader().text.size;
    const auto title = image.program_id();
    const bool ultimate4 = title == mh4u::kEurope || title == mh4u::kNorthAmerica || title == mh4u::kJapan;
    if (title != mh3u::kEurope && !ultimate4) return std::nullopt;
    const Bytes code = image.code();
    mh4u::wiki::Input input;
    input.code = code;
    input.file = [&](const std::string& path) {
        const auto file = image.find(path);
        if (!file) return Bytes{};
        if (file->size > kMaxFile) throw std::runtime_error("a file is too large: " + path);
        return image.read_file(*file, 0, static_cast<std::size_t>(file->size));
    };
    input.inflate = inflate;
    input.encode_png = encode_png;
    input.disc_id = image.product_code();
    const auto read = [&](auto extract) -> std::optional<Result> {
        auto wiki = extract(input, text_size);
        if (!wiki) return std::nullopt;
        return Result{std::move(wiki->json), std::move(wiki->summary)};
    };
    return title == mh3u::kEurope ? read(mh3u::wiki::extract) : read(mh4u::wiki::extract);
}

} // namespace

int extract_wiki(const std::filesystem::path& image_path, const std::filesystem::path& out) {
    try {
        CtrImage image{image_path};
        const auto wiki = read_wiki(image);
        if (!wiki) {
            std::fprintf(stderr, "[3ds] --extract-wiki: the wiki is not mapped for this release (%s)\n", image.product_code().c_str());
            return 3;
        }
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        auto partial = out;
        partial += ".part";
        {
            std::ofstream o(partial, std::ios::binary | std::ios::trunc);
            o.write(wiki->json.data(), static_cast<std::streamsize>(wiki->json.size()));
            o.close(); // the last of it may still be in the stream's buffer
            if (!o) throw std::runtime_error("cannot write " + partial.string());
        }
        std::filesystem::rename(partial, out); // all or nothing: the launcher never reads a half-written file
        std::fprintf(stderr, "[3ds] wiki: %s -> %s\n", wiki->summary.c_str(), out.string().c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[3ds] --extract-wiki failed: %s\n", e.what());
        return 1;
    }
}

} // namespace mhf::ctr
