#include "play_menu.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace mhf::ps2 {
namespace {

using Kind = overlay::MenuItem::Kind;

enum Id { kScale = 100, kFps, kTextureFilter, kFullscreen, kWidescreen, kVolume, kOptions = 120 };

// They are on the Controls page, as in the launcher.
bool camera_option(const GameOption& o) { return o.setting.starts_with("analogCamera"); }

} // namespace

host::PadBindings console_pad(host::PadBindings pad) {
    const host::PadBindings shared;
    if (pad.left_shoulder == shared.left_shoulder) pad.left_shoulder = "left_shoulder";
    if (pad.right_shoulder == shared.right_shoulder) pad.right_shoulder = "right_shoulder";
    return pad;
}

host::PadBindings PlayMenu::default_pad() const { return console_pad({}); }

// The keys with a place of their own (player.cpp).
bool PlayMenu::reserved_key(const std::string& name) const { return name == "F11"; }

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

// A row under a switch shows while that switch, and the one it may be under, is on.
bool PlayMenu::option_shown(const GameOption& option) const {
    for (std::string above = option.shown_with; !above.empty();) {
        const auto it = std::ranges::find(settings_.options, above, &GameOption::setting);
        if (it == settings_.options.end() || it->value == 0) return false;
        above = it->shown_with;
    }
    return true;
}

overlay::MenuItem PlayMenu::option_row(std::size_t index) const {
    const GameOption& o = settings_.options[index];
    Item row = item(o.slider ? Kind::Slider : Kind::Toggle, kOptions + static_cast<int>(index), o.label, o.value);
    row.detail = o.detail;
    if (o.slider) {
        row.min = o.min;
        row.max = o.max;
        row.step = o.step;
    }
    return row;
}

std::vector<overlay::MenuItem> PlayMenu::game_rows() const {
    std::vector<Item> rows;
    for (std::size_t i = 0; i < settings_.options.size(); ++i) {
        if (const GameOption& o = settings_.options[i]; !camera_option(o) && option_shown(o)) rows.push_back(option_row(i));
    }
    return rows;
}

std::vector<host::ActionMenu::Camera> PlayMenu::camera() const {
    std::vector<host::ActionMenu::Camera> out;
    for (std::size_t i = 0; i < settings_.options.size(); ++i) {
        if (const GameOption& o = settings_.options[i]; option_shown(o)) out.push_back({o.setting, option_row(i)});
    }
    return out;
}

void PlayMenu::set_camera(host::ActionMenu::CameraChoice choice) {
    const auto it = std::ranges::find(settings_.options, "analogCamera", &GameOption::setting);
    if (it != settings_.options.end()) it->value = choice.analog ? 1 : 0;
}

std::vector<overlay::MenuTab> PlayMenu::sections() const {
    Item volume = item(Kind::Slider, kVolume, "Volume", settings_.volume);
    volume.detail = "Music and sound effects together.";

    Item scale = item(Kind::Choice, kScale, "Internal resolution", settings_.scale - 1);
    for (int n = 1; n <= kMaxScale; ++n) scale.options.push_back(std::to_string(n) + "x");
    scale.detail = "Lower it if the game runs slowly.";
    Item fps = item(Kind::Choice, kFps, "Frame rate", settings_.fps / kFpsStep - 1);
    for (int n = kFpsStep; n <= kMaxFps; n += kFpsStep) fps.options.push_back(std::to_string(n) + " fps");
    fps.detail = "Frames above 30 fps are interpolated.";
    Item filter = item(Kind::Choice, kTextureFilter, "Texture filtering", settings_.texture_filter);
    filter.options = {"Auto", "Linear", "Nearest"};
    filter.detail = "Controls how the game's textures are filtered.";
    std::vector<Item> video{scale, fps, filter};
#if !defined(__ANDROID__) // always fullscreen there
    video.push_back(item(Kind::Toggle, kFullscreen, "Fullscreen", settings_.fullscreen ? 1 : 0));
    video.back().detail = "F11 also switches it.";
#endif
    if (widescreen_) {
        video.push_back(item(Kind::Toggle, kWidescreen, "Widescreen", settings_.widescreen ? 1 : 0));
        video.back().detail = "Fills wide windows and screens with a wider view.";
    }

    return {{"Audio", {volume}, "Changes apply immediately."},
            {"Video", video, "Changes apply immediately."},
            controls_section()};
}

void PlayMenu::changed(int id, int value) {
    if (id >= kOptions && id < kOptions + static_cast<int>(settings_.options.size())) {
        GameOption& o = settings_.options[static_cast<std::size_t>(id - kOptions)];
        o.value = std::clamp(value, o.min, o.max);
        return;
    }
    switch (id) {
    case kVolume: settings_.volume = std::clamp(value, 0, 100); break;
    case kScale: settings_.scale = std::clamp(value + 1, 1, kMaxScale); break;
    case kFps: settings_.fps = std::clamp((value + 1) * kFpsStep, kFpsStep, kMaxFps); break;
    case kTextureFilter: settings_.texture_filter = std::clamp(value, 0, 2); break;
    case kWidescreen: settings_.widescreen = value != 0; break;
    case kFullscreen: settings_.fullscreen = value != 0; break;
    default: break;
    }
}

} // namespace mhf::ps2
