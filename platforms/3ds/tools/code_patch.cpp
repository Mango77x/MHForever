#include "code_patch.hpp"

#define XXH_INLINE_ALL
#include "xxhash.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4505) // a static function nobody uses
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG // which brings its zlib decoder
#define STBI_NO_STDIO
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <new>
#include <optional>
#include <random>
#include <system_error>
#include <thread>

namespace mhf::ctr::code_patch {

namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

constexpr char kMagic[8] = {'M', 'H', 'F', 'C', 'O', 'D', 'E', '1'};
constexpr std::uint32_t kBlock = 4u << 20;
constexpr std::size_t kParts = 5;
constexpr std::size_t kHeader = 8 + 8 + 8 + 4 + 4;
constexpr std::size_t kEntry = 8 + kParts * 8;
constexpr std::uint64_t kLargest = 4ull << 30; // a library is never this big: the file is not a patch

enum Part : std::size_t { NewLengths, ChangedLengths, Steps, NewBytes, Differences };

struct Entry {
    std::uint64_t hash = 0;
    std::array<std::uint32_t, kParts> stored{}, unpacked{};
    std::uint64_t at = 0; // where its parts start in the file
};

struct Header {
    std::uint64_t base_size = 0, size = 0;
    std::uint32_t block = 0;
    std::vector<Entry> entries;
    std::uint64_t id = 0;
};

template <typename T>
T get(const std::uint8_t* p) {
    T v{};
    for (std::size_t i = 0; i < sizeof(T); ++i) v = static_cast<T>(v | static_cast<T>(static_cast<T>(p[i]) << (8 * i)));
    return v;
}

template <typename T>
void put(Bytes& out, T v) {
    for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

std::optional<Header> read_header(std::ifstream& in, std::uint64_t file_size) {
    std::array<std::uint8_t, kHeader> head{};
    if (!in.read(reinterpret_cast<char*>(head.data()), head.size()) || std::memcmp(head.data(), kMagic, sizeof kMagic) != 0) return {};
    Header h;
    h.base_size = get<std::uint64_t>(&head[8]);
    h.size = get<std::uint64_t>(&head[16]);
    h.block = get<std::uint32_t>(&head[24]);
    const std::uint32_t count = get<std::uint32_t>(&head[28]);
    if (h.size > kLargest || h.base_size > kLargest || h.block != kBlock || count != (h.size + kBlock - 1) / kBlock) return {};
    Bytes table(count * kEntry);
    if (!in.read(reinterpret_cast<char*>(table.data()), static_cast<std::streamsize>(table.size()))) return {};
    std::uint64_t at = kHeader + table.size();
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t* p = &table[i * kEntry];
        Entry e;
        e.hash = get<std::uint64_t>(p);
        e.at = at;
        for (std::size_t k = 0; k < kParts; ++k) {
            e.stored[k] = get<std::uint32_t>(p + 8 + 8 * k);
            e.unpacked[k] = get<std::uint32_t>(p + 12 + 8 * k);
            if (e.unpacked[k] > 8 * kBlock || e.stored[k] > e.unpacked[k]) return {};
            at += e.stored[k];
        }
        h.entries.push_back(e);
    }
    if (at != file_size) return {}; // cut short, or not ours
    // The sizes and every block's hash: the same id is the same library.
    XXH64_hash_t id = XXH3_64bits(head.data(), head.size());
    for (const Entry& e : h.entries) id = XXH3_64bits_withSeed(&e.hash, sizeof e.hash, id);
    h.id = id;
    return h;
}

// One part's bytes, read in order.
struct Reader {
    const Bytes& bytes;
    std::size_t at = 0;
    bool number(std::uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 63 && at < bytes.size(); shift += 7) {
            const std::uint8_t b = bytes[at++];
            v |= static_cast<std::uint64_t>(b & 127) << shift;
            if (b < 128) return true;
        }
        return false;
    }
};

