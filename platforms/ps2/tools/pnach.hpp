#pragma once

// Patches of a PlayStation 2 game's memory in the format of PCSX2 (.pnach): what most changes to the console's games are
// published as. Read from its documentation, https://pcsx2.net/docs/advanced/writing-patches.
//
//   [Group\Name]                          a change of its own, to have on or off; without groups, the file is one
//   author=..., description=...
//   patch=<when>,EE,<address>,<type>,<data>   types: byte, short, word, double, their big-endian ones (beshort...), bytes,
//                                             and extended, the codes of the console's cheat devices
//   dpatch=0,<patterns>,<changes>,<offset>,<value>,...   a change wherever the code has these instructions

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::ps2 {

struct Patch {
    enum class Type : std::uint8_t { Bytes, Extended };
    bool at_start{}, each_frame{};
    Type type{};
    std::uint32_t address{};
    std::uint32_t data{};            // Extended
    std::vector<std::uint8_t> bytes; // Bytes, in the order they go to memory
};

// Instructions to look for and what to put in their place, by their distance in bytes from the first.
struct PatternPatch {
    struct Word {
        std::uint32_t offset{}, value{};
    };
    std::vector<Word> pattern, change;
};

struct PatchGroup {
    std::string name; // empty: the lines before any group
    std::string author, description;
    std::vector<Patch> patches;
    std::vector<PatternPatch> patterns;
    std::vector<std::string> lines; // as they are in the file, to write it apart
    unsigned unused = 0;            // lines that cannot be used: for the console's other processor, or damaged

    [[nodiscard]] bool empty() const noexcept { return patches.empty() && patterns.empty(); }
};

[[nodiscard]] std::vector<PatchGroup> read_pnach(std::string_view text);

// What PCSX2 tells a game's program by, which the names of these files have: SLPM-66280_0123ABCD.pnach.
[[nodiscard]] std::uint32_t pnach_crc(std::span<const std::uint8_t> program);
// The one in a file's name (without folders). 0: it says none.
[[nodiscard]] std::uint32_t pnach_crc_in_name(std::string_view name);

// The console's memory, for patches: they are applied to it whenever their time comes.
class PatchedMemory {
public:
    explicit PatchedMemory(std::span<std::uint8_t> memory) : memory_(memory) {}

    void apply(const std::vector<Patch>& patches, bool start);
    // Where a pattern is in [first, last), changed.
    void apply(const PatternPatch& pattern, std::uint32_t first, std::uint32_t last);

    // The addresses whose bytes became others since the last call.
    [[nodiscard]] std::vector<std::uint32_t> take_changed();

private:
    [[nodiscard]] bool holds(std::uint32_t address, std::uint32_t size) const noexcept;
    [[nodiscard]] std::uint32_t read(std::uint32_t address, unsigned size) const noexcept; // 1, 2 or 4 bytes; 0 outside
    void write(std::uint32_t address, std::uint32_t value, unsigned size);
    void write(std::uint32_t address, std::span<const std::uint8_t> bytes);
    // Runs the code at `at`; returns the number of lines it took, and how many commands to leave out after it.
    std::size_t extended(const std::vector<const Patch*>& lines, std::size_t at, std::uint32_t& skip);

    std::span<std::uint8_t> memory_;
    std::vector<std::uint32_t> changed_;
};

} // namespace mhf::ps2
