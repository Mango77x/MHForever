// The corner each piece of the hunting HUD shrinks into (hud_size.hpp), by boxes measured in the Moga Woods.
#include "../hud_size.hpp"

#include "check.hpp"

using namespace mhf::mh3u_wiiu::hud;

int main() {
    const auto at = [](float left, float right, float top, float bottom) { return corner({left, right, top, bottom}); };
    // The clock, the weapon, the sharpness; the bars with 100 and with 150 of each, and "MAX".
    MHF_CHECK(at(34, 154, 12, 132) == Corner::TopLeft);
    MHF_CHECK(at(68, 124, 52, 88) == Corner::TopLeft);
    MHF_CHECK(at(142, 292, 68, 108) == Corner::TopLeft);
    MHF_CHECK(at(180, 913, 25, 55) == Corner::TopLeft);
    MHF_CHECK(at(913, 981, 50, 74) == Corner::TopLeft);
    MHF_CHECK(at(180, 1280, 25, 55) == Corner::TopLeft);
    MHF_CHECK(at(1280, 1420, 30, 100) == Corner::TopLeft);
    // The names: the hunter's, and the partners' below.
    MHF_CHECK(at(56, 78, 132, 238) == Corner::TopLeft);
    MHF_CHECK(at(80, 394, 226, 274) == Corner::TopLeft);
    MHF_CHECK(at(140, 288, 154, 178) == Corner::TopLeft);
    // The mark over the map, the map; the items, with their bar open too.
    MHF_CHECK(at(1772, 1862, 32, 122) == Corner::TopRight);
    MHF_CHECK(at(1526, 1862, 165, 501) == Corner::TopRight);
    MHF_CHECK(at(1558, 1818, 1003, 1045) == Corner::BottomRight);
    MHF_CHECK(at(1530, 1590, 1006, 1046) == Corner::BottomRight);
    // The arrows of a bowgun's scope, from the top and from the right, and the marks over them; a bar's end in the same column.
    MHF_CHECK(at(906, 1014, -18, 171) == Corner::None);
    MHF_CHECK(at(928, 982, -45, 9) == Corner::None);
    MHF_CHECK(at(1491, 1878, 500, 580) == Corner::None);
    MHF_CHECK(at(926, 994, 50, 74) == Corner::TopLeft);
    // A talk and a message in the middle stay.
    MHF_CHECK(at(60, 780, 880, 1050) == Corner::None);
    MHF_CHECK(at(600, 1320, 360, 480) == Corner::None);

    // A sprite: 90 pixels across at 1817, 76.8.
    Numbers n{};
    n[22] = -0.9059f, n[32] = 0.9f, n[35] = 1817.4f, n[37] = 0.9f, n[39] = 76.8f, n[48] = 1 / 960.0f, n[49] = -1 / 540.0f;
    MHF_CHECK(is_sprites(n));
    Box box;
    add_sprite(box, n, -50, -50, 50, 50);
    MHF_CHECK(std::fabs(box.left - 1772.4f) < 0.1f && std::fabs(box.bottom - 121.8f) < 0.1f);
    n[22] = -0.9766f;  // a name over a head
    MHF_CHECK(!is_sprites(n));

    // A vertex of a strip, before a camera at rest, and one of the world.
    Numbers c{};
    c[0] = 1.2063f, c[5] = 2.1445f, c[10] = -1.0f, c[11] = -16.0f, c[14] = -1.0f;
    Box strip;
    MHF_CHECK(add_vertex(strip, c, 0, 0, -170.17f));
    MHF_CHECK(std::fabs(strip.left - 960) < 0.1f && std::fabs(strip.top - 540) < 0.1f);
    MHF_CHECK(!add_vertex(strip, c, 0, 0, -400));

    const Area whole{0, 0, 1920, 1080}, right = shrink(whole, Corner::BottomRight, 0.5f), map = shrink(whole, Corner::TopRight, 0.5f);
    MHF_CHECK(right.x == 960 && right.y == 540 && right.w == 960 && right.h == 540);
    MHF_CHECK(map.x == 960 && map.y == 0);
    MHF_CHECK(shrink(whole, Corner::None, 0.5f).w == 1920);
    return mhf::test::finish("mh3u_wiiu_hud_size");
}