bool rebuild_block(const Entry& e, const std::array<Bytes, kParts>& parts, const Bytes& base, Bytes& out) {
    Reader added{parts[NewLengths]}, changed{parts[ChangedLengths]}, steps{parts[Steps]};
    std::size_t done = 0, fresh = 0, diff = 0;
    std::int64_t shift = 0; // where the block's bytes are in the base, from where they are in the block
    while (done < out.size()) {
        std::uint64_t n = 0, m = 0, step = 0;
        if (!added.number(n) || !changed.number(m) || !steps.number(step)) return false;
        if (n + m == 0 || n > out.size() - done || n > parts[NewBytes].size() - fresh) return false;
        std::copy_n(parts[NewBytes].data() + fresh, n, out.data() + done);
        fresh += n;
        done += n;
        shift += (step & 1) != 0 ? -static_cast<std::int64_t>(step >> 1) - 1 : static_cast<std::int64_t>(step >> 1);
        if (m == 0) continue;
        const std::int64_t from = static_cast<std::int64_t>(done) + shift;
        if (m > out.size() - done || m > parts[Differences].size() - diff || from < 0 ||
            static_cast<std::uint64_t>(from) > base.size() || m > base.size() - static_cast<std::uint64_t>(from)) return false;
        const std::uint8_t* b = base.data() + from;
        const std::uint8_t* d = parts[Differences].data() + diff;
        std::uint8_t* o = out.data() + done;
        for (std::uint64_t i = 0; i < m; ++i) o[i] = static_cast<std::uint8_t>(b[i] + d[i]);
        diff += m;
        done += m;
    }
    return XXH3_64bits(out.data(), out.size()) == e.hash;
}

bool read_file(const fs::path& file, Bytes& out) {
    std::error_code ec;
    const std::uint64_t size = fs::file_size(file, ec);
    if (ec || size > kLargest) return false;
    out.resize(static_cast<std::size_t>(size));
    std::ifstream in(file, std::ios::binary);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)));
}

template <typename F>
void in_parallel(std::size_t count, const F& work) {
    std::atomic<std::size_t> next{0};
    const auto run = [&] {
        for (std::size_t i = next++; i < count; i = next++) work(i);
    };
    std::vector<std::thread> threads;
    const std::size_t wanted = std::min<std::size_t>(count, std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    for (std::size_t i = 1; i < wanted; ++i) threads.emplace_back(run);
    run();
    for (auto& t : threads) t.join();
}

// ---------------------------------------------------------------- making a patch

constexpr int kSeed = 8;        // the bytes a place in the base is looked up by
constexpr int kSeedStep = 4;    // every how many bytes of the base there is one
constexpr int kLook = 64;       // how far a candidate is compared
constexpr int kGood = 20;       // the score of one worth taking
constexpr int kTries = 16;      // candidates looked at, the nearest to where the code should be
constexpr std::size_t kStrand = 8; // blocks found one after another, each starting from where the last one was

std::uint32_t seed_of(const std::uint8_t* p) {
    std::uint64_t v = 0;
    std::memcpy(&v, p, kSeed);
    return static_cast<std::uint32_t>((v * 0x9E3779B97F4A7C15ull) >> 42);
}

class Finder {
public:
    Finder(const Bytes& base, const Bytes& target) : base_(base), target_(target), first_((1u << 22) + 2) {
        const std::size_t places = base.size() < kSeed ? 0 : (base.size() - kSeed) / kSeedStep + 1;
        for (std::size_t i = 0; i < places; ++i) ++first_[seed_of(&base[i * kSeedStep]) + 2];
        for (std::size_t i = 2; i < first_.size(); ++i) first_[i] += first_[i - 1];
        places_.resize(places);
        for (std::size_t i = 0; i < places; ++i) places_[first_[seed_of(&base[i * kSeedStep]) + 1]++] = static_cast<std::uint32_t>(i);
    }

    std::array<Bytes, kParts> block(std::size_t begin, std::size_t end, std::int64_t& shift) const {
        std::array<Bytes, kParts> out;
        std::int64_t last = 0;
        std::size_t i = begin;
        const auto write = [&](std::size_t upto, std::size_t count) {
            number(out[NewLengths], upto - i);
            number(out[ChangedLengths], count);
            // Places are told from the block's start, as the rebuild counts them.
            const std::int64_t place = count == 0 ? last : shift + static_cast<std::int64_t>(begin);
            const std::int64_t step = place - last;
            number(out[Steps], step < 0 ? static_cast<std::uint64_t>(-(step + 1)) * 2 + 1 : static_cast<std::uint64_t>(step) * 2);
            last = place;
            out[NewBytes].insert(out[NewBytes].end(), target_.begin() + static_cast<std::ptrdiff_t>(i), target_.begin() + static_cast<std::ptrdiff_t>(upto));
            for (std::size_t k = 0; k < count; ++k)
                out[Differences].push_back(static_cast<std::uint8_t>(target_[upto + k] - base_[static_cast<std::size_t>(static_cast<std::int64_t>(upto + k) + shift)]));
            i = upto + count;
        };
        while (i < end) {
            std::int64_t from = -1;
            std::size_t at = i;
            for (; at < end; ++at) {
                from = best(at, end, shift);
                if (from >= 0) break;
            }
            if (from < 0) {
                write(end, 0);
                break;
            }
            while (at > i && from > 0 && target_[at - 1] == base_[static_cast<std::size_t>(from - 1)]) --at, --from;
            shift = from - static_cast<std::int64_t>(at);
            write(at, extent(at, end, from));
        }
        return out;
    }

private:
    static void number(Bytes& out, std::uint64_t v) {
        for (; v > 127; v >>= 7) out.push_back(static_cast<std::uint8_t>(v | 128));
        out.push_back(static_cast<std::uint8_t>(v));
    }

    // How alike the bytes at both places are: one for each equal, two less for each that is not.
    int score(std::size_t at, std::size_t end, std::int64_t from) const {
        int now = 0, top = 0;
        for (std::size_t k = 0; k < kLook && at + k < end && static_cast<std::size_t>(from) + k < base_.size(); ++k) {
            now += target_[at + k] == base_[static_cast<std::size_t>(from) + k] ? 1 : -2;
            top = std::max(top, now);
            if (now < top - 24) break;
        }
        return top;
    }

    // Where in the base the bytes at `at` come from, -1 for nowhere: where the code before them did, or near there.
    std::int64_t best(std::size_t at, std::size_t end, std::int64_t shift) const {
        const std::int64_t expected = static_cast<std::int64_t>(at) + shift;
        std::int64_t found = -1;
        int top = 0;
        if (expected >= 0 && expected < static_cast<std::int64_t>(base_.size())) {
            top = score(at, end, expected);
            found = expected;
        }
        if (top < 24 && at + kSeed <= target_.size()) {
            const std::uint32_t seed = seed_of(&target_[at]);
            const auto low = places_.begin() + static_cast<std::ptrdiff_t>(first_[seed]), high = places_.begin() + static_cast<std::ptrdiff_t>(first_[seed + 1]);
            auto right = std::lower_bound(low, high, static_cast<std::uint32_t>(std::max<std::int64_t>(0, expected) / kSeedStep));
            auto left = right;
            for (int t = 0; t < kTries && top < 60; ++t) {
                const bool has_left = left > low, has_right = right < high;
                if (!has_left && !has_right) break;
                const bool go_left = has_left && (!has_right || expected - std::int64_t{*(left - 1)} * kSeedStep <= std::int64_t{*right} * kSeedStep - expected);
                const std::int64_t place = std::int64_t{go_left ? *--left : *right++} * kSeedStep;
                const int s = score(at, end, place);
                if (s > top + 8) {
                    top = s;
                    found = place;
                }
            }
        }
        return top >= kGood ? found : -1;
    }

    // How many bytes from there on are worth telling as differences.
    std::size_t extent(std::size_t at, std::size_t end, std::int64_t from) const {
        std::int64_t now = 0, top = 0;
        std::size_t length = 0;
        for (std::size_t k = 0; at + k < end && static_cast<std::size_t>(from) + k < base_.size(); ++k) {
            now += target_[at + k] == base_[static_cast<std::size_t>(from) + k] ? 1 : -2;
            if (now > top) {
                top = now;
                length = k + 1;
            }
            if (now < top - 40) break;
        }
        return length;
    }

    const Bytes& base_;
    const Bytes& target_;
    std::vector<std::uint32_t> first_, places_;
};

} // namespace

