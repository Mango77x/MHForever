#include "play_menu.hpp"

#include "host/keymap.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace mhf::ctr {
namespace {

using Kind = overlay::MenuItem::Kind;

enum Id { kFullscreen = 100, kScreens, kCornerSize, kVolume, kIntegerScale, kScreenFilter, kResolution, kWidescreen, kHudSize, kFrameRate, kNativeRate,
          kAnalog, kTurnSpeed, kTiltSpeed, kAimSpeed, kMouseSpeed };

// The screens' layouts in the order the launcher shows them (launcher/ui/src/format.ts, screenLayouts).
constexpr std::array<std::pair<ScreenLayout, const char*>, 6> kLayouts = {{
    {ScreenLayout::TopCorner, "Corner"},
    {ScreenLayout::Hidden, "Hidden"},
    {ScreenLayout::TopOnly, "Top only"},
    {ScreenLayout::Stacked, "Stacked"},
    {ScreenLayout::SideBySide, "Side by side"},
    {ScreenLayout::BottomMain, "Touch first"},
}};

} // namespace

// Keys the runtime keeps for itself (play_main.cpp).
bool PlayMenu::reserved_key(const std::string& name) const {
    return name == "F9" || name == "F10" || name == "F11" || name == "KeyF" || name == "KeyT" || name == "KeyP";
}

void PlayMenu::open(const PlaySettings& settings) {
    settings_ = settings;
    show();
}

PlayMenu::Outcome PlayMenu::step(host::SdlHost& host, const std::vector<host::KeyEvent>& keys, PlaySettings& settings) {
    settings_ = settings;
    const Outcome outcome = GameMenu::step(host, keys);
    settings = settings_;
    return outcome;
}

// The camera's rows of the Controls tab, under the launcher's names for them; ActionMenu has the words.
std::vector<host::ActionMenu::Camera> PlayMenu::camera() const {
    if (!settings_.can_widen) return {};
    const mh4u::CameraSettings& c = settings_.camera;
    std::vector<host::ActionMenu::Camera> rows{{"analogCamera", item(Kind::Toggle, kAnalog, "Analog camera", c.analog ? 1 : 0)}};
    const auto speed = [&](const char* setting, int id, int value, int min, int max, int step) {
        overlay::MenuItem row = item(Kind::Slider, id, setting, value);
        row.min = min;
        row.max = max;
        row.step = step;
        rows.push_back({setting, std::move(row)});
    };
    if (c.analog) {
        speed("analogCameraTurnSpeed", kTurnSpeed, c.turn_speed, 50, 200, 10);
        speed("analogCameraTiltSpeed", kTiltSpeed, c.tilt_speed, 50, 200, 10);
        speed("analogAimSpeed", kAimSpeed, c.aim_speed, 20, 200, 10);
    }
#if !defined(__ANDROID__) // a drag on the screen is the right stick there
    speed("mouseCameraSpeed", kMouseSpeed, c.mouse_speed, 25, 300, 25);
#endif
    return rows;
}

void PlayMenu::set_camera(host::ActionMenu::CameraChoice choice) { settings_.camera.analog = choice.analog; }

