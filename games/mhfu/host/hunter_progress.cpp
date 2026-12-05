#include "hunter_progress.hpp"

#include <algorithm>
#include <array>

namespace mhf::mhfu::progress {
namespace {

struct QuestRun { unsigned first, count, width; };
constexpr std::array<QuestRun, 24> quest_runs{{
    {1,10,10}, {101,9,9}, {1001,22,22}, {1101,26,26}, {1201,20,20},
    {2001,13,15}, {2101,27,30}, {2201,36,40}, {3001,25,30}, {3101,27,30},
    {3201,33,40}, {4001,7,7}, {10001,5,5}, {10101,18,18}, {10201,18,18},
    {10301,19,20}, {10401,18,20}, {10501,11,15}, {11001,14,20}, {11101,19,25},
    {11201,26,30}, {20001,18,18}, {21001,23,30}, {22001,6,6},
}};
constexpr std::array<unsigned, 8> urgent_ids{1104,1201,1218,2120,2201,3009,3103,3228};
constexpr std::size_t quest_offset = 0x3f88;
constexpr std::size_t award_offset = 0x67400;

constexpr bool valid_quest_table() {
    unsigned bits = 0, count = 0;
    for (const auto &run : quest_runs) {
        if (run.count > run.width) return false;
        bits += run.width;
        count += run.count;
    }
    return bits <= 64 * 8 && count == quest_count;
}
static_assert(valid_quest_table());
static_assert(award_offset + award_count / 8 <= character_size);
static_assert(0x4248 + monster_slots * 2 <= character_size);

std::uint16_t u16(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned>(bytes[at]) |
           (static_cast<unsigned>(bytes[at + 1]) << 8));
}

std::uint32_t u32(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint32_t>(u16(bytes, at)) |
           (static_cast<std::uint32_t>(u16(bytes, at + 2)) << 16);
}

bool flag(std::span<const std::uint8_t> bytes, std::size_t at, unsigned bit) {
    return (bytes[at + bit / 8] & (1u << (bit % 8))) != 0;
}

} // namespace

bool is_mapped_quest(unsigned id) {
    return std::any_of(quest_runs.begin(), quest_runs.end(), [id](const QuestRun &run) {
        return id >= run.first && id - run.first < run.count;
    });
}

unsigned hunter_rank_for(std::span<const unsigned> quests) {
    unsigned rank = 1;
    for (std::size_t i = 0; i < urgent_ids.size(); ++i) {
        if (std::find(quests.begin(), quests.end(), urgent_ids[i]) != quests.end())
            rank = static_cast<unsigned>(i) + 2;
    }
    return rank;
}

std::optional<Snapshot> read_character(std::span<const std::uint8_t> bytes,
                                      Layout layout, Boundary boundary) {
    if (layout != Layout::Eu101Candidate || boundary != Boundary::StableLoadedCharacter ||
        bytes.size() != character_size) return std::nullopt;
    // These are rejection checks, not proof of identity or liveness.
    if (u16(bytes, 0) == 0 || bytes[0x12] != 1 || bytes[0x13] > 1) return std::nullopt;

    Snapshot result;
    result.play_seconds = u32(bytes, 0x3fc8);
    for (unsigned id = 0; id < award_count; ++id) {
        if (flag(bytes, award_offset, id)) result.awards.push_back(id);
    }
    unsigned bit = 0;
    for (const auto &run : quest_runs) {
        for (unsigned i = 0; i < run.count; ++i) {
            if (flag(bytes, quest_offset, bit + i)) result.quests.push_back(run.first + i);
        }
        bit += run.width;
    }
    result.hunter_rank = hunter_rank_for(result.quests);
    for (unsigned id = 1; id < monster_slots; ++id) {
        const auto displacement = static_cast<std::size_t>(id) * 2;
        MonsterRecord row{id, u16(bytes, 0x4248 + displacement), u16(bytes, 0x402c + displacement),
                          u16(bytes, 0x4194 + displacement), u16(bytes, 0x40e0 + displacement)};
        if (row.kills || row.captures || row.min_size || row.max_size) result.monsters.push_back(row);
    }
    return result;
}

} // namespace mhf::mhfu::progress
