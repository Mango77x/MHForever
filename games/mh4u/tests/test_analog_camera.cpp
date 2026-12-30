// The camera and the aim under the right stick and the mouse (analog_camera.hpp), over made-up memory laid out as the
// games': 4 Ultimate's camera with a tilt of its own, 3 Ultimate's with six views.

#include "../analog_camera.hpp"
#include "../../mh3u/camera_layout.hpp"

#include "check.hpp"

#include <bit>
#include <cmath>
#include <cstdint>

using namespace mhf;
using mh4u::AnalogCamera;
using mh4u::CameraLayout;

namespace {

constexpr std::uint32_t kPlayer = 0x08000000, kHunter = 0x08010000, kCamera = 0x08030000, kOptions = 0x08040000, kHolder = 0x08050000;

struct Game {
    explicit Game(const CameraLayout& layout) : at(layout), camera(layout) {
        memory.map(0x08000000, 0x60000, true, "heap");
        memory.map(0x00c00000, 0x500000, true, "data");
        memory.write32(at.player, kPlayer);
        memory.write32(kPlayer + at.hunter, kHunter);
        memory.write32(at.options, kOptions);
        if (at.camera_inside != 0) {
            memory.write32(at.camera, kHolder);
            memory.write32(kHolder + at.camera_inside, kCamera);
        } else {
            memory.write32(at.camera, kCamera);
        }
        memory.write8(kCamera + at.mode, at.follows);
    }
    AnalogCamera::Taken step(AnalogCamera::Input input, float frames = 1.0f) { return camera.step(memory, settings, input, frames); }
    [[nodiscard]] int turn() const { return static_cast<std::int16_t>(memory.read16(kCamera + at.turn[0])); }
    [[nodiscard]] int tilt() const { return static_cast<std::int16_t>(memory.read16(kCamera + at.tilt[0])); }
    [[nodiscard]] int aim() const { return static_cast<std::int16_t>(memory.read16(kHunter + at.aim_turn)); }

