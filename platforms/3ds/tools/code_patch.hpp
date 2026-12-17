#pragma once

// A game's update is other recompiled code, a library of its own (some 370 MB) that is mostly the cartridge's with its
// addresses moved. A code patch holds only the difference, about half of what the library takes compressed, and
// rebuilds it exactly from the cartridge's library: docs/15-mh4u-plan.md, section 8.
//
// The file: "MHFCODE1", the two libraries' sizes, the size of a block and their number; then each block's entry (the
// XXH3 of its bytes, and for each of its five parts the size stored and the size unpacked), and the blocks' parts in
// order. A part is stored as it is when both sizes agree, else as a zlib stream. The parts of a block: the lengths of
// new bytes, the lengths of changed ones and the steps between their places in the cartridge's library (all three
// LEB128, the steps zigzag), then the new bytes, and the changed ones as differences. Blocks do not depend on each
// other, so they are rebuilt in parallel, each checked against its hash.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace mhf::ctr::code_patch {

// What a patch rebuilds: `id` names its result (it changes with any byte of it), `size` is the library's size.
struct Info {
    std::string id; // 16 hexadecimal digits
    std::uint64_t size = 0;
    std::uint64_t base_size = 0;
};

// Reads a patch's header. False when the file is not a whole patch.
bool read_info(const std::filesystem::path& patch, Info& info);

// Rebuilds the library into `out`, which appears there only once it is whole and checked. `progress` gets 0 to 1, from
// any thread but one call at a time. Returns "" or what went wrong, in words for the player.
std::string apply(const std::filesystem::path& base, const std::filesystem::path& patch, const std::filesystem::path& out,
                  const std::function<void(double)>& progress = {});

// Writes the patch that turns `base` into `target`, with its parts not compressed: scripts/package_release.py
// compresses them, since nothing here has a good compressor. Returns "" or what went wrong.
std::string make(const std::filesystem::path& base, const std::filesystem::path& target, const std::filesystem::path& patch);

// The same for bytes in memory.
std::vector<std::uint8_t> make(const std::vector<std::uint8_t>& base, const std::vector<std::uint8_t>& target);

} // namespace mhf::ctr::code_patch
