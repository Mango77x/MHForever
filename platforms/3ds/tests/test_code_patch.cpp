#include "code_patch.hpp"

#include "check.hpp"

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4505)
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace cp = mhf::ctr::code_patch;
using Bytes = std::vector<std::uint8_t>;

Bytes read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    const std::string t = s.str();
    return {t.begin(), t.end()};
}

void write(const fs::path& file, const Bytes& b) {
    std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

std::uint32_t u32(const Bytes& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, &b[at], 4);
    return v;
}

// The patch with its parts as zlib streams, as scripts/package_release.py leaves it.
Bytes compressed(const Bytes& raw) {
    const std::size_t blocks = u32(raw, 28);
    Bytes head(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(32 + 48 * blocks)), body;
    std::size_t at = head.size();
    for (std::size_t i = 0; i < blocks; ++i) {
        for (std::size_t k = 0; k < 5; ++k) {
            const std::size_t entry = 32 + 48 * i + 8 + 8 * k, size = u32(raw, entry);
            Bytes part(raw.begin() + static_cast<std::ptrdiff_t>(at), raw.begin() + static_cast<std::ptrdiff_t>(at + size));
            at += size;
            int packed = 0;
            unsigned char* p = part.empty() ? nullptr : stbi_zlib_compress(part.data(), static_cast<int>(size), &packed, 8);
            if (p != nullptr && static_cast<std::size_t>(packed) < size) part.assign(p, p + packed);
            std::free(p);
            const auto stored = static_cast<std::uint32_t>(part.size());
            std::memcpy(&head[entry], &stored, 4);
            body.insert(body.end(), part.begin(), part.end());
        }
    }
    head.insert(head.end(), body.begin(), body.end());
    return head;
}

// Something like a library: repeated instructions with addresses in them.
Bytes library(std::size_t size, std::uint32_t moved) {
    std::mt19937 random(7);
    Bytes b;
    while (b.size() < size) {
        const std::uint32_t address = 0x100000 + random() % 0x10000 * 4;
        for (int n = 0; n < 4; ++n) {
            const std::uint32_t op = (random() % 4096) * 0x9E3779B1u;
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(op >> (8 * i)));
        }
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((address + moved) >> (8 * i)));
    }
    b.resize(size);
    return b;
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / "mhf_test_code_patch";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path base = dir / "base", target = dir / "target", raw = dir / "raw", patch = dir / "patch", out = dir / "made" / "out";

    const Bytes old = library((9u << 20) + 123, 0);
    Bytes updated = library((9u << 20) + 123, 0x98); // every address moved
    std::mt19937 random(11);
    Bytes added(70000);
    for (auto& b : added) b = static_cast<std::uint8_t>(random());
    updated.insert(updated.begin() + 5000000, added.begin(), added.end()); // code of its own, over a block's end
    updated.erase(updated.begin() + 100, updated.begin() + 3100);
    write(base, old);
    write(target, updated);

    MHF_CHECK(cp::make(base, target, raw).empty());
    write(patch, compressed(read(raw)));
    MHF_CHECK(fs::file_size(patch) < updated.size() / 4);
    for (const fs::path& p : {raw, patch}) {
        fs::remove(out);
        double last = 0;
        MHF_CHECK(cp::apply(base, p, out, [&](double done) { last = std::max(last, done); }).empty());
        MHF_CHECK(read(out) == updated);
        MHF_CHECK(last == 1.0);
    }
    // The id is the result's, whatever the parts are stored as, and another result's is another.
    cp::Info a, b, c;
    MHF_CHECK(cp::read_info(raw, a) && cp::read_info(patch, b));
    MHF_CHECK(a.id == b.id && a.id.size() == 16 && a.size == updated.size() && a.base_size == old.size());
    updated[77] ^= 1;
    write(target, updated);
    MHF_CHECK(cp::make(base, target, dir / "other").empty() && cp::read_info(dir / "other", c) && c.id != a.id);

    // What can be wrong leaves nothing behind.
    fs::remove(out);
    const auto refuses = [&](const fs::path& from, const Bytes& with, const char* why) {
        write(dir / "bad", with);
        const std::string error = cp::apply(from, dir / "bad", out);
        MHF_CHECK(error.find(why) != std::string::npos);
        MHF_CHECK(!fs::exists(out) && fs::is_empty(dir / "made"));
    };
    const Bytes good = read(patch);
    Bytes bad = good;
    bad.resize(bad.size() - 1);
    refuses(base, bad, "damaged"); // cut short
    refuses(base, {}, "damaged");
    refuses(base, Bytes(good.begin(), good.begin() + 40), "damaged");
    for (const std::size_t at : {std::size_t{0}, std::size_t{16}, std::size_t{33}, std::size_t{60}, good.size() / 2, good.size() - 100}) {
        bad = good;
        bad[at] ^= 0x10;
        refuses(base, bad, "damaged");
    }
    refuses(dir / "none", good, "missing");
    refuses(target, good, "another version"); // of another size
    Bytes other = old;
    other[4000000] ^= 1;
    write(dir / "changed", other);
    refuses(dir / "changed", good, "damaged");

    // Nothing in common, and nothing at all.
    for (const Bytes& t : {added, Bytes{}, Bytes{1}}) {
        for (const Bytes& f : {old, Bytes{}, Bytes{1, 2, 3}}) {
            write(base, f);
            write(target, t);
            MHF_CHECK(cp::make(base, target, raw).empty());
            MHF_CHECK(cp::apply(base, raw, out).empty() && read(out) == t);
        }
    }
    fs::remove_all(dir);
    return mhf::test::finish("ctr_code_patch");
}