    CameraLayout at;
    ctr::GuestMemory memory;
    AnalogCamera camera;
    mh4u::CameraSettings settings{.analog = true};
};

float number(const Game& g, std::uint32_t address) { return std::bit_cast<float>(g.memory.read32(address)); }

void test_4u() {
    Game g(mh4u::camera_layout(mh4u::kEurope11));
    // A full push turns at the game's own speed, whatever the frame rate; half a push past the dead zone, at half of it.
    auto taken = g.step({.stick_x = 1.0f});
    MHF_CHECK(taken.stick && taken.mouse);
    MHF_CHECK(g.turn() == -513);
    g.step({.stick_x = -1.0f}, 2.0f);
    MHF_CHECK(g.turn() == 513);
    g.step({.stick_x = 0.575f}, 2.0f);
    MHF_CHECK(std::abs(g.turn()) <= 1);
    MHF_CHECK(g.memory.read16(kCamera + g.at.turn[1]) == g.memory.read16(kCamera + g.at.turn[0]));
    // Nothing inside the dead zone.
    const int still = g.turn();
    g.step({.stick_x = 0.14f, .stick_y = -0.14f}, 10.0f);
    MHF_CHECK(g.turn() == still && g.tilt() == 0);
    // A push too light for a whole step in a frame adds up.
    for (int i = 0; i < 400; ++i) g.step({.stick_x = 0.1505f});
    MHF_CHECK(g.turn() < still - 50);
    // The tilt stops where the game stops it, and the options turn an axis the other way.
    g.step({.stick_y = 1.0f}, 2.0f);
    const int up = g.tilt();
    MHF_CHECK(std::abs(up) == 385);
    g.memory.write8(kOptions + g.at.option_camera, 1);
    g.step({.stick_y = 1.0f}, 2.0f);
    MHF_CHECK(g.tilt() == 0);
    g.step({.stick_y = 1.0f}, 1000.0f);
    const int one = g.tilt();
    g.step({.stick_y = -1.0f}, 1000.0f);
    const int other = g.tilt();
    MHF_CHECK(std::min(one, other) == -12032 && std::max(one, other) == 10240);
    const int before = g.turn();
    g.memory.write8(kOptions + g.at.option_camera, 2);
    g.step({.stick_x = 1.0f});
    MHF_CHECK(std::abs(g.turn() - before - 513) <= 1); // the light pushes left a rest
}

void test_4u_aim() {
    Game g(mh4u::camera_layout(mh4u::kEurope11));
    g.memory.write8(kCamera + g.at.mode, g.at.aims);
    g.step({.stick_x = 1.0f}, 10.0f);
    MHF_CHECK(g.aim() == -2013);
    MHF_CHECK(g.turn() == 0);
    // Half a push makes a quarter of the speed, and the setting scales it.
    g.memory.write16(kHunter + g.at.aim_turn, 0);
    g.step({.stick_x = 0.575f}, 40.0f);
    MHF_CHECK(std::abs(g.aim() + 2013) <= 1);
    g.memory.write16(kHunter + g.at.aim_turn, 0);
    g.settings.aim_speed = 200;
    g.step({.stick_x = 1.0f}, 10.0f);
    MHF_CHECK(std::abs(g.aim() + 4026) <= 1);
    // Both copies of the height, up to 100.
    g.step({.stick_y = 1.0f}, 2.0f);
    const float height = number(g, kHunter + g.at.aim_height[0]);
    MHF_CHECK(std::fabs(std::fabs(height) - 6.0f) < 0.01f);
    MHF_CHECK(number(g, kHunter + g.at.aim_height[1]) == height);
    g.step({.stick_y = 1.0f}, 1000.0f);
    MHF_CHECK(std::fabs(number(g, kHunter + g.at.aim_height[0])) == 100.0f);
    // The scope has its own speed and its own option.
    g.settings.aim_speed = 100;
    g.memory.write8(kCamera + g.at.mode, g.at.scope);
    g.memory.write8(kOptions + g.at.option_scope, 2);
    g.memory.write16(kHunter + g.at.aim_turn, 0);
    g.step({.stick_x = 1.0f}, 10.0f);
    MHF_CHECK(g.aim() == 640);
}

void test_left_to_the_game() {
    Game g(mh4u::camera_layout(mh4u::kEurope11));
    // The target camera and the rest: another byte.
    g.memory.write8(kCamera + g.at.mode, 3);
    auto taken = g.step({.stick_x = 1.0f, .mouse_x = 50.0f});
    MHF_CHECK(!taken.stick && !taken.mouse);
    MHF_CHECK(g.turn() == 0 && g.aim() == 0);
    // No hunter: a village.
    g.memory.write8(kCamera + g.at.mode, g.at.follows);
    g.memory.write32(kPlayer + g.at.hunter, 0);
    taken = g.step({.stick_x = 1.0f});
    MHF_CHECK(!taken.stick && g.turn() == 0);
    // Memory that is not there.
    g.memory.write32(kPlayer + g.at.hunter, kHunter);
    g.memory.write32(g.at.camera, 0x30000000);
    taken = g.step({.stick_x = 1.0f});
    MHF_CHECK(!taken.stick && !taken.mouse);
    // The analog camera off: the stick stays the game's, the mouse still turns it.
    g.memory.write32(g.at.camera, kCamera);
    g.settings.analog = false;
    taken = g.step({.stick_x = 1.0f, .mouse_x = 10.0f});
    MHF_CHECK(!taken.stick && taken.mouse);
    MHF_CHECK(g.turn() == -240);
}

void test_3u() {
    Game g(mh3u::kCameraLayout);
    const float views[6][3] = {{400, 220, 195}, {370, 416, 184}, {270, 490, 170}, {150, 490, 190}, {60, 450, 210}, {50, 270, 210}};
    const auto address = [&](std::uint32_t level) { return g.at.views + level * static_cast<std::uint32_t>(sizeof(AnalogCamera::View)); };
    const auto stand = [&](std::uint32_t level) {
        g.memory.write32(kCamera + g.at.level, level);
        g.memory.write32(kCamera + g.at.view, address(level));
    };
    const auto read = [&](std::uint32_t level) {
        AnalogCamera::View v{};
        g.memory.read(address(level), v.data(), sizeof v);
        return v;
    };
    for (std::uint32_t i = 0; i < 6; ++i) {
        AnalogCamera::View v{};
        v[AnalogCamera::kEye] = views[i][0];
        v[AnalogCamera::kBack] = views[i][1];
        v[AnalogCamera::kLooksAt] = views[i][2];
        g.memory.write(address(i), v.data(), sizeof v);
    }
    stand(2);
    // Still: the game's own views.
    MHF_CHECK(g.step({}).stick);
    MHF_CHECK(read(2)[AnalogCamera::kEye] == 270.0f);
    // A push moves the view a little at a time, from the angle it had; the others stay.
    const float before = AnalogCamera::pitch_of(read(2));
    g.step({.stick_y = 1.0f});
    const float after = AnalogCamera::pitch_of(read(2));
    MHF_CHECK(after < before && before - after < 0.03f); // up looks up
    MHF_CHECK(read(1)[AnalogCamera::kEye] == 370.0f && read(3)[AnalogCamera::kEye] == 150.0f);
    // To both ends: the last view, and the first one's angle from as far as the second.
    g.step({.stick_y = 1.0f}, 1000.0f);
    const float one = AnalogCamera::pitch_of(read(2));
    g.step({.stick_y = -1.0f}, 1000.0f);
    const float other = AnalogCamera::pitch_of(read(2));
    MHF_CHECK(std::fabs(std::max(one, other) - std::atan2(205.0f, 220.0f)) < 0.01f);
    MHF_CHECK(std::fabs(std::min(one, other) - std::atan2(-160.0f, 270.0f)) < 0.01f);
    // The game steps to another view: the one changed is as it was.
    stand(3);
    g.step({});
    MHF_CHECK(read(2)[AnalogCamera::kEye] == 270.0f && read(2)[AnalogCamera::kBack] == 490.0f);
    // The village: the views are the game's again.
    g.step({.stick_y = 1.0f}, 5.0f);
    MHF_CHECK(read(3)[AnalogCamera::kEye] != 150.0f);
    g.memory.write32(kPlayer + g.at.hunter, 0);
    g.step({});
    MHF_CHECK(read(3)[AnalogCamera::kEye] == 150.0f);
}

void test_views_have_no_jump() {
    std::array<AnalogCamera::View, AnalogCamera::kViews> views{};
    const float numbers[6][3] = {{400, 220, 195}, {370, 416, 184}, {270, 490, 170}, {150, 490, 190}, {60, 450, 210}, {50, 270, 210}};
    for (std::size_t i = 0; i < 6; ++i) {
        views[i][AnalogCamera::kEye] = numbers[i][0];
        views[i][AnalogCamera::kBack] = numbers[i][1];
        views[i][AnalogCamera::kLooksAt] = numbers[i][2];
    }
    const float most = AnalogCamera::pitch_of(views.front()), least = AnalogCamera::pitch_of(views.back());
    AnalogCamera::View last = AnalogCamera::view_at(views, most);
    for (int i = 1; i <= 200; ++i) {
        const AnalogCamera::View v = AnalogCamera::view_at(views, most + (least - most) * static_cast<float>(i) / 200.0f);
        MHF_CHECK(std::fabs(v[AnalogCamera::kEye] - last[AnalogCamera::kEye]) < 12.0f);
        MHF_CHECK(std::fabs(v[AnalogCamera::kBack] - last[AnalogCamera::kBack]) < 12.0f);
        MHF_CHECK(AnalogCamera::pitch_of(v) < AnalogCamera::pitch_of(last));
        last = v;
    }
}

} // namespace

int main() {
    test_4u();
    test_4u_aim();
    test_left_to_the_game();
    test_3u();
    test_views_have_no_jump();
    return test::finish("mh4u analog camera");
}