bool read_info(const fs::path& patch, Info& info) {
    std::error_code ec;
    const std::uint64_t size = fs::file_size(patch, ec);
    if (ec) return false;
    std::ifstream in(patch, std::ios::binary);
    const auto h = read_header(in, size);
    if (!h) return false;
    char id[17];
    std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(h->id));
    info = {id, h->size, h->base_size};
    return true;
}

static std::string rebuild(const fs::path& base_file, const fs::path& patch, const fs::path& out, const std::function<void(double)>& progress) {
    std::error_code ec;
    const std::uint64_t patch_size = fs::file_size(patch, ec);
    std::ifstream in(patch, std::ios::binary);
    const auto h = read_header(in, ec ? 0 : patch_size);
    if (!h) return "the file with its changes is damaged";
    if (fs::file_size(base_file, ec) != h->base_size || ec) return "the game's own code is missing or is another version's";
    fs::create_directories(out.parent_path(), ec);
    const auto space = fs::space(out.parent_path(), ec);
    if (!ec && space.available < h->size + (16u << 20))
        return "it needs " + std::to_string((h->size >> 20) + 16) + " MB free on the drive with MHForever's data";
    Bytes base;
    if (!read_file(base_file, base)) return "the game's own code could not be read";

    // A name of its own, so that two of them never write the same file.
    fs::path partial = out;
    partial += ".part" + std::to_string(std::random_device{}());
    std::ofstream file(partial, std::ios::binary | std::ios::trunc);
    if (!file) return "its file could not be written";
    std::mutex reading, writing;
    std::atomic<int> problem{0}; // 1 damaged, 2 not written, 3 no memory
    std::size_t finished = 0; // `writing` held
    const auto rebuild_at = [&](std::size_t i) {
        if (problem != 0) return;
        const Entry& e = h->entries[i];
        std::array<Bytes, kParts> stored, parts;
        {
            std::lock_guard lock(reading);
            in.seekg(static_cast<std::streamoff>(e.at));
            for (std::size_t k = 0; k < kParts; ++k) {
                stored[k].resize(e.stored[k]);
                if (!in.read(reinterpret_cast<char*>(stored[k].data()), e.stored[k])) problem = 1;
            }
        }
        for (std::size_t k = 0; k < kParts && problem == 0; ++k) {
            if (e.stored[k] == e.unpacked[k]) {
                parts[k] = std::move(stored[k]);
                continue;
            }
            parts[k].resize(e.unpacked[k]);
            const int got = stbi_zlib_decode_buffer(reinterpret_cast<char*>(parts[k].data()), static_cast<int>(e.unpacked[k]),
                                                    reinterpret_cast<const char*>(stored[k].data()), static_cast<int>(e.stored[k]));
            if (got != static_cast<int>(e.unpacked[k])) problem = 1;
        }
        const std::uint64_t at = std::uint64_t{i} * kBlock;
        Bytes block(static_cast<std::size_t>(std::min<std::uint64_t>(kBlock, h->size - at)));
        if (problem == 0 && !rebuild_block(e, parts, base, block)) problem = 1;
        if (problem != 0) return;
        std::lock_guard lock(writing);
        file.seekp(static_cast<std::streamoff>(at));
        if (!file.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(block.size()))) problem = 2;
        if (progress) progress(static_cast<double>(++finished) / static_cast<double>(h->entries.size()));
    };
    in_parallel(h->entries.size(), [&](std::size_t i) {
        try {
            rebuild_at(i);
        } catch (const std::bad_alloc&) {
            problem = 3;
        }
    });
    file.close();
    if (!file && problem == 0) problem = 2;
    if (problem == 0) {
        fs::rename(partial, out, ec);
        if (ec) problem = 2;
    }
    if (problem == 0) return {};
    fs::remove(partial, ec);
    if (problem == 3) throw std::bad_alloc();
    return problem == 1 ? "the game's own code, or the file with its changes, is damaged" : "its file could not be written";
}

