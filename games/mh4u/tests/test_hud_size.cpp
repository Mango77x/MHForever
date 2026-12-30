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
    MHF_CHECK(Size::corner(100, 300, 100, 140) == Corner::None);
    return mhf::test::finish("mh4u hud size");
}
