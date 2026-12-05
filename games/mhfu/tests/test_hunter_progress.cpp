#include "hunter_progress.hpp"
#include "check.hpp"

#include <cstdint>
#include <vector>

using namespace mhf::mhfu::progress;

int main() {
    std::vector<std::uint8_t> bytes(character_size);
    const auto read = [&] { return read_character(bytes, Layout::Eu101Candidate, Boundary::StableLoadedCharacter); };
    MHF_CHECK(!read());
    bytes[0] = 65;
    bytes[0x12] = 1;
    MHF_CHECK(!read_character(bytes, Layout::Unsupported, Boundary::StableLoadedCharacter));
    MHF_CHECK(!read_character(bytes, Layout::Eu101Candidate, Boundary::Unknown));
    MHF_CHECK(!read_character(std::span<const std::uint8_t>(bytes).first(character_size - 1),
                              Layout::Eu101Candidate, Boundary::StableLoadedCharacter));
    const auto empty = read();
    MHF_CHECK(empty.has_value());
    if (!empty) return mhf::test::finish("test_mhfu_hunter_progress");
    MHF_CHECK(empty->hunter_rank == 1 && empty->awards.empty() && empty->quests.empty());
    MHF_CHECK(empty->monsters.empty() && empty->play_seconds == 0);

    const auto mark = [&](std::size_t at, unsigned bit) {
        bytes[at + bit / 8] |= static_cast<std::uint8_t>(1u << (bit % 8));
    };
    for (unsigned bit : {0u, 7u, 32u, 47u, 48u, 63u}) mark(0x67400, bit);
    for (unsigned bit : {0u, 44u, 100u, 102u}) mark(0x3f88, bit);
    const auto put16 = [&](std::size_t at, unsigned value) {
        bytes[at] = static_cast<std::uint8_t>(value & 0xffu);
        bytes[at + 1] = static_cast<std::uint8_t>(value >> 8);
    };
    put16(0x3fc8, 76543u & 0xffffu);
    put16(0x3fca, 76543u >> 16);
    put16(0x4248, 999); // ID zero must not be emitted.
    put16(0x4248 + 4, 300);
    put16(0x402c + 4, 8);
    put16(0x4194 + 4, 82);
    put16(0x40e0 + 4, 119);
    const auto before = bytes;
    const auto snapshot = read();
    MHF_CHECK(snapshot.has_value());
    if (!snapshot) return mhf::test::finish("test_mhfu_hunter_progress");
    MHF_CHECK((snapshot->awards == std::vector<unsigned>{0, 7, 32, 47}));
    MHF_CHECK((snapshot->quests == std::vector<unsigned>{1, 1104, 2101}));
    MHF_CHECK(snapshot->hunter_rank == 2);
    MHF_CHECK(snapshot->play_seconds == 76543);
    MHF_CHECK((snapshot->monsters == std::vector<MonsterRecord>{{2, 300, 8, 82, 119}}));
    MHF_CHECK(read() == snapshot);
    MHF_CHECK(bytes == before);
    bytes[0x13] = 2;
    MHF_CHECK(!read());
    return mhf::test::finish("test_mhfu_hunter_progress");
}
