#include "play_menu.hpp"

#include "host/keymap.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace mhf::wiiu {
namespace {
using Kind = overlay::MenuItem::Kind;

enum Id { kFullscreen = 100, kScreens, kCornerSize, kVolume, kMouseSpeed, kHudSize, kFrameRate, kNativeRate };

// The screens' layouts in the order the launcher shows them (launcher/ui/src/format.ts, screenLayoutsWiiu).
constexpr std::array<std::pair<Layout, const char*>, 5> kLayouts = {{
    {Layout::Corner, "Corner"}, {Layout::Hidden, "Hidden"}, {Layout::Stacked, "Stacked"}, {Layout::Side, "Side by side"}, {Layout::PadFirst, "GamePad first"}}};
}  // namespace

std::vector<host::ActionMenu::Camera> PlayMenu::camera() const {
#if defined(__ANDROID__)
    return {};  // there is no mouse
#else
    overlay::MenuItem speed = item(Kind::Slider, kMouseSpeed, "Mouse sensitivity", settings_.mouse_speed);
    speed.min = 25, speed.max = 300, speed.step = 25;
    return {{"mouseCameraSpeed", std::move(speed)}};
#endif
}

// In the launcher's order (launcher/ui/src/SettingsPage.tsx).
std::vector<overlay::MenuTab> PlayMenu::sections() const {
    overlay::MenuItem screens = item(Kind::Choice, kScreens, "Screens");
    for (size_t i = 0; i < kLayouts.size(); ++i) {
        screens.options.emplace_back(kLayouts[i].second);
        if (kLayouts[i].first == settings_.layout) screens.value = static_cast<int>(i);
    }
#if defined(__ANDROID__)
    screens.detail = "Where the GamePad's screen goes.";
#else
    screens.detail = "Where the GamePad's screen goes. F9 changes it while playing, F10 moves the small screen.";
#endif
    overlay::MenuItem corner = item(Kind::Slider, kCornerSize, "Small screen size", settings_.corner_size);
    corner.min = 50, corner.max = 150, corner.step = 10;
    corner.detail = "The screen in the corner.";
    std::vector<overlay::MenuItem> video{screens, corner};
#if !defined(__ANDROID__)  // always the whole screen there
    overlay::MenuItem fullscreen = item(Kind::Toggle, kFullscreen, "Fullscreen", settings_.fullscreen ? 1 : 0);
    fullscreen.detail = mhf::host::kFullscreenHint;
    video.push_back(std::move(fullscreen));
#endif
    overlay::MenuItem hud = item(Kind::Choice, kHudSize, "HUD scale", (100 - settings_.hud_size) / 10);
    hud.options = {"100%", "90%", "80%", "70%", "60%", "50%"};
    hud.detail = settings_.hud_size == 100 ? std::string("Original size.") : "Quest HUD at " + std::to_string(settings_.hud_size) + "% of its original size.";
    video.push_back(std::move(hud));
    overlay::MenuItem rate = item(Kind::Choice, kFrameRate, "Frame rate", settings_.fps / 30 - 1);
    rate.options = {"30", "60", "90", "120", "150", "180"};
    rate.detail = settings_.fps == 30 ? std::string("30 fps.") : std::to_string(settings_.fps) + " fps with interpolated frames.";
    if (!settings_.native_rate) video.push_back(std::move(rate));
    overlay::MenuItem native = item(Kind::Toggle, kNativeRate, "Native 60 fps", settings_.native_rate ? 1 : 0);
    native.detail = "The game's own 60 fps. Some animations and effects run too fast with it.";
    video.push_back(std::move(native));
    overlay::MenuItem volume = item(Kind::Slider, kVolume, "Volume", settings_.volume);
    volume.detail = "Music and sound effects together.";
    return {settings_section("Video", video), controls_section(), settings_section("Audio", {volume})};
}

void PlayMenu::changed(int id, int value) {
    switch (id) {
    case kScreens:
        if (value >= 0 && value < static_cast<int>(kLayouts.size())) settings_.layout = kLayouts[static_cast<size_t>(value)].first;
        break;
    case kCornerSize: settings_.corner_size = std::clamp(value, 50, 150); break;
    case kHudSize: settings_.hud_size = 100 - 10 * std::clamp(value, 0, 5); break;
    case kFrameRate: settings_.fps = 30 * (std::clamp(value, 0, 5) + 1); break;
    case kNativeRate: settings_.native_rate = value != 0; break;
    case kVolume: settings_.volume = std::clamp(value, 0, 100); break;
    case kMouseSpeed: settings_.mouse_speed = std::clamp(value, 25, 300); break;
    case kFullscreen: settings_.fullscreen = value != 0; break;
    default: break;
    }
}
}  // namespace mhf::wiiu
