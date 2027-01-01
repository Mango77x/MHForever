// Tests what the wikis call a monster's weakness (games/shared/monster_weakness.hpp).

#include "../../shared/monster_weakness.hpp"

#include "check.hpp"

using mhf::games::weaknesses;
using Names = std::vector<std::string_view>;
using Rows = std::vector<std::uint8_t>;

int main() {
    // Cutting, impact, shots, fire, water, ice, thunder, dragon, then two bytes that do not count.
    MHF_CHECK(weaknesses(Rows{90, 80, 70, 0, 15, 15, 20, 35, 100, 100}) == Names{"dragon"});
    // All the parts count, not the best one.
    MHF_CHECK((weaknesses(Rows{90, 80, 70, 30, 0, 0, 20, 0, 0, 0, 50, 50, 50, 0, 0, 0, 20, 0, 0, 0}) == Names{"thunder"}));
    // Two when the second does nine tenths as much; none when more do.
    MHF_CHECK((weaknesses(Rows{50, 50, 50, 27, 0, 0, 30, 26, 0, 0}) == Names{"fire", "thunder"}));
    MHF_CHECK(weaknesses(Rows{50, 50, 50, 30, 30, 30, 0, 0, 0, 0}).empty());
    // Rows that are no part, that fill the table, and what comes after the table.
    MHF_CHECK(weaknesses(Rows{0, 0, 0, 90, 0, 0, 0, 0, 0, 0, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100,
                              100, 100, 100, 0, 0, 100, 0, 0, 0, 0, 50, 50, 50, 0, 20, 0, 0, 0, 0, 0,
                              1, 0, 0, 255, 200, 0, 0, 0, 0, 0, 50, 50, 50, 90, 0, 0, 0, 0, 0, 0}) == Names{"water"});
    // A small monster that takes everything from weapons but not from the elements keeps its row.
    MHF_CHECK(weaknesses(Rows{100, 100, 100, 50, 10, 10, 10, 10, 0, 100}) == Names{"fire"});
    // Freedom 1's: a byte before, and no ice.
    MHF_CHECK(weaknesses(Rows{100, 90, 80, 70, 0, 15, 20, 35}, {.size = 8, .first = 1, .ice = false}) == Names{"dragon"});
    MHF_CHECK(weaknesses({}).empty() && weaknesses(Rows{90, 80, 70}).empty());
    return mhf::test::finish("test_monster_weakness");
}
