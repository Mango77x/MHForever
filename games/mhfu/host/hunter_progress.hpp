#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace mhf::mhfu::progress {

inline constexpr std::size_t character_size = 0x6b100;
inline constexpr unsigned award_count = 48;
inline constexpr unsigned quest_count = 450;
inline constexpr unsigned monster_slots = 90;

// Deliberately only the EU candidate layout for live collection. A caller must
// establish the executable identity and a verified stable character lifecycle
// boundary before providing the bytes. This API never resolves guest addresses.
enum class Layout { Unsupported, Eu101Candidate };
enum class Boundary { Unknown, StableLoadedCharacter };

struct MonsterRecord {
    unsigned id{};
    std::uint16_t kills{}, captures{}, min_size{}, max_size{};
    bool operator==(const MonsterRecord &) const = default;
};

struct Snapshot {
    unsigned hunter_rank{1};
    std::uint32_t play_seconds{};
    std::vector<unsigned> awards;
    std::vector<unsigned> quests;
    std::vector<MonsterRecord> monsters;
    bool operator==(const Snapshot &) const = default;
};

// The same rules are used by the memory reader and the wire validator.
[[nodiscard]] bool is_mapped_quest(unsigned id);
[[nodiscard]] unsigned hunter_rank_for(std::span<const unsigned> quests);

// Pure reader of a caller-owned plaintext character block. No names, raw
// bytes, memory addresses, save files, or credentials are returned. This
// is not a detector of whether a character is currently loaded.
[[nodiscard]] std::optional<Snapshot> read_character(
    std::span<const std::uint8_t> bytes, Layout layout, Boundary boundary);

} // namespace mhf::mhfu::progress
