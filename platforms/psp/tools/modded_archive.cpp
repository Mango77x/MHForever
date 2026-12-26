#include "modded_archive.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>

namespace mhf::mhfu {

namespace {

constexpr std::uint64_t kBlock = DataBin::kBlockSize;

// How far the bytes are from evenly spread, in standard deviations of a chi-squared test. Scrambled data is even.
double unevenness(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 256) return 0.0;
    std::array<double, 256> counts{};
    for (const std::uint8_t b : bytes) counts[b] += 1.0;
    const double expected = static_cast<double>(bytes.size()) / 256.0;
    double sum = 0.0;
    for (const double c : counts) sum += (c - expected) * (c - expected) / expected;
    return (sum - 255.0) / 22.6;
}

} // namespace

std::optional<ModdedArchive> ModdedArchive::open(DataBin::Reader reader, std::uint64_t size, std::uint64_t end,
                                                 const std::vector<SubstitutionTable>& candidates,
                                                 const std::map<std::uint32_t, std::filesystem::path>& files,
                                                 std::vector<std::string>& problems) {
    auto archive = DataBin::open(reader, size, candidates);
    if (!archive) {
        problems.emplace_back("the game's archive cannot be read");
        return std::nullopt;
    }
    ModdedArchive out(std::move(*archive), std::move(reader), size);
    std::vector<std::uint32_t> header = out.archive_.header();
    const std::vector<FileEntry>& originals = out.archive_.files();
    const std::size_t count = originals.size();
    const auto span_of = [&](std::size_t id) { return header[id + 1] - header[id]; };
    std::vector<std::size_t> pair(count, 0); // where each file's exact size is in the header; 0: it has none
    for (std::size_t i = 0; i < out.archive_.sized_files().size(); ++i) {
        pair[out.archive_.sized_files()[i]] = count + 1 + i * 2 + 1;
    }

    std::map<std::uint32_t, Region> changed;
    std::vector<bool> moves(count, false);
    for (const auto& [id, path] : files) {
        const std::string name = "file " + std::to_string(id);
        std::error_code ec;
        const std::uint64_t bytes = std::filesystem::file_size(path, ec);
        if (id >= count || span_of(id) == 0) {
            problems.push_back(name + ": the game has no such file");
        } else if (ec || bytes == 0 || bytes > std::numeric_limits<std::uint32_t>::max() / 2) {
            problems.push_back(name + ": the new file cannot be read");
        } else if (!out.takes_overlay(id, path)) {
            problems.push_back(name + ": it holds the game's code, and the new file is not another version of it");
        } else {
            Region region;
            region.id = id;
            region.file = path;
            region.file_size = bytes;
            region.blocks = static_cast<std::uint32_t>((bytes + kBlock - 1) / kBlock);
            moves[id] = region.blocks > span_of(id);
            changed.emplace(id, std::move(region));
        }
    }
    if (changed.empty()) return std::nullopt;

    // A file without a pair ends where the next one starts, so both go together, whichever of them moves.
    for (std::size_t id = 0; id + 1 < count; ++id) {
        if (moves[id] && pair[id] == 0) moves[id + 1] = true;
    }
    for (std::size_t id = count; id-- > 1;) {
        if (moves[id] && pair[id - 1] == 0) moves[id - 1] = true;
    }

    std::uint64_t next = std::max((end + kBlock - 1) / kBlock, size / kBlock);
    const std::vector<std::uint32_t> before = header;
    for (std::uint32_t id = 0; id < count; ++id) {
        const auto it = changed.find(id);
        const std::uint32_t span = before[id + 1] - before[id];
        if (it == changed.end() && !moves[id]) continue;
        Region region;
        if (it != changed.end()) {
            region = it->second;
            if (pair[id] != 0) header[pair[id]] = static_cast<std::uint32_t>(region.file_size);
        } else {
            region.id = id;
            region.blocks = span;
        }
        if (moves[id]) {
            region.first_block = static_cast<std::uint32_t>(next);
            header[id] = region.first_block;
            next += region.blocks;
        } else {
            region.first_block = before[id];
            region.blocks = span; // the rest of a shorter file's blocks read as zeros
        }
        if (region.blocks != 0) out.regions_.push_back(std::move(region));
    }
    if (moves[count - 1]) header[count] = static_cast<std::uint32_t>(next);
    out.size_ = std::find(moves.begin(), moves.end(), true) != moves.end() ? next * kBlock : size;
    out.replaced_ = changed.size();
    std::sort(out.regions_.begin(), out.regions_.end(),
              [](const Region& a, const Region& b) { return a.first_block < b.first_block; });

    out.header_.resize(header.size() * 4);
    for (std::size_t i = 0; i < header.size(); ++i) {
        for (std::size_t b = 0; b < 4; ++b) out.header_[i * 4 + b] = static_cast<std::uint8_t>(header[i] >> (8 * b));
    }
    if (out.archive_.table()) scramble(out.header_, *out.archive_.table(), 0);
    return out;
}