std::string apply(const fs::path& base, const fs::path& patch, const fs::path& out, const std::function<void(double)>& progress) try {
    return rebuild(base, patch, out, progress);
} catch (const std::bad_alloc&) {
    return "there is not enough free memory";
}

std::vector<std::uint8_t> make(const Bytes& base, const Bytes& target) {
    const std::size_t count = (target.size() + kBlock - 1) / kBlock;
    const Finder finder(base, target);
    std::vector<std::array<Bytes, kParts>> blocks(count);
    in_parallel((count + kStrand - 1) / kStrand, [&](std::size_t strand) {
        // The code of both is in the same order, so a strand starts as far into one as into the other.
        const std::size_t start = strand * kStrand * kBlock;
        std::int64_t shift = static_cast<std::int64_t>(static_cast<double>(start) / static_cast<double>(std::max<std::size_t>(1, target.size())) *
                                                       static_cast<double>(base.size())) - static_cast<std::int64_t>(start);
        for (std::size_t i = strand * kStrand; i < std::min(count, (strand + 1) * kStrand); ++i)
            blocks[i] = finder.block(i * kBlock, std::min(target.size(), (i + 1) * kBlock), shift);
    });
    Bytes out(kMagic, kMagic + sizeof kMagic);
    put<std::uint64_t>(out, base.size());
    put<std::uint64_t>(out, target.size());
    put<std::uint32_t>(out, kBlock);
    put<std::uint32_t>(out, static_cast<std::uint32_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = i * kBlock;
        put<std::uint64_t>(out, XXH3_64bits(target.data() + at, std::min<std::size_t>(kBlock, target.size() - at)));
        for (const Bytes& part : blocks[i]) {
            put<std::uint32_t>(out, static_cast<std::uint32_t>(part.size()));
            put<std::uint32_t>(out, static_cast<std::uint32_t>(part.size()));
        }
    }
    for (const auto& block : blocks)
        for (const Bytes& part : block) out.insert(out.end(), part.begin(), part.end());
    return out;
}

std::string make(const fs::path& base_file, const fs::path& target_file, const fs::path& patch) {
    Bytes base, target;
    if (!read_file(base_file, base) || !read_file(target_file, target)) return "could not read the libraries";
    const Bytes out = make(base, target);
    std::ofstream file(patch, std::ios::binary | std::ios::trunc);
    if (!file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()))) return "could not write the patch";
    return {};
}

} // namespace mhf::ctr::code_patch

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