std::vector<overlay::MenuTab> PlayMenu::sections() const {
    overlay::MenuItem screens = item(Kind::Choice, kScreens, "Screens");
    for (std::size_t i = 0; i < kLayouts.size(); ++i) {
        screens.options.emplace_back(kLayouts[i].second);
        if (kLayouts[i].first == settings_.layout) screens.value = static_cast<int>(i);
    }
#if defined(__ANDROID__)
    screens.detail = "Where the touch screen goes.";
#else
    screens.detail = "Where the touch screen goes. F9 changes it while playing, F10 moves the small screen.";
#endif
    overlay::MenuItem corner = item(Kind::Slider, kCornerSize, "Small screen size", settings_.corner_size);
    corner.min = 50;
    corner.max = 150;
    corner.step = 10;
    corner.detail = "The small screen and the map and target panels during quests.";
    overlay::MenuItem integer = item(Kind::Toggle, kIntegerScale, "Integer scaling", settings_.integer_scale ? 1 : 0);
    integer.detail = "Shows the screens at whole multiples of the 3DS's size, so fullscreen is pixel for pixel.";
    overlay::MenuItem resolution = item(Kind::Choice, kResolution, "Internal resolution", std::clamp(settings_.render, 0, kMaxRender));
    resolution.options = {"Auto"};
    for (int n = 1; n <= kMaxRender; ++n) resolution.options.push_back(std::to_string(n) + "\xC3\x97");
    resolution.detail = resolution.value == 0 ? std::string("Matches your display. Lower it if the game runs slowly.")
                                              : std::to_string(400 * resolution.value) + " \xC3\x97 " + std::to_string(240 * resolution.value) +
                                                    " for the top screen. Lower is faster.";
    overlay::MenuItem filter = item(Kind::Choice, kScreenFilter, "Screen filter", settings_.sharp ? 1 : 0);
    filter.options = {"Smooth", "Sharp"};
    filter.detail = settings_.sharp ? "Sharp pixels, without smoothing." : "Smooths the screens as they are fitted to the window.";
    // In the launcher's order (launcher/ui/src/SettingsPage.tsx).
    std::vector<overlay::MenuItem> video{resolution, screens, corner, integer, filter};
#if !defined(__ANDROID__) // always fullscreen there
    overlay::MenuItem fullscreen = item(Kind::Toggle, kFullscreen, "Fullscreen", settings_.fullscreen ? 1 : 0);
    fullscreen.detail = mhf::host::kFullscreenHint;
    video.push_back(std::move(fullscreen));
#endif
    if (settings_.can_widen) {
        overlay::MenuItem wide = item(Kind::Toggle, kWidescreen, "Widescreen", settings_.widescreen ? 1 : 0);
        wide.detail = "Widens the top screen to 16:9.";
        video.push_back(std::move(wide));
        overlay::MenuItem hud = item(Kind::Choice, kHudSize, "HUD scale", (100 - settings_.hud_size) / 10);
        hud.options = {"100%", "90%", "80%", "70%", "60%", "50%"};
        hud.detail = settings_.hud_size == 100 ? std::string("Original size.") : "Quest HUD at " + std::to_string(settings_.hud_size) + "% of its original size.";
        video.push_back(std::move(hud));
        overlay::MenuItem rate = item(Kind::Choice, kFrameRate, "Frame rate", settings_.fps / 30 - 1);
        if (settings_.has_between) {
            rate.options = {"30", "60", "90", "120", "150", "180"};
            rate.detail = settings_.fps == 30 ? std::string("30 fps.") : std::to_string(settings_.fps) + " fps with interpolated frames.";
        } else {
            rate.options = {"30", "60"};
            rate.detail = settings_.fps == 30 ? "At most 30 fps, close to the 3DS." : "Up to 60 fps.";
        }
        if (!settings_.has_between || !settings_.native_rate) video.push_back(std::move(rate));
        if (settings_.has_between) {
            overlay::MenuItem native = item(Kind::Toggle, kNativeRate, "Native 60 fps", settings_.native_rate ? 1 : 0);
            native.detail = "The game's own 60 fps. Some animations and effects run too fast with it.";
            video.push_back(std::move(native));
        }
    }

    overlay::MenuItem volume = item(Kind::Slider, kVolume, "Volume", settings_.volume);
    volume.detail = "Music and sound effects together.";
    return {settings_section("Video", video), controls_section(), settings_section("Audio", {volume})};
}

void PlayMenu::changed(int id, int value) {
    switch (id) {
    case kScreens:
        if (value >= 0 && value < static_cast<int>(kLayouts.size())) settings_.layout = kLayouts[static_cast<std::size_t>(value)].first;
        break;
    case kCornerSize: settings_.corner_size = std::clamp(value, 50, 150); break;
    case kVolume: settings_.volume = std::clamp(value, 0, 100); break;
    case kHudSize: settings_.hud_size = 100 - 10 * std::clamp(value, 0, 5); break;
    case kFrameRate: settings_.fps = 30 * (std::clamp(value, 0, settings_.has_between ? 5 : 1) + 1); break;
    case kNativeRate: settings_.native_rate = value != 0; break;
    case kWidescreen: settings_.widescreen = value != 0; break;
    case kFullscreen: settings_.fullscreen = value != 0; break;
    case kIntegerScale: settings_.integer_scale = value != 0; break;
    case kResolution: settings_.render = std::clamp(value, 0, kMaxRender); break;
    case kScreenFilter: settings_.sharp = value == 1; break;
    case kAnalog: settings_.camera.analog = value != 0; break;
    case kTurnSpeed: settings_.camera.turn_speed = std::clamp(value, 50, 200); break;
    case kTiltSpeed: settings_.camera.tilt_speed = std::clamp(value, 50, 200); break;
    case kAimSpeed: settings_.camera.aim_speed = std::clamp(value, 20, 200); break;
    case kMouseSpeed: settings_.camera.mouse_speed = std::clamp(value, 25, 300); break;
    default: break;
    }
}

} // namespace mhf::ctr