bool ModdedArchive::takes_overlay(std::uint32_t id, const std::filesystem::path& file) {
    constexpr auto kSize = static_cast<std::uint32_t>(OverlayHeader::kSize);
    const auto original = parse_overlay_header(archive_.read(id, kSize));
    if (!original) return true;
    std::vector<std::uint8_t> start(kSize, 0);
    std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(start.data()), kSize);
    const auto changed = parse_overlay_header(start);
    if (!changed || changed->overlay_id != original->overlay_id || changed->load_address != original->load_address) return false;
    overlays_.push_back({*original, archive_.read(id, original->file_size())});
    return true;
}

bool ModdedArchive::stored_plain(std::uint32_t id) const {
    const FileEntry& entry = archive_.files()[id];
    if (!archive_.table() || entry.size == 0) return true;
    const std::uint32_t wanted = std::min<std::uint32_t>(entry.size, 32u * 1024u);
    auto bytes = reader_(static_cast<std::uint64_t>(entry.first_block) * kBlock, (wanted + 3u) & ~3u);
    auto decoded = bytes;
    unscramble(decoded, *archive_.table(), entry.first_block);
    // A file's last block may be filled with plain zeros, whichever way the file itself is stored.
    std::size_t used = std::min<std::size_t>(bytes.size(), wanted);
    while (used > 0 && bytes[used - 1] == 0) --used;
    const double as_stored = unevenness(std::span(bytes).first(used));
    return as_stored > 5.0 && as_stored > unevenness(std::span(decoded).first(used));
}

void ModdedArchive::read_region(Region& region, std::uint64_t offset, std::span<std::uint8_t> out) {
    // Whole words, as the scrambling works on them.
    const std::uint64_t start = offset & ~std::uint64_t{3};
    const std::size_t lead = static_cast<std::size_t>(offset - start);
    const std::size_t length = (lead + out.size() + 3) & ~std::size_t{3};
    std::vector<std::uint8_t> bytes(length, 0);
    const FileEntry& original = archive_.files()[region.id];
    if (!region.plain) region.plain = stored_plain(region.id);
    if (!region.file.empty()) {
        if (start < region.file_size) {
            std::ifstream in(region.file, std::ios::binary);
            in.seekg(static_cast<std::streamoff>(start));
            in.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(std::min<std::uint64_t>(length, region.file_size - start)));
        }
    } else {
        bytes = reader_(static_cast<std::uint64_t>(original.first_block) * kBlock + start, length);
        bytes.resize(length, 0);
        if (!*region.plain) unscramble(bytes, *archive_.table(), original.first_block, start / 4);
    }
    if (!*region.plain) scramble(bytes, *archive_.table(), region.first_block, start / 4);
    std::memcpy(out.data(), bytes.data() + lead, out.size());
}

std::vector<std::uint8_t> ModdedArchive::read(std::uint64_t offset, std::size_t size) {
    std::vector<std::uint8_t> out(size, 0);
    for (std::size_t done = 0; done < size;) {
        const std::uint64_t at = offset + done;
        std::uint64_t part = size - done;
        if (at < header_.size()) {
            part = std::min<std::uint64_t>(part, header_.size() - at);
            std::memcpy(out.data() + done, header_.data() + at, static_cast<std::size_t>(part));
        } else {
            const auto after = std::upper_bound(regions_.begin(), regions_.end(), at / kBlock,
                                                [](std::uint64_t block, const Region& r) { return block < r.first_block; });
            const std::uint64_t next = after != regions_.end() ? after->first_block * kBlock
                                                               : std::numeric_limits<std::uint64_t>::max();
            Region* region = after != regions_.begin() ? &*std::prev(after) : nullptr;
            if (region && at < (static_cast<std::uint64_t>(region->first_block) + region->blocks) * kBlock) {
                const std::uint64_t inside = at - region->first_block * kBlock;
                part = std::min<std::uint64_t>(part, region->blocks * kBlock - inside);
                read_region(*region, inside, std::span(out).subspan(done, static_cast<std::size_t>(part)));
            } else {
                part = std::min(part, next - at);
                if (at < original_size_) {
                    part = std::min(part, original_size_ - at);
                    const auto bytes = reader_(at, static_cast<std::size_t>(part));
                    std::memcpy(out.data() + done, bytes.data(), std::min<std::size_t>(bytes.size(), static_cast<std::size_t>(part)));
                }
            }
        }
        done += static_cast<std::size_t>(part);
    }
    return out;
}

} // namespace mhf::mhfu
