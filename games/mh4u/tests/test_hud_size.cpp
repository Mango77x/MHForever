// The corner each piece of the quest HUD shrinks to (hud_size.hpp), by boxes measured in 4 Ultimate and 3 Ultimate.

#include "../hud_size.hpp"

#include "check.hpp"

using Size = mhf::mh4u::HudSize;
using Corner = Size::Corner;

int main() {
    // The bars and their end: with 100 of health and stamina, then with 150.
    MHF_CHECK(Size::corner(46, 268, 2, 10) == Corner::TopLeft);
    MHF_CHECK(Size::corner(268, 282, 8, 14) == Corner::TopLeft);
    MHF_CHECK(Size::corner(46, 379, 2, 10) == Corner::TopLeft);
    MHF_CHECK(Size::corner(46, 379, 7, 15) == Corner::TopLeft);
    MHF_CHECK(Size::corner(379, 393, 2, 8) == Corner::TopLeft);
    MHF_CHECK(Size::corner(379, 393, 8, 14) == Corner::TopLeft);
    // The clock, the sword, a name.
    MHF_CHECK(Size::corner(2, 42, 2, 42) == Corner::TopLeft);
    MHF_CHECK(Size::corner(80, 125, 15, 26) == Corner::TopLeft);
    MHF_CHECK(Size::corner(3, 90, 45, 57) == Corner::TopLeft);
    // The map and its frame; the items; a message in the middle.
    MHF_CHECK(Size::corner(272, 400, 16, 144) == Corner::TopRight);
    MHF_CHECK(Size::corner(315, 400, 0, 36) == Corner::TopRight);
    MHF_CHECK(Size::corner(272, 386, 224, 238) == Corner::BottomRight);
    MHF_CHECK(Size::corner(269, 391, 177, 193) == Corner::BottomRight); // the ammunition
    MHF_CHECK(Size::corner(100, 300, 100, 140) == Corner::None);
    // 3 Ultimate's marks of what the hunter is under, below the name.
    MHF_CHECK(Size::corner(16, 133, 42, 55, true) == Corner::TopLeft);
    MHF_CHECK(Size::corner(121, 133, 42, 54, true) == Corner::TopLeft);
    // 3 Ultimate's bars with 150 of each, rounded up, and the "MAX" at their ends.
    MHF_CHECK(Size::corner(52, 361, 6, 16.2f, true) == Corner::TopLeft);
    MHF_CHECK(Size::corner(361, 383, 6, 16.2f, true) == Corner::TopLeft);
    MHF_CHECK(Size::corner(361, 399, -2, 12, true) == Corner::TopLeft);
    MHF_CHECK(Size::corner(361, 399, 8, 22, true) == Corner::TopLeft);
    // The arrows of its scope, from the top and from the right, and the marks over them; a bar's end in the same column.
    MHF_CHECK(Size::corner(188, 212, -4, 38, true) == Corner::None);
    MHF_CHECK(Size::corner(193, 205, -10, 2, true) == Corner::None);
    MHF_CHECK(Size::corner(190, 210, -11, -1, true) == Corner::None);
    MHF_CHECK(Size::corner(318, 404, 111, 129, true) == Corner::None);
    MHF_CHECK(Size::corner(189, 211, -2, 14, true) == Corner::TopLeft);
    // Its items stay at the bottom right, and a talk or a message where it is.
    MHF_CHECK(Size::corner(272, 386, 224, 238, true) == Corner::BottomRight);
    MHF_CHECK(Size::corner(2, 273, 182, 242, true) == Corner::None);
    MHF_CHECK(Size::corner(125, 275, 84, 118, true) == Corner::None);
    // 3 Ultimate's pieces stand in the world: rounding moves their corners apart (0.0008 measured near an area's centre).
    MHF_CHECK(Size::flat(170.1706f, 170.1706f, true));
    MHF_CHECK(Size::flat(170.1756f, 170.1706f, true));
    MHF_CHECK(Size::flat(170.1656f, 170.1706f, true));
    MHF_CHECK(!Size::flat(171.0f, 170.1706f, true));
    MHF_CHECK(Size::flat(1.0f, 1.0f, false));
    MHF_CHECK(!Size::flat(1.01f, 1.01f, false));
    return mhf::test::finish("mh4u hud size");
}
