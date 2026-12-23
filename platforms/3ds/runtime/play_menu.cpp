#include "play_menu.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace mhf::ctr {
namespace {

using Kind = overlay::MenuItem::Kind;

enum Id { kFullscreen = 100, kScreens, kCornerSize, kVolume, kIntegerScale, kScreenFilter, kResolution };

// host::kKeyActions under the 3DS's names: by position, east is A, south B, north X, west Y; the stick the Circle Pad.
constexpr std::string_view kLabels[] = {"B", "A", "Y", "X", "L", "R", "Start", "Select", "D-pad Up", "D-pad Down", "D-pad Left",
                                        "D-pad Right", "Circle Pad Up", "Circle Pad Down", "Circle Pad Left", "Circle Pad Right"};

// The screens' layouts in the order the launcher shows them (launcher/ui/src/format.ts, screenLayouts).
constexpr std::array<std::pair<ScreenLayout, const char*>, 5> kLayouts = {{
    {ScreenLayout::TopCorner, "Corner"},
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

std::vector<overlay::MenuTab> PlayMenu::sections() const {
    overlay::MenuItem screens = item(Kind::Choice, kScreens, "Screens");
    for (std::size_t i = 0; i < kLayouts.size(); ++i) {
        screens.options.emplace_back(kLayouts[i].second);
        if (kLayouts[i].first == settings_.layout) screens.value = static_cast<int>(i);
    }
    screens.detail = "Where the touch screen goes. F9 changes it while playing, F10 moves the small screen.";
    overlay::MenuItem corner = item(Kind::Slider, kCornerSize, "Small screen size", settings_.corner_size);
    corner.min = 50;
    corner.max = 150;
    corner.step = 10;
    corner.detail = "The small screen and the map and target panels during quests.";
    overlay::MenuItem fullscreen = item(Kind::Toggle, kFullscreen, "Fullscreen", settings_.fullscreen ? 1 : 0);
    fullscreen.detail = "F11 also switches it.";
    overlay::MenuItem integer = item(Kind::Toggle, kIntegerScale, "Integer scaling", settings_.integer_scale ? 1 : 0);
    integer.detail = "Screens at whole multiples of the 3DS's size.";
    overlay::MenuItem resolution = item(Kind::Choice, kResolution, "Internal resolution", std::clamp(settings_.render, 0, kMaxRender));
    resolution.options = {"Auto"};
    for (int n = 1; n <= kMaxRender; ++n) resolution.options.push_back(std::to_string(n) + "x");
    resolution.detail = "Auto matches the display. Lower it if the game runs slowly.";
    overlay::MenuItem filter = item(Kind::Choice, kScreenFilter, "Screen filter", settings_.sharp ? 1 : 0);
    filter.options = {"Smooth", "Sharp"};
    filter.detail = "How the screens are fitted to the window.";
    overlay::MenuTab video{"Video", {resolution, screens, corner, fullscreen, integer, filter}, "Changes apply immediately."};

    overlay::MenuItem volume = item(Kind::Slider, kVolume, "Volume", settings_.volume);
    volume.detail = "Music and sound effects together.";
    overlay::MenuTab audio{"Audio", {volume}, "Changes apply immediately."};
    return {audio, video,
            controls_section(kLabels, "Circle Pad", "The right stick also turns the camera.",
                             {info("Kick", "F, or click the left stick."),
                              info("Target camera", "T, or click the right stick."),
                              info("Mouse", "Left click touches the touch screen; hold the right button to turn the camera."),
                              info("Menu and pause", "Esc or the guide button opens this menu; P pauses.")})};
}

void PlayMenu::changed(int id, int value) {
    switch (id) {
    case kScreens:
        if (value >= 0 && value < static_cast<int>(kLayouts.size())) settings_.layout = kLayouts[static_cast<std::size_t>(value)].first;
        break;
    case kCornerSize: settings_.corner_size = std::clamp(value, 50, 150); break;
    case kVolume: settings_.volume = std::clamp(value, 0, 100); break;
    case kFullscreen: settings_.fullscreen = value != 0; break;
    case kIntegerScale: settings_.integer_scale = value != 0; break;
    case kResolution: settings_.render = std::clamp(value, 0, kMaxRender); break;
    case kScreenFilter: settings_.sharp = value == 1; break;
    default: break;
    }
}

} // namespace mhf::ctr
