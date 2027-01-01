// mhf_3ds_play: a title's recompiled code in a window, for developers (docs/15-mh4u-plan.md, M3).
//
//   mhf_3ds_play <image> --code <library> [--update <file>] [--data <folder>] [--scale <n>] [--render <n>]
//                [--software] [--layout <name>] [--script <file>]
//                [--hidden --frames <n> [--paced] [--press-a <frames>] [--dump <folder> [--every <frames>]]
//                [--wav <file>] [--window-dump <file>]]
//   mhf_3ds_play <image> --extract-wiki <file>
//
// --extract-wiki writes the game's wiki, read from the cartridge's own executable and files, for the launcher and exits
// (wiki_extract.hpp, docs/17-wiki.md): no window, and no recompiled code needed.
// --update plays the game with its update (the decrypted .cia), whose recompiled code <library> has to be.
//
// Both screens as --layout says (screen_layout.hpp: stacked, top-corner, top, bottom-corner, side, hidden; F9 the next one, F10
// moves the small screen to the next corner), with a controller or the keyboard (arrows the D-pad, WASD the circle pad,
// L A, K B, I X, J Y, Q and E the shoulders, Enter Start), and the mouse as the touch screen wherever it is shown.
// --script plays an input script (read_script below). Runs no faster than the console; a GPU in software
// may make it slower. --scale sizes the window and --render what is drawn, both times the 3DS's size; what is drawn is
// by default as large as the display needs for the top screen to fill it (in a hidden run, the window's size), and the
// in-game menu changes it while playing.
// --fullscreen starts in borderless fullscreen (F11 toggles it); --corner-size <percent> sizes the small screen of the
// corner layouts and the quest HUD's panels (100 by default). --integer-scale shows the screens at whole multiples of
// the 3DS's size and draws at the main screen's multiple on the display, so that fullscreen is pixel for pixel;
// --screen-filter sharp fits the screens to the window with the nearest pixel instead of smoothing them. --software fills triangles on the processor (pica_raster.cpp) instead of the graphics card.
// Esc or a controller's guide button opens the in-game menu over the paused game (play_menu.hpp); P pauses without it.
// --controls-file <file> is where the screens chosen in that menu are written when it changed them, for the launcher.
// --keymap and --padmap take the launcher's bindings (core/host/keymap.hpp, padmap.hpp), by position: east is A, south
// B, north X, west Y, and the analog stick the Circle Pad. F, T, P, Esc and F9 to F11 stay where they are. --volume
// <percent> plays the sound that loud (100, the game's own, by default). --actions takes the launcher's advanced controls
// (core/host/actions.hpp): with a mouse button bound to what the hunter does, the mouse turns the camera without holding
// one, and is the touch screen's again in the game's menus.
// --hidden runs with no window to see for that many frames, as fast as it can unless --paced says otherwise, to measure
// and to compare pictures and sound: --wav keeps the sound in a file, --cushion sets how many milliseconds of sound wait
// ahead of the device, --dump writes both screens as PPM, --window-dump the window as shown at the last frame, and
// --press-a holds A for 10 frames every so many.
//
// Monster Hunter 4 Ultimate (European and North American, 1.0 and 1.1) and 4G (Japan), games/mh4u:
// --hud-size <percent> (50 to 100) sizes the top screen's quest HUD;
// --widescreen <w:h> (16:9, 21:9...) widens the view; --fps 30 holds the game to 30 pictures a second, <n> above 60 refreshes the screens and the game that often; in
// 3 Ultimate <n> is what is shown, 30 to 180, the game at 30 and the rest drawn between its pictures, and without it, or with --native-rate, the game makes 60; --filters-off <list> leaves out screen filters (bloom, dof,
// motion_blur, radial_blur, haze); --dither and --stereo keep the dither pattern and the second eye's picture, which
// are off; --no-quest-hud keeps the whole touch screen while hunting; --mouse-camera <n> sets how far the mouse moves in
// a frame, right button held, to turn the camera at full speed (12). F kicks, T works the target camera (the left and
// right stick clicks on a controller); a notice says so the first time a run shows the quest's panels, unless
// --controls-hint-seen says the player saw it before (the launcher passes it once the controls file said so).
//
// --mh3u-no-defense-bonus sets MH3U's base defense to 1 instead of 50 (both cartridges); equipment and
// modifiers are retained. Unsupported versions and conflicting code mods fail instead of silently ignoring the request.
//
// --textures <folder> takes a texture pack in Azahar's format (texture_pack.hpp; by default <data>/textures/<title id>
// when there is one), --dump-textures <folder> writes the title's textures as Azahar names them.

#include "code_library.hpp"
#include "ctr_image.hpp"
#include "action_state.hpp"
#include "host/action_player.hpp"
#include "host/cores.hpp"
#include "host/game_actions.hpp"
#include "host/sdl_host.hpp"
#include "pica_gl.hpp"
#include "process.hpp"
#include "romfs_layer.hpp"
#include "title_mods.hpp"
#include "quest_hud.hpp"
#include "mh3u/addresses.hpp"
#include "mh3u/camera_layout.hpp"
#include "mh3u/circle_pad_pro.hpp"
#include "mh3u/quest_hud.hpp"
#include "mh3u/time_steps.hpp"
#include "mh3u/base_defense.hpp"
#include "mh4u/circle_pad_pro.hpp"
#include "hud_size.hpp"
#include "widescreen.hpp"
#include "wiki_extract.hpp"
#include "filters.hpp"
#include "frame_rate.hpp"
#include "sampler.hpp"
#include "screen_layout.hpp"
#include "host/audio_stretch.hpp"
#include "play_menu.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr int kWidth = 400;
constexpr int kHeight = 480;
#if defined(__ANDROID__)
// What the app's touch controls ask the game and tell it (platforms/android/touch_pad.cpp), on their own thread.
std::atomic<bool> android_menu_open{false}, android_touch_edit{false};
std::mutex android_touch_mutex;                // what follows
mhf::ctr::ScreenPlacement android_placement;  // where the touch screen is shown now
struct {
    int x{}, y{};
    bool down{}, fresh{}; // fresh: came down since the game last looked
} android_touch;
#endif

constexpr int kBottomLeft = 40; // the bottom screen is 320 wide, centred under the 400 of the top one

// The 3DS's buttons: A 0, B 1, Select 2, Start 3, right 4, left 5, up 6, down 7, R 8, L 9, X 10, Y 11.
std::uint32_t buttons(const mhf::host::GamepadState& p) {
    const auto bit = [](bool on, int n) { return on ? 1u << n : 0u; };
    // By position, as on a Nintendo pad: east is A, south B, north X, west Y.
    return bit(p.east, 0) | bit(p.south, 1) | bit(p.select, 2) | bit(p.start, 3) | bit(p.right, 4) | bit(p.left, 5) | bit(p.up, 6) |
           bit(p.down, 7) | bit(p.right_shoulder, 8) | bit(p.left_shoulder, 9) | bit(p.north, 10) | bit(p.west, 11);
}

void blit(std::vector<std::uint32_t>& frame, const std::vector<std::uint8_t>& rgb, int width, int height, int left, int top) {
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* p = rgb.data() + static_cast<std::size_t>(y) * width * 3;
        std::uint32_t* out = frame.data() + static_cast<std::size_t>(top + y) * kWidth + left;
        for (int x = 0; x < width; ++x, p += 3) {
            out[x] = 0xFF000000u | static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[1]) << 8 | p[0];
        }
    }
}

// How many UTF-16 units, the console's characters, a UTF-8 text takes.
std::size_t utf16_length(const std::string& text) {
    std::size_t units = 0;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) != 0x80) units += byte >= 0xF0 ? 2 : 1;
    }
    return units;
}

// One line of an input script: from frame `from` to before `to`, these buttons, circle pad, C-stick and touch.
struct ScriptStep {
    std::uint64_t from{};
    std::uint64_t to{};
    std::uint32_t buttons{};
    float circle_x{};
    float circle_y{};
    float c_x{};
    float c_y{};
    bool zl{};
    bool zr{};
    bool kick{};   // MH4U: the kick and the target camera of the quest HUD (quest_hud.hpp)
    bool target{};
    bool touching{};
    int touch_x{};
    int touch_y{};
};

// The script's lines: "<from> <to> <buttons> [c=x,y] [s=x,y] [t=x,y]", buttons a comma list of A B X Y L R ZL ZR START
// SELECT UP DOWN LEFT RIGHT KICK TARGET or "-", c the circle pad and s the C-stick from -1 to 1 (y up), t a touch on the bottom
// screen in its pixels. "#" starts a comment; "+<n>" as <from> means n frames after the previous line's end, and as <to>
// n frames after <from>.
std::vector<ScriptStep> read_script(const std::string& path) {
    std::vector<ScriptStep> steps;
    std::ifstream in(path);
    std::string line;
    std::uint64_t last_end = 0;
    while (std::getline(in, line)) {
        if (const auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
        std::istringstream words(line);
        std::string from, to, keys;
        if (!(words >> from >> to >> keys)) continue;
        ScriptStep step;
        step.from = from[0] == '+' ? last_end + std::strtoull(from.c_str() + 1, nullptr, 0) : std::strtoull(from.c_str(), nullptr, 0);
        step.to = to[0] == '+' ? step.from + std::strtoull(to.c_str() + 1, nullptr, 0) : std::strtoull(to.c_str(), nullptr, 0);
        last_end = step.to;
        static const char* names[] = {"A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y"};
        std::istringstream list(keys);
        std::string key;
        while (std::getline(list, key, ',')) {
            for (int bit = 0; bit < 12; ++bit) {
                if (key == names[bit]) step.buttons |= 1u << bit;
            }
            if (key == "ZL") step.zl = true;
            if (key == "ZR") step.zr = true;
            if (key == "KICK") step.kick = true;
            if (key == "TARGET") step.target = true;
        }
        std::string extra;
        while (words >> extra) {
            char* rest = nullptr;
            const float a = extra.size() > 2 ? std::strtof(extra.c_str() + 2, &rest) : 0;
            const float b = rest != nullptr && *rest == ',' ? std::strtof(rest + 1, nullptr) : 0;
            if (extra.size() > 2 && extra[1] == '=' && rest != nullptr && *rest == ',') {
                if (extra[0] == 'c') {
                    step.circle_x = a;
                    step.circle_y = b;
                } else if (extra[0] == 's') {
                    step.c_x = a;
                    step.c_y = b;
                } else if (extra[0] == 't') {
                    step.touching = true;
                    step.touch_x = static_cast<int>(a);
                    step.touch_y = static_cast<int>(b);
                }
            }
        }
        steps.push_back(step);
    }
    return steps;
}

void write_wav(const std::string& path, const std::vector<std::int16_t>& samples) {
    std::ofstream out(path, std::ios::binary);
    const auto word = [&](std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.put(static_cast<char>(v >> (i * 8)));
        }
    };
    const auto size = static_cast<std::uint32_t>(samples.size() * 2);
    out << "RIFF";
    word(36 + size, 4);
    out << "WAVEfmt ";
    word(16, 4);
    word(1, 2);
    word(2, 2);
    word(32728, 4);
    word(32728 * 4, 4);
    word(4, 2);
    word(16, 2);
    out << "data";
    word(size, 4);
    out.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(size));
}

} // namespace

int main(int argc, char** argv) {
    std::string image_path;
    std::string code_path;
    std::string update_path; // --update: the game's update
    std::string mods_path;   // --mods: the list of the player's mods (title_mods.hpp)
    std::string data_path;
    std::string wiki_path;   // --extract-wiki: the file the game's wiki goes to
    int scale = 2;
    int render = 0;
    int hud_size = 100;      // --hud-size: the top screen's quest HUD, in percent of its own size
    int corner_size = 100;   // --corner-size: the small screen and the quest HUD's panels, in percent of their default size
    bool fullscreen = false; // --fullscreen: start in borderless fullscreen (F11 goes back)
    bool integer_scale = false; // --integer-scale
    bool sharp = false;         // --screen-filter sharp
    std::string controls_file; // --controls-file: where the in-game menu's choices go for the launcher
    mhf::host::KeyBindings keymap;  // --keymap
    mhf::host::PadBindings padmap;  // --padmap
    std::vector<mhf::host::ActionBindings> actions; // --actions
    int volume = 100;               // --volume
    bool software = false;
    bool hidden = false;
    bool paced = true;
    bool paced_asked = false;
    std::uint64_t frames = 0;
    std::uint64_t press_a = 0;
    std::uint64_t every = 60;
    std::string dump;
    std::string wav;
    int cushion_ms = 100;
    std::vector<ScriptStep> script;
    std::uint64_t script_end = 0;
    mhf::ctr::ScreenLayout layout = mhf::ctr::ScreenLayout::Stacked;
    float top_aspect = mhf::ctr::kTopAspect; // --widescreen: the top screen as wide as this (width over height)
    float wide_aspect = 16.0f / 9.0f;        // and as wide as the in-game menu makes it
    std::string textures_path;      // --textures: a texture pack in Azahar's format
    std::string dump_textures_path; // --dump-textures: the title's textures written there
    int fps = 0;                             // --fps: 30 holds the game there; above 60 the screens are refreshed as often
                                             // (3 Ultimate: what is shown, the game at 30 and pictures between its own)
    bool native_rate = false;                // --native-rate: 3 Ultimate makes its own 60
    std::string filters_off = std::getenv("MHF_FILTERS_OFF") != nullptr ? std::getenv("MHF_FILTERS_OFF") : "";
    bool keep_dither = std::getenv("MHF_DITHER") != nullptr && std::string(std::getenv("MHF_DITHER")) == "1";
    bool keep_stereo = std::getenv("MHF_STEREO") != nullptr && std::string(std::getenv("MHF_STEREO")) == "1";
    bool no_quest_hud = std::getenv("MHF_QUEST_HUD") != nullptr && std::string(std::getenv("MHF_QUEST_HUD")) == "0";
    bool mh3u_no_defense_bonus = false; // opt-in: the base defense is 1 instead of 50
    bool hint_seen = false; // --controls-hint-seen: the kick notice was shown in an earlier session
    mhf::mh4u::CameraSettings camera_settings;
    double mouse_full = std::getenv("MHF_MOUSE_CAMERA") != nullptr ? std::max(1.0, std::atof(std::getenv("MHF_MOUSE_CAMERA"))) : 12.0;
    std::string window_dump; // the window as shown at the end of a run with --frames, for developers
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--code" && i + 1 < argc) {
            code_path = argv[++i];
        } else if (arg == "--update" && i + 1 < argc) {
            update_path = argv[++i];
        } else if (arg == "--mods" && i + 1 < argc) {
            mods_path = argv[++i];
        } else if (arg == "--data" && i + 1 < argc) {
            data_path = argv[++i];
        } else if (arg == "--extract-wiki" && i + 1 < argc) {
            wiki_path = argv[++i];
        } else if (arg == "--scale" && i + 1 < argc) {
            scale = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--render" && i + 1 < argc) {
            render = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--hud-size" && i + 1 < argc) {
            hud_size = std::clamp(std::atoi(argv[++i]), 50, 100);
        } else if (arg == "--corner-size" && i + 1 < argc) {
            corner_size = std::clamp(std::atoi(argv[++i]), 50, 200);
        } else if (arg == "--fullscreen") {
            fullscreen = true;
        } else if (arg == "--integer-scale") {
            integer_scale = true;
        } else if (arg == "--screen-filter" && i + 1 < argc) {
            const std::string filter = argv[++i];
            if (filter != "sharp" && filter != "smooth") {
                std::fprintf(stderr, "--screen-filter takes smooth or sharp\n");
                return 2;
            }
            sharp = filter == "sharp";
        } else if (arg == "--controls-file" && i + 1 < argc) {
            controls_file = argv[++i];
        } else if (arg == "--volume" && i + 1 < argc) {
            volume = std::clamp(std::atoi(argv[++i]), 0, 100);
        } else if (arg == "--keymap" && i + 1 < argc) {
            keymap = mhf::host::parse_keymap(argv[++i]);
        } else if (arg == "--padmap" && i + 1 < argc) {
            padmap = mhf::host::parse_padmap(argv[++i]);
        } else if (arg == "--actions" && i + 1 < argc) {
            actions = mhf::host::parse_action_map(argv[++i]);
        } else if (arg == "--software") {
            software = true;
        } else if (arg == "--hidden") {
            hidden = true;
        } else if (arg == "--paced") {
            paced_asked = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            frames = std::strtoull(argv[++i], nullptr, 0);
        } else if (arg == "--press-a" && i + 1 < argc) {
            press_a = std::strtoull(argv[++i], nullptr, 0);
        } else if (arg == "--every" && i + 1 < argc) {
            every = std::max<std::uint64_t>(1, std::strtoull(argv[++i], nullptr, 0));
        } else if (arg == "--dump" && i + 1 < argc) {
            dump = argv[++i];
        } else if (arg == "--cushion" && i + 1 < argc) {
            cushion_ms = std::max(0, std::atoi(argv[++i]));
        } else if (arg == "--layout" && i + 1 < argc) {
            if (!mhf::ctr::parse_layout(argv[++i], layout)) {
                std::fprintf(stderr, "layouts: stacked, top-corner, top, bottom-corner, side, hidden\n");
                return 2;
            }
        } else if (arg == "--textures" && i + 1 < argc) {
            textures_path = argv[++i];
        } else if (arg == "--dump-textures" && i + 1 < argc) {
            dump_textures_path = argv[++i];
        } else if (arg == "--filters-off" && i + 1 < argc) {
            filters_off = argv[++i];
        } else if (arg == "--dither") {
            keep_dither = true;
        } else if (arg == "--stereo") {
            keep_stereo = true;
        } else if (arg == "--mh3u-no-defense-bonus") {
            mh3u_no_defense_bonus = true;
        } else if (arg == "--no-quest-hud") {
            no_quest_hud = true;
        } else if (arg == "--controls-hint-seen") {
            hint_seen = true;
        } else if (arg == "--mouse-camera" && i + 1 < argc) {
            mouse_full = std::max(1.0, std::atof(argv[++i]));
        } else if (arg == "--analog-camera") {
            camera_settings.analog = true;
        } else if (arg == "--analog-camera-turn-speed" && i + 1 < argc) {
            camera_settings.turn_speed = std::clamp(std::atoi(argv[++i]), 50, 200);
        } else if (arg == "--analog-camera-tilt-speed" && i + 1 < argc) {
            camera_settings.tilt_speed = std::clamp(std::atoi(argv[++i]), 50, 200);
        } else if (arg == "--analog-aim-speed" && i + 1 < argc) {
            camera_settings.aim_speed = std::clamp(std::atoi(argv[++i]), 20, 200);
        } else if (arg == "--mouse-camera-speed" && i + 1 < argc) {
            camera_settings.mouse_speed = std::clamp(std::atoi(argv[++i]), 25, 300);
        } else if (arg == "--fps" && i + 1 < argc) {
            fps = std::clamp(std::atoi(argv[++i]), 0, 240);
        } else if (arg == "--native-rate") {
            native_rate = true;
        } else if (arg == "--widescreen" && i + 1 < argc) {
            // "16:9", "21:9", "32:9"...: the top screen's shape.
            const std::string shape = argv[++i];
            const auto colon = shape.find(':');
            const float w = std::strtof(shape.c_str(), nullptr);
            const float h = colon != std::string::npos ? std::strtof(shape.c_str() + colon + 1, nullptr) : 0;
            if (w <= 0 || h <= 0 || w / h < 1.0f || w / h > 4.0f) {
                std::fprintf(stderr, "--widescreen takes a shape such as 16:9\n");
                return 2;
            }
            top_aspect = wide_aspect = w / h;
        } else if (arg == "--window-dump" && i + 1 < argc) {
            window_dump = argv[++i];
        } else if (arg == "--script" && i + 1 < argc) {
            script = read_script(argv[++i]);
            for (const ScriptStep& step : script) script_end = std::max<std::uint64_t>(script_end, step.to);
        } else if (arg == "--wav" && i + 1 < argc) {
            wav = argv[++i];
        } else if (image_path.empty() && arg[0] != '-') {
            image_path = arg;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return 2;
        }
    }
    if (!wiki_path.empty() && !image_path.empty()) return mhf::ctr::extract_wiki(image_path, wiki_path);
    paced = !hidden || paced_asked;
    if (image_path.empty() || code_path.empty()) {
        std::fprintf(stderr, "usage: mhf_3ds_play <image> --code <library> [--update <file>] [--data <folder>] [--scale <n>]\n");
        return 2;
    }
    try {
        mhf::ctr::CtrImage image{image_path};
        std::optional<mhf::ctr::CtrImage> update;
        if (!update_path.empty()) update.emplace(update_path);
        auto code = mhf::ctr::CodeLibrary::open(code_path);
        std::optional<mhf::ctr::RomFsLayer> layer, update_layer;
        if (!mods_path.empty()) {
            const auto mods = mhf::ctr::read_title_mods(std::filesystem::path(std::u8string(mods_path.begin(), mods_path.end())));
            mhf::ctr::apply_title_code(update ? *update : image, mods);
            if (!mods.romfs.empty()) {
                layer.emplace(image, mods.romfs);
                if (update && update->romfs_level3_size() != 0) update_layer.emplace(*update, mods.romfs, false);
                std::printf("mods: %zu files replaced, %zu added\n", layer->replaced(), layer->added());
            }
            if (!mods.code.empty() || !mods.patches.empty()) std::printf("mods: the executable is changed\n");
        }
        if (mhf::mh3u::addresses_for(image.program_id(), image.exheader().text.size) != nullptr) {
            if (auto executable = image.code(); mhf::mh3u::TimeSteps::apply(executable)) image.use_executable(std::move(executable), {});
        }
        if (mh3u_no_defense_bonus) {
            if (!code.has_origins()) {
                throw std::runtime_error("--mh3u-no-defense-bonus: recompiled code lacks invalidation metadata (recomp_origins); regenerate the code library");
            }
            auto& active = update ? *update : image; // mods have already replaced/patched this executable
            if (active.exheader().text.address != mhf::mh3u::BaseDefense::kBase) {
                throw std::runtime_error("--mh3u-no-defense-bonus: unsupported executable text address (expected 0x100000)");
            }
            auto executable = active.code();
            if (mhf::mh3u::BaseDefense::apply(executable, active.program_id(), active.exheader().text.size, true)) {
                active.use_executable(std::move(executable), {});
                std::printf("MH3U: base defense 50 -> 1 (equipment and modifiers unchanged)\n");
            }
        }
        mhf::ctr::Process process{image, code, data_path, update ? &*update : nullptr};
        process.set_romfs_layers(layer ? &*layer : nullptr, update_layer ? &*update_layer : nullptr);
        const std::uint32_t differ = code.check(process.memory());
        std::printf("%u of %u functions differ from the executable\n", differ, code.function_count());
        if (!mods_path.empty() && differ > code.function_count() / 4) throw std::runtime_error("a mod is made for another version of the game");

        mhf::host::HostOptions options;
        const char* known_name = mhf::mh4u::name_for(image.program_id());
        if (known_name == nullptr) known_name = mhf::mh3u::name_for(image.program_id());
        const std::string game_name = known_name != nullptr ? known_name : "3DS";
        const std::string window_title = "MHForever - " + game_name;
        options.title = window_title.c_str();
        const std::uint32_t text_size = (update ? *update : image).exheader().text.size;
        const mhf::mh4u::Addresses* mh4u_at = mhf::mh4u::addresses_for(image.program_id(), text_size); // the releases games/mh4u knows
        const bool is_mh4u = mh4u_at != nullptr;
        // The engine both games share, whose cameras, filters and frame rate take the same code.
        const mhf::mh4u::Addresses* engine_at = is_mh4u ? mh4u_at : mhf::mh3u::addresses_for(image.program_id(), text_size);
        const bool engine_known = engine_at != nullptr;
        if (!engine_known) top_aspect = mhf::ctr::kTopAspect;
        if (engine_known) {
            mhf::mh4u::Widescreen::install(code, process.memory(), *engine_at);
            mhf::mh4u::Widescreen::set(process.pica(), top_aspect);
        }
        mhf::mh4u::FrameRate frame_rate;
        // 3 Ultimate at 30 as on a 3DS, with pictures between its own up to this many (0: as many as it makes itself).
        const bool has_between = engine_known && !is_mh4u && !software;
        int shown_rate = has_between && fps != 0 && !native_rate ? std::clamp((fps + 15) / 30, 1, 6) * 30 : 0;
        int chosen_rate = shown_rate != 0 ? shown_rate : 60;
        if (has_between) {
            fps = 0;
            if (shown_rate != 0) frame_rate.pictures = 30, frame_rate.even = true;
        } else if (engine_known && fps > 60) {
            process.set_refresh_rate(fps);
            frame_rate.pictures = fps;
        } else if (fps == 30) {
            frame_rate.pictures = 30;
        }
        if (engine_known && !filters_off.empty()) mhf::mh4u::ScreenFilters::without(filters_off).install(code, *engine_at);
        mhf::ctr::layout_size(layout, options.width, options.height, top_aspect);
        options.scale = scale;
        if (!hidden) options.display_share = 0.8f;
        options.hidden = hidden;
        options.opengl = !software;
        options.audio_rate = 32728;
        mhf::host::SdlHost host;
        if (!host.open(options)) {
            return 1;
        }
        host.set_mouse_events(true);
        mhf::host::use_cores(mhf::host::Cores::Fast); // the graphics' threads take it from here
        host.set_keymap(keymap);
        host.set_padmap(padmap);
        if (fullscreen && !hidden) host.toggle_fullscreen();
        // What is drawn, unless --render or the in-game menu says: enough for the top screen to fill the display the
        // window is on, so that fullscreen is as sharp as the window (a smaller window shows the picture scaled down),
        // never less than --scale.
        // With --integer-scale, the multiple the layout shows its main screen at on the display: fullscreen then shows
        // what is drawn pixel for pixel.
        const auto drawn_scale = [&] {
            int render_scale = render != 0 ? render : scale;
            if (render != 0 || hidden) return render_scale;
            if (const SDL_DisplayID display = SDL_GetDisplayForWindow(static_cast<SDL_Window*>(host.window_handle())); display != 0) {
                if (const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(display)) {
                    const float density = mode->pixel_density > 0 ? mode->pixel_density : 1.0f;
                    const float fill = std::min(static_cast<float>(mode->w) * density / (240.0f * top_aspect), static_cast<float>(mode->h) * density / 240.0f);
                    render_scale = std::clamp(static_cast<int>(std::ceil(fill - 0.05f)), std::min(scale, 8), 8);
                    if (integer_scale) {
                        const int display_w = static_cast<int>(static_cast<float>(mode->w) * density);
                        const int display_h = static_cast<int>(static_cast<float>(mode->h) * density);
                        const mhf::ctr::ScreenPlacement on_display =
                            mhf::ctr::place_screens(layout, display_w, display_h, mhf::ctr::ScreenCorner::BottomRight, top_aspect, mhf::ctr::kCornerShare, true);
                        render_scale = std::clamp(mhf::ctr::shown_scale(on_display, display_h), 1, 8);
                    }
                }
            }
            return render_scale;
        };
        int render_scale = drawn_scale();
        if (!software) std::printf("drawing at %dx the 3DS's size%s\n", render_scale, render == 0 ? " (automatic)" : "");

        std::unique_ptr<mhf::ctr::PicaGl> gl;
        if (!software) {
            gl = std::make_unique<mhf::ctr::PicaGl>(host.window_handle(), process.memory(),
                                                    [&process](std::uint32_t physical) { return process.virtual_address(physical); }, render_scale);
            process.pica().set_backend(gl.get());
            gl->set_screen_filter(sharp);
            gl->set_between(shown_rate / 30);
        }
        std::unique_ptr<mhf::ctr::TexturePack> texture_pack;
        std::unique_ptr<mhf::ctr::TextureDump> texture_dump;
        if (gl != nullptr) {
            char title[17];
            std::snprintf(title, sizeof title, "%016llX", static_cast<unsigned long long>(image.program_id()));
            std::filesystem::path pack_folder = textures_path;
            // By default <data>/textures/<title id>; for MH4U the other region's folder too, since Azahar packs find
            // textures by their contents and the community's HD pack comes in the USA game's folder.
            for (const char* id : std::initializer_list<const char*>{title, image.program_id() == 0x0004000000126100ull ? "0004000000126300" : "", image.program_id() == 0x0004000000126300ull ? "0004000000126100" : ""}) {
                if (pack_folder.empty() && *id != 0 && !data_path.empty() && std::filesystem::is_directory(std::filesystem::path(data_path) / "textures" / id)) {
                    pack_folder = std::filesystem::path(data_path) / "textures" / id;
                }
            }
            if (!pack_folder.empty()) {
                std::string message;
                texture_pack = mhf::ctr::TexturePack::open(pack_folder, message);
                std::printf("%s\n", message.c_str());
                if (texture_pack != nullptr) {
                    const std::filesystem::path use = std::filesystem::path(controls_file).parent_path() / "texture-use" / (std::string(title) + ".txt");
                    texture_pack->learn(controls_file.empty() ? std::filesystem::path{} : use);
                }
                gl->set_texture_pack(texture_pack.get());
            }
            if (!dump_textures_path.empty()) {
                // MHF_DUMP_OLD_HASH=1 names them by Azahar's old hashes (developers).
                texture_dump = std::make_unique<mhf::ctr::TextureDump>(dump_textures_path, std::getenv("MHF_DUMP_OLD_HASH") != nullptr);
                gl->set_texture_dump(texture_dump.get());
            }
        }
        if (!dump.empty()) {
            std::filesystem::create_directories(dump);
        }

        std::vector<std::uint32_t> frame(static_cast<std::size_t>(kWidth) * kHeight, 0xFF000000u);
        bool fresh = false;
        std::vector<std::int16_t> kept_sound;
        std::vector<std::int16_t> waiting_sound;
        const auto cushion = static_cast<std::size_t>(32728 * cushion_ms / 1000);
        bool filling = cushion != 0;
        bool sound_started = false;
        constexpr std::size_t kSoundDry = 256; // about what the device takes at a time
        std::size_t lowest_queue = ~std::size_t{0};
        std::size_t sound_made = 0;
        double longest_gap = 0;
        mhf::host::AudioStretch stretch(32728);
        float sound_level = 1.0f; // how full the cushion is, smoothed
        int stretched = 0;        // frames, since the last report
        auto last_sound = std::chrono::steady_clock::now();
        auto last_level = last_sound;
        auto next_report = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        float sound_speed = 1;
        mhf::ctr::PicaGl::Screen screens[2];
        std::vector<std::uint8_t> rgb[2];
        std::uint64_t frame_number = 0;
        std::vector<std::uint8_t> dump_picture;
        int dump_scale = 1;
        unsigned underruns = 0;
        std::uint64_t last_swaps = 0;
        std::uint64_t last_idle = 0;
        std::uint64_t last_instructions = 0;
        std::uint64_t last_interpreted = 0;
        std::uint64_t last_svcs = 0;
        auto clock = std::chrono::steady_clock::now();
        auto last_frame = clock;
        std::uint64_t refreshes = 0;                         // for the log of a game being played:
        std::uint64_t reported_refreshes = 0, reported_flips = 0; // what the last report had seen
        std::uint64_t reported_idle = 0;
        double longest_frame = 0;
        std::uint64_t flips = 0;
        std::uint32_t last_top = 0;
        // MHF_SAMPLE_FROM and MHF_SAMPLE_TO limit the sampling profiler to those frames.
        const std::uint64_t sample_from = std::getenv("MHF_SAMPLE_FROM") != nullptr ? std::strtoull(std::getenv("MHF_SAMPLE_FROM"), nullptr, 10) : 0;
        const std::uint64_t sample_to = std::getenv("MHF_SAMPLE_TO") != nullptr ? std::strtoull(std::getenv("MHF_SAMPLE_TO"), nullptr, 10) : ~0ull;
        // MHF_MEMDUMP="<frame>,<frame>..." writes the title's writable memory at those frames into MHF_MEMDUMP_DIR (default
        // "memdump"), one file per region named by its address, for developers looking for the title's structures.
        std::vector<std::uint64_t> memdump_frames;
        // MHF_LIVE=<file> plays the script a piece at a time (developers): when one ends the title waits, <file>.at says at
        // which frame, for the next piece in <file>, whose frames count from there. "quit" there ends the run, "memdump"
        // writes the memory as above, and "poke:<address>:<word>", both in hexadecimal, changes a word of it. "paced:<0 or 1>"
        // runs as fast as it can or in time, and "rate:<n>" shows 3 Ultimate's pictures with others between them (0: its own 60).
        const char* const live = std::getenv("MHF_LIVE");
        if (const char* m = std::getenv("MHF_MEMDUMP")) {
            for (const char* p = m; *p != 0;) {
                char* end = nullptr;
                memdump_frames.push_back(std::strtoull(p, &end, 0));
                p = *end == ',' ? end + 1 : end;
                if (end == p && *p != 0) break;
            }
        }
        // The quest HUD of 4 Ultimate (mh4u/quest_hud.hpp) and 3 Ultimate (mh3u/quest_hud.hpp): the map and the target
        // camera beside the top screen while hunting, the top screen alone in a quest's cutscenes (--no-quest-hud keeps
        // the whole touch screen), the kick and the target camera on keys. MHF_QUEST_HUD_TRACE=1 prints what it reads
        // whenever that changes (developers).
        const bool quest_hud_on = engine_known && !no_quest_hud;
        const bool is_mh3u = engine_known && !is_mh4u;
        const bool quest_hud_trace = std::getenv("MHF_QUEST_HUD_TRACE") != nullptr;
        mhf::mh4u::QuestHud quest_hud(is_mh4u ? *mh4u_at : mhf::mh4u::kEurope10);
        mhf::mh3u::QuestHud quest_hud_3u;
        // The camera and the aim under the right stick and the mouse: what the mouse has moved and the title has not seen
        // yet, the title's time at the last step, and what that step took.
        mhf::mh4u::AnalogCamera analog_camera(is_mh3u ? mhf::mh3u::kCameraLayout : mhf::mh4u::camera_layout(is_mh4u ? *mh4u_at : mhf::mh4u::kEurope10));
        std::pair<double, double> camera_mouse{};
        std::uint64_t camera_ticks = 0;
        mhf::mh4u::AnalogCamera::Taken camera_taken;
        // MH4U's dither pattern and its second eye's picture, off unless --dither or --stereo.
        mhf::mh4u::RenderSettings render_settings;
        render_settings.dither = keep_dither;
        render_settings.stereo = keep_stereo;
        if (const char* c = std::getenv("MHF_RENDER_CLEAR")) render_settings.also_clear = static_cast<std::uint32_t>(std::strtoul(c, nullptr, 16));
        const bool trace_waits = std::getenv("MHF_TRACE") != nullptr;
        mhf::mh4u::QuestHud::State quest{};
        process.on_frame = [&](std::uint64_t number) {
            frame_number = number;
            if (engine_known) {
                render_settings.apply(process.memory(), *engine_at);
                process.show_every(static_cast<unsigned>(std::max(fps, 60) / frame_rate.pictures));
                frame_rate.apply(process.memory(), *engine_at);
            }
            if (is_mh3u) mhf::mh3u::CirclePadPro{}.apply(process.memory());
            if (is_mh4u) mhf::mh4u::CirclePadPro{}.apply(process.memory(), *mh4u_at);
            if (quest_hud_on) {
                const auto before = quest;
                quest = is_mh3u ? quest_hud_3u.update(process.memory()) : quest_hud.update(process.memory());
                if (quest_hud_trace && (before.show != quest.show || before.hud_state != quest.hud_state || before.panel_state != quest.panel_state || before.game_mode != quest.game_mode || before.cutscene != quest.cutscene ||
                                        (before.still < 4) != (quest.still < 4) || before.has_map != quest.has_map || before.map.x != quest.map.x ||
                                        before.map.y != quest.map.y || before.has_target != quest.has_target || before.target.y != quest.target.y)) {
                    std::printf("frame %llu: quest HUD %s (hud %u, panels %u, mode %u%s, %s), map %s at %d,%d, target camera %s at %d,%d\n", static_cast<unsigned long long>(number),
                                quest.show == mhf::mh4u::QuestHud::Show::Panels ? "panels" : quest.show == mhf::mh4u::QuestHud::Show::Whole ? "whole"
                                : quest.show == mhf::mh4u::QuestHud::Show::None ? "none" : "normal",
                                quest.hud_state, quest.panel_state, quest.game_mode, quest.cutscene ? ", cutscene" : "", quest.still < 4 ? "updating" : "still",
                                quest.has_map ? "yes" : "no", quest.map.x, quest.map.y, quest.has_target ? "yes" : "no", quest.target.x, quest.target.y);
                }
            }
            if (std::find(memdump_frames.begin(), memdump_frames.end(), number) != memdump_frames.end()) {
                const char* dir = std::getenv("MHF_MEMDUMP_DIR");
                const std::filesystem::path folder = std::filesystem::path(dir != nullptr ? dir : "memdump") / ("frame" + std::to_string(number));
                std::filesystem::create_directories(folder);
                for (const auto& region : process.memory().regions()) {
                    if (!region.writable) continue;
                    std::vector<std::uint8_t> bytes(region.size);
                    process.memory().read(region.address, bytes.data(), bytes.size());
                    char name[32];
                    std::snprintf(name, sizeof name, "%08x.bin", region.address);
                    std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                }
                std::printf("memory written to %s\n", folder.string().c_str());
            }
            if (mhf::ctr::Sampler* sampler = mhf::ctr::global_sampler()) sampler->set_active(number >= sample_from && number < sample_to);
            if (process.screen_address(0) != last_top) { // a new picture: the title shows its other buffer
                last_top = process.screen_address(0);
                ++flips;
            }
            ++refreshes;
            if (hidden) { // the longest refresh of the report, where a stall shows that an average hides
                const auto now = std::chrono::steady_clock::now();
                longest_frame = std::max(longest_frame, std::chrono::duration<double, std::milli>(now - last_frame).count());
                last_frame = now;
            }
            if (hidden && number % 120 == 0) {
                const auto now = std::chrono::steady_clock::now();
                std::printf("frame %llu: %.1f fps, longest %.1f ms, sound queued %zu, speed %.3f, ran dry %u times\n", static_cast<unsigned long long>(number),
                            120.0 / std::chrono::duration<double>(now - clock).count(), longest_frame, host.queued_audio_frames(), static_cast<double>(sound_speed), underruns);
                longest_frame = 0;
                if (gl != nullptr && std::getenv("MHF_GL_STATS") != nullptr) {
                    std::printf("  gl over 120 frames: %s\n", gl->take_stats().c_str());
                }
                // How many of those refreshes brought a new picture, and how much of the console's time every thread waited.
                const auto& c = process.counters();
                std::printf("  the title's pictures: %llu in 120 refreshes, threads all waiting %.0f%% of the time\n",
                            static_cast<unsigned long long>(flips - last_swaps),
                            100.0 * static_cast<double>(c.idle_ticks - last_idle) / static_cast<double>(mhf::ctr::kTicksPerSecond * 120 * 100 / 5983));
                if (gl != nullptr && shown_rate != 0) {
                    const auto [pictures, longest] = gl->take_shown();
                    std::printf("  shown with those between them: %u, %.1f ms the longest\n", pictures, longest);
                }
                // What the title's code did per refresh: instructions run, those the interpreter took, and its svcs.
                if (trace_waits) std::printf("  %s\n", process.describe_waits().c_str()); // MHF_TRACE
                std::printf("  per refresh: %.2fM instructions, %.1fk interpreted, %.1fk svcs\n",
                            static_cast<double>(c.instructions - last_instructions) / 120e6, static_cast<double>(c.interpreted - last_interpreted) / 120e3,
                            static_cast<double>(c.svcs - last_svcs) / 120e3);
                last_instructions = c.instructions;
                last_interpreted = c.interpreted;
                last_svcs = c.svcs;
                last_swaps = flips;
                last_idle = c.idle_ticks;
                std::fflush(stdout);
                clock = now;
            }
            for (int screen = 0; screen < 2; ++screen) {
                int width = 0;
                int height = 0;
                screens[screen] = {};
                screens[screen].physical = process.screen_address(screen);
                const bool kept = gl != nullptr && gl->shows(screens[screen].physical);
                rgb[screen] = kept ? std::vector<std::uint8_t>{} : process.screen_rgb(screen, width, height);
                if (!rgb[screen].empty()) {
                    screens[screen].rgb = rgb[screen].data();
                    screens[screen].width = width;
                    screens[screen].height = height;
                    blit(frame, rgb[screen], width, height, screen == 0 ? 0 : kBottomLeft, screen == 0 ? 0 : 240);
                }
                if (!dump.empty() && (number % every == 0 || (live != nullptr && number == script_end))) { // both screens, one over the other as in the window
                    std::vector<std::uint8_t> picture = kept ? gl->read_screen(screens[screen].physical, width, height) : rgb[screen];
                    if (screen == 0) {
                        dump_scale = std::max(1, width / 400);
                        dump_picture.assign(static_cast<std::size_t>(kWidth) * kHeight * 3 * dump_scale * dump_scale, 0);
                    }
                    const int canvas = kWidth * dump_scale;
                    const int left = screen == 0 ? 0 : kBottomLeft * dump_scale;
                    const int top = screen == 0 ? 0 : 240 * dump_scale;
                    for (int y = 0; y < height && top + y < kHeight * dump_scale && !picture.empty(); ++y) {
                        for (int x = 0; x < width && left + x < canvas; ++x) {
                            for (int c = 0; c < 3; ++c) {
                                dump_picture[(static_cast<std::size_t>(top + y) * canvas + left + x) * 3 + c] =
                                    picture[(static_cast<std::size_t>(y) * width + x) * 3 + c];
                            }
                        }
                    }
                    if (screen == 1) {
                        char name[64];
                        std::snprintf(name, sizeof name, "frame%06llu.ppm", static_cast<unsigned long long>(number));
                        std::ofstream out(std::filesystem::path(dump) / name, std::ios::binary);
                        out << "P6\n" << canvas << ' ' << kHeight * dump_scale << "\n255\n";
                        out.write(reinterpret_cast<const char*>(dump_picture.data()), static_cast<std::streamsize>(dump_picture.size()));
                    }
                }
            }
            fresh = true;
        };

        // What the title did last, for when it stops.
        std::deque<std::string> recent;
        // MHF_TRACE=1 prints every trace line but the screens' flips as it comes (developers).
        const bool trace_all = std::getenv("MHF_TRACE") != nullptr;
        process.on_trace = [&](const std::string& line) {
            if (trace_all && line.rfind("gsp: screen", 0) != 0) std::printf("[%llu] %s\n", static_cast<unsigned long long>(frame_number), line.c_str());
            recent.push_back(line);
            if (recent.size() > 60) {
                recent.pop_front();
            }
        };

        if (mhf::ctr::Sampler* sampler = mhf::ctr::global_sampler()) sampler->add_this_thread("main");
        auto start = std::chrono::steady_clock::now();
        bool stopped = false;
        bool f9_held = false;
        bool f10_held = false;
#if defined(__ANDROID__)
        mhf::ctr::ScreenCorner corner = mhf::ctr::ScreenCorner::TopRight; // the thumbs and their buttons have the lower ones
#else
        mhf::ctr::ScreenCorner corner = mhf::ctr::ScreenCorner::BottomRight;
#endif
        mhf::ctr::ScreenPlacement placement = mhf::ctr::place_screens(layout, 400, 480, mhf::ctr::ScreenCorner::BottomRight, top_aspect);
        bool touching = false;
#if defined(__ANDROID__)
        std::uint64_t touch_until = 0; // the frame a finger's touch lasts to, at least
#endif
        bool target_held = false;
        bool paused = false;
        bool p_held = false;
        // The in-game menu (the drawing on the graphics card only): its fonts are in fonts/ beside this program, as the
        // PSP games' are beside theirs.
        const char* base = SDL_GetBasePath();
        mhf::ctr::PlayMenu menu(std::filesystem::path(base != nullptr ? base : "") / "fonts", game_name);
        menu.set_bindings(keymap, padmap);
        mhf::ctr::PlaySettings menu_settings;
        bool menu_changed_screens = false; // the menu changed the screens: they go to --controls-file at the end
        bool menu_changed_volume = false;  // and the volume
        bool menu_changed_camera = false;  // and the camera
        bool guide_held = false;
        bool writing = false;       // the title asked for text (Process::keyboard)
        bool write_held = false;
        std::string written;
        std::string written_shown; // what the card shows, to draw it again only when it changes
        bool input_latched = false; // the menu just closed: the game sees no buttons until those held are let go
        // MHF_MENU_SHOT="<frame>,<file>[,<keys>]" opens the menu at that frame (a hidden run too), presses the keys (u d l r
        // arrows, a Enter, b Esc, n and p the next and previous section), writes the window to the PPM file and ends, so that
        // the menu can be checked without anyone at the window (developers). When the keys close the menu, the window is
        // written 60 frames later: the game as it goes on with what they changed.
        std::uint64_t shot_frame = 0;
        std::string shot_file;
        std::string shot_keys;
        int shot_stage = 0; // 0 waiting, 1 open, 2 keys pressed, 3 written
        if (const char* m = std::getenv("MHF_MENU_SHOT")) {
            std::stringstream parts(m);
            std::string part;
            if (std::getline(parts, part, ',')) shot_frame = std::strtoull(part.c_str(), nullptr, 10);
            std::getline(parts, shot_file, ',');
            std::getline(parts, shot_keys, ',');
        }
        // MH4U's camera with the mouse: held right button, the mouse's motion turns it as the C-stick does, full speed
        // at --mouse-camera pointer units a frame (12 unless set).
        // The kick and the target camera are on keys the console does not have (the touch screen's panels give them):
        // the first time a run shows the quest's panels, a notice says which for 8 s (--no-quest-hud, none).
#if defined(__ANDROID__)
        bool hint_given = true; // they have buttons on the screen
#else
        bool hint_given = !quest_hud_on || hint_seen;
#endif
        bool hint_shown_now = false; // shown in this session: the controls file says so, and the launcher never asks again
        std::uint64_t hint_until = 0; // the frame the notice goes, 0 none shown
        bool mouse_looking = false;
        double mouse_moved_x = 0; // since the last turn of the loop, while it turns the camera
        double mouse_moved_y = 0;
        double mouse_last_x = 0;
        double mouse_last_y = 0;
        bool quit = false;
        mhf::host::ActionPlayer action_player;
        if (engine_known) {
            const char* const game = is_mh4u ? "mh4u" : "mh3u";
            menu.set_actions(game, actions);
            action_player.set(host, mhf::host::game_actions(game), actions, [&] {
                return is_mh4u ? mhf::mh4u::action_state(process.memory(), *mh4u_at, quest) : mhf::mh3u::QuestHud::action_state(process.memory(), quest);
            });
        }
        while (!quit && host.poll()) {
            if (live != nullptr && frame_number >= script_end && frame_number != 0) {
                std::ofstream(std::string(live) + ".at") << frame_number << std::endl;
                while (!std::filesystem::exists(live)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                script = read_script(live);
                {
                    std::ifstream in(live);
                    std::string word;
                    while (in >> word) {
                        if (word == "quit") quit = true;
                        if (word == "memdump") memdump_frames.push_back(frame_number + 1);
                        if (word.rfind("paced:", 0) == 0) {
                            paced = word.back() == '1';
                            start = std::chrono::steady_clock::now() - std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(static_cast<double>(process.ticks()) / static_cast<double>(mhf::ctr::kTicksPerSecond)));
                        }
                        if (word.rfind("rate:", 0) == 0 && gl != nullptr) {
                            shown_rate = std::atoi(word.c_str() + 5);
                            frame_rate.pictures = shown_rate != 0 ? 30 : 60;
                            frame_rate.even = shown_rate != 0;
                            gl->set_between(shown_rate / 30);
                        }
                        unsigned address = 0, value = 0;
                        if (std::sscanf(word.c_str(), "poke:%x:%x", &address, &value) == 2) process.memory().write32(address, value);
                    }
                }
                std::filesystem::remove(live);
                script_end = frame_number + 1;
                for (ScriptStep& step : script) {
                    step.from += frame_number + 1;
                    step.to += frame_number + 1;
                    script_end = std::max<std::uint64_t>(script_end, step.to);
                }
                if (quit) break;
            }
            // By the console's own clock: a press has to last so many of its frames, however fast they go by.
            const auto action_time = static_cast<std::uint64_t>(static_cast<double>(process.ticks()) * 1e6 / static_cast<double>(mhf::ctr::kTicksPerSecond));
            const mhf::host::ActionOutput acted = action_player.update(host, action_time, false, menu.is_open());
            const auto pad = host.input();
            std::vector<mhf::host::KeyEvent> key_events = host.take_key_events();
            if (shot_stage == 1 && menu.is_open()) {
                for (const char c : shot_keys) {
                    using K = mhf::host::KeyEvent::Kind;
                    const K kind = c == 'u' ? K::Up : c == 'd' ? K::Down : c == 'l' ? K::Left : c == 'r' ? K::Right : c == 'a' ? K::Enter
                                 : c == 'b' ? K::Escape : c == 'n' ? K::NextTab : K::PrevTab;
                    key_events.push_back({kind, {}});
                }
                shot_stage = 2;
            }
            // The console's software keyboard: a card over the game shows what the player writes. Enter or A gives it to the
            // title, Esc or B gives up when the title lets one.
            if (const auto& keyboard = process.keyboard(); keyboard && !writing) {
                writing = true;
                written = keyboard->text.empty() ? "Hunter" : keyboard->text;
                written_shown.clear();
                host.set_text_input(true);
                input_latched = true;
                if (hidden) process.answer_keyboard(written); // nobody is there to write
            }
            if (writing && !process.keyboard()) {
                writing = false;
                host.set_text_input(false);
                if (gl != nullptr) gl->set_overlay({}, 0, 0, 0, 0, 0, 0, 0);
            } else if (writing && !menu.is_open()) {
                const auto& keyboard = *process.keyboard();
                bool done = pad.east && !write_held, given_up = pad.south && !write_held;
                write_held = pad.east || pad.south;
                for (const auto& k : key_events) {
                    using K = mhf::host::KeyEvent::Kind;
                    if (k.kind == K::Text) {
                        if (utf16_length(written + k.text) <= keyboard.max_length) written += k.text;
                    } else if (k.kind == K::Backspace) {
                        while (!written.empty() && (static_cast<unsigned char>(written.back()) & 0xC0) == 0x80) written.pop_back();
                        if (!written.empty()) written.pop_back();
                    } else if (k.kind == K::Enter) {
                        done = true;
                    } else if (k.kind == K::Escape) {
                        given_up = true;
                    }
                }
                key_events.clear();
                input_latched = true; // the title sees no buttons until those held are let go
                if (done && !written.empty()) {
                    process.answer_keyboard(written);
                } else if (given_up && keyboard.can_cancel) {
                    process.answer_keyboard(std::nullopt);
                }
            }
            if (menu.is_open()) {
                const mhf::ctr::PlaySettings before = menu_settings;
                menu_settings.fullscreen = host.window_rect().fullscreen; // F11 works in the menu too
                const auto outcome = menu.step(host, key_events, menu_settings);
                if (menu_settings.fullscreen != host.window_rect().fullscreen) host.toggle_fullscreen();
                if (menu_settings.volume != before.volume) {
                    volume = menu_settings.volume;
                    menu_changed_volume = true;
                }
                if (menu_settings.layout != before.layout || menu_settings.corner_size != before.corner_size ||
                    menu_settings.integer_scale != before.integer_scale || menu_settings.sharp != before.sharp ||
                    menu_settings.render != before.render || menu_settings.widescreen != before.widescreen ||
                    menu_settings.hud_size != before.hud_size || menu_settings.fps != before.fps || menu_settings.native_rate != before.native_rate) {
                    hud_size = menu_settings.hud_size;
                    if (has_between) {
                        chosen_rate = menu_settings.fps;
                        shown_rate = menu_settings.native_rate ? 0 : chosen_rate;
                        frame_rate.pictures = shown_rate != 0 ? 30 : 60;
                        frame_rate.even = shown_rate != 0;
                        if (gl != nullptr) gl->set_between(shown_rate / 30);
                    } else if (menu_settings.fps != before.fps) {
                        frame_rate.pictures = menu_settings.fps;
                    }
                    if (engine_known && menu_settings.widescreen != before.widescreen) {
                        top_aspect = menu_settings.widescreen ? wide_aspect : mhf::ctr::kTopAspect;
                        mhf::mh4u::Widescreen::set(process.pica(), top_aspect);
                    }
                    layout = menu_settings.layout;
                    corner_size = menu_settings.corner_size;
                    integer_scale = menu_settings.integer_scale;
                    sharp = menu_settings.sharp;
                    if (menu_settings.render != before.render) render = menu_settings.render;
                    if (gl != nullptr) {
                        gl->set_screen_filter(sharp);
                        if (const int now = drawn_scale(); now != render_scale) {
                            render_scale = now;
                            gl->set_scale(render_scale);
                            std::printf("drawing at %dx the 3DS's size%s\n", render_scale, render == 0 ? " (automatic)" : "");
                            std::fflush(stdout);
                        }
                    }
                    menu_changed_screens = true;
                }
                if (!(menu_settings.camera == before.camera)) {
                    camera_settings = menu_settings.camera;
                    menu_changed_camera = true;
                }
                if (menu.take_action_change()) action_player.bind(host, menu.actions().map());
#if defined(__ANDROID__)
                if (menu.take_touch_edit()) android_touch_edit = true;
#endif
                if (outcome == mhf::ctr::PlayMenu::Outcome::Quit) quit = true;
                if (outcome != mhf::ctr::PlayMenu::Outcome::Open) {
                    gl->set_overlay({}, 0, 0, 0, 0, 0, 0, 0);
                    input_latched = true;
                    guide_held = true; // the guide button that closed it must not open it again
                }
                fresh = true; // shown again with or without the menu, though the game stands still
            } else if (gl != nullptr && (!hidden || (shot_stage == 0 && !shot_file.empty())) && !stopped) {
                bool escape = false;
                for (const auto& k : key_events) escape = escape || k.kind == mhf::host::KeyEvent::Kind::Escape;
                const bool shot = shot_stage == 0 && !shot_file.empty() && frame_number >= shot_frame;
                if (shot) shot_stage = 1;
                if (escape || (pad.guide && !guide_held && !hidden) || shot) {
                    menu_settings.layout = layout;
                    menu_settings.corner_size = std::clamp(corner_size, 50, 150);
                    menu_settings.integer_scale = integer_scale;
                    menu_settings.render = render;
                    menu_settings.sharp = sharp;
                    menu_settings.can_widen = engine_known;
                    menu_settings.camera = camera_settings;
                    menu_settings.hud_size = hud_size;
                    menu_settings.widescreen = top_aspect != mhf::ctr::kTopAspect;
                    menu_settings.has_between = has_between;
                    menu_settings.native_rate = shown_rate == 0;
                    menu_settings.fps = has_between ? chosen_rate : frame_rate.pictures == 30 ? 30 : 60;
                    menu_settings.volume = volume;
                    menu_settings.fullscreen = host.window_rect().fullscreen;
                    menu.look_at(action_player.look());
                    menu.open(menu_settings);
                    if (mouse_looking) {
                        mouse_looking = false;
                        host.set_relative_mouse(false);
                    }
                    touching = false;
                    fresh = true;
                }
            }
            guide_held = pad.guide;
#if defined(__ANDROID__)
            android_menu_open = menu.is_open();
#endif
            process.input.buttons = buttons(pad);
            if (input_latched) {
                if (process.input.buttons == 0) input_latched = false;
                else process.input.buttons = 0;
            }
            process.input.circle_x = pad.left_x;
            process.input.circle_y = -pad.left_y;
            mouse_moved_x = mouse_moved_y = 0;
            process.input.c_stick_x = pad.right_x;
            process.input.c_stick_y = -pad.right_y;
            if (engine_known && !hidden && !menu.is_open()) {
                const auto& acting = action_player.state();
                const bool hunting = (acting.now & mhf::host::when::kMenu) == 0 &&
                                     (action_player.mapper().uses("Mouse1", acting) || action_player.mapper().uses("Mouse2", acting));
                const bool right_held = hunting || (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK) != 0;
                if (right_held != mouse_looking) {
                    mouse_looking = right_held;
                    host.set_relative_mouse(right_held);
                    host.mouse_motion(mouse_last_x, mouse_last_y);
                }
                if (mouse_looking) {
                    double mx = 0;
                    double my = 0;
                    host.mouse_motion(mx, my);
                    mouse_moved_x = mx - mouse_last_x;
                    mouse_moved_y = my - mouse_last_y;
                    mouse_last_x = mx;
                    mouse_last_y = my;
                }
            }
            // F9 moves to the next layout of the screens. With the touch screen hidden, F9 and F10 do nothing, and F9 never
            // hides it: only the settings do.
            const bool screen_keys = layout != mhf::ctr::ScreenLayout::Hidden;
            const bool* keys = SDL_GetKeyboardState(nullptr);
            const bool f9 = keys != nullptr && keys[SDL_SCANCODE_F9];
            if (f9 && !f9_held && screen_keys) {
                layout = static_cast<mhf::ctr::ScreenLayout>((static_cast<int>(layout) + 1) % static_cast<int>(mhf::ctr::ScreenLayout::Hidden));
                std::printf("screens: %s\n", mhf::ctr::layout_name(layout));
                std::fflush(stdout);
            }
            f9_held = f9;
            // F10 moves the small screen to the next corner.
            const bool f10 = keys != nullptr && keys[SDL_SCANCODE_F10];
            if (f10 && !f10_held && screen_keys) {
                corner = static_cast<mhf::ctr::ScreenCorner>((static_cast<int>(corner) + 1) % mhf::ctr::kScreenCorners);
            }
            f10_held = f10;
            int window_width = 0;
            int window_height = 0;
            host.window_pixel_size(window_width, window_height);
            const float corner_scale = static_cast<float>(corner_size) / 100.0f;
            placement = mhf::ctr::place_screens(layout, window_width, window_height, corner, top_aspect, mhf::ctr::kCornerShare * corner_scale, integer_scale);
            // While hunting, the layouts that put the top screen first show the quest's map and target camera beside
            // it instead of the whole touch screen, and the whole touch screen for the quest menu and the big panels.
            if (quest_hud_on && (layout == mhf::ctr::ScreenLayout::TopOnly || layout == mhf::ctr::ScreenLayout::TopCorner)) {
                using Show = mhf::mh4u::QuestHud::Show;
                if (quest.show == Show::Panels) {
                    mhf::ctr::TouchPart parts[2];
                    int count = 0;
                    if (quest.has_map) parts[count++] = {quest.map.x, quest.map.y, quest.map.width, quest.map.height};
                    if (quest.has_target) parts[count++] = {quest.target.x, quest.target.y, quest.target.width, quest.target.height};
                    placement.bottom.shown = false;
                    mhf::ctr::add_views(placement, parts, count, window_width, window_height, corner == mhf::ctr::ScreenCorner::BottomRight ? mhf::ctr::ScreenCorner::TopRight : corner,
                                          mhf::ctr::kViewShare * corner_scale);
                } else if (quest.show == Show::None) {
                    placement.bottom.shown = false; // a cutscene: the touch screen is black
                } else if (quest.show == Show::Whole && layout == mhf::ctr::ScreenLayout::TopOnly) {
                    placement = mhf::ctr::place_screens(mhf::ctr::ScreenLayout::TopCorner, window_width, window_height, corner, top_aspect,
                                                        mhf::ctr::kCornerShare * corner_scale, integer_scale);
                }
            }
            for (const auto& e : menu.is_open() ? std::vector<mhf::host::MouseEvent>{} : host.take_mouse_events()) {
                // The mouse touches the bottom screen wherever the layout shows it, or a part of it shown on its own.
                int x = 0;
                int y = 0;
                const bool over = mhf::ctr::touch_at(placement, e.x, e.y, x, y);
                if (e.kind == mhf::host::MouseEvent::Kind::Down && over && !mouse_looking) touching = true;
                if (e.kind == mhf::host::MouseEvent::Kind::Up) touching = false;
                if (over) {
                    process.input.touch_x = static_cast<std::uint16_t>(x);
                    process.input.touch_y = static_cast<std::uint16_t>(y);
                }
            }
            process.input.touching = touching;
#if defined(__ANDROID__)
            {
                const std::lock_guard lock(android_touch_mutex);
                android_placement = placement;
                if (std::exchange(android_touch.fresh, false)) touch_until = frame_number + 4; // a quick tap is seen all the same
                if ((android_touch.down || frame_number < touch_until) && !menu.is_open()) {
                    process.input.touching = true;
                    process.input.touch_x = static_cast<std::uint16_t>(android_touch.x);
                    process.input.touch_y = static_cast<std::uint16_t>(android_touch.y);
                }
            }
#endif
            std::optional<std::pair<int, int>> tap; // 3 Ultimate: where the touch screen has what a key asks for
            if (engine_known) {
                // The kick (F, or a click of the left stick) and the target camera (T, or the right stick), which only
                // the touch screen's panels give on the console.
                const auto free = [&](std::string_view input) { return !action_player.mapper().uses(input, action_player.state()); };
                bool kick = (keys != nullptr && keys[SDL_SCANCODE_F] && free("KeyF")) || (acted.buttons & mhf::mh4u::kActionKick) != 0;
                bool target = (keys != nullptr && keys[SDL_SCANCODE_T] && free("KeyT")) || (acted.buttons & mhf::mh4u::kActionTarget) != 0;
                for (const ScriptStep& step : script) {
                    if (frame_number < step.from || frame_number >= step.to) continue;
                    kick = kick || step.kick;
                    target = target || step.target;
                }
                int pad_count = 0;
                if (SDL_JoystickID* pads = SDL_GetGamepads(&pad_count)) {
                    for (int i = 0; i < pad_count; ++i) {
                        if (SDL_Gamepad* g = SDL_GetGamepadFromID(pads[i])) {
                            kick = kick || (free("pad.left_stick") && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_STICK));
                            target = target || (free("pad.right_stick") && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_STICK));
                        }
                    }
                    SDL_free(pads);
                }
                if (is_mh3u) {
                    if (kick) tap = mhf::mh3u::QuestHud::kick_at(quest);
                    if (target) tap = mhf::mh3u::QuestHud::target_at(quest);
                } else {
                    if (kick) mhf::mh4u::QuestHud::kick(process.memory(), *mh4u_at);
                    if (target && !target_held) mhf::mh4u::QuestHud::target(process.memory(), *mh4u_at);
                }
                target_held = target;
            }
            if (press_a != 0) {
                process.input.buttons = frame_number % press_a < 10 ? 1 : 0;
            }
            if (!script.empty() && frame_number < script_end) { // after its last step the controls are the player's again
                process.input = {};
                for (const ScriptStep& step : script) {
                    if (frame_number < step.from || frame_number >= step.to) continue;
                    process.input.buttons |= step.buttons;
                    if (step.circle_x != 0 || step.circle_y != 0) {
                        process.input.circle_x = step.circle_x;
                        process.input.circle_y = step.circle_y;
                    }
                    if (step.c_x != 0 || step.c_y != 0) {
                        process.input.c_stick_x = step.c_x;
                        process.input.c_stick_y = step.c_y;
                    }
                    process.input.zl = process.input.zl || step.zl;
                    process.input.zr = process.input.zr || step.zr;
                    if (step.touching) {
                        process.input.touching = true;
                        process.input.touch_x = static_cast<std::uint16_t>(step.touch_x);
                        process.input.touch_y = static_cast<std::uint16_t>(step.touch_y);
                    }
                }
            }
            if (tap && !process.input.touching) {
                process.input.touching = true;
                process.input.touch_x = static_cast<std::uint16_t>(tap->first);
                process.input.touch_y = static_cast<std::uint16_t>(tap->second);
            }
            process.input.buttons |= acted.buttons & 0xFFF;
            if (acted.stick_x != 0) process.input.circle_x = static_cast<float>(acted.stick_x);
            if (acted.stick_y != 0) process.input.circle_y = static_cast<float>(-acted.stick_y);
            if (acted.right_x != 0.0f) process.input.c_stick_x = acted.right_x;
            if (acted.right_y != 0.0f) process.input.c_stick_y = -acted.right_y;
            // The camera and the aim, by the right stick and the mouse (mh4u/analog_camera.hpp), for as long as the title has
            // run since the last time. Where the camera is not theirs, the mouse is the stick.
            if (engine_known && !menu.is_open()) {
                auto& input = process.input;
                camera_mouse.first += mouse_moved_x;
                camera_mouse.second += mouse_moved_y;
                if (const std::uint64_t now = process.ticks(); now != camera_ticks) {
                    const double sixtieths = static_cast<double>(now - camera_ticks) * 60.0 / static_cast<double>(mhf::ctr::kTicksPerSecond);
                    camera_ticks = now;
                    camera_taken = analog_camera.step(process.memory(), camera_settings,
                                                      {input.c_stick_x, input.c_stick_y, static_cast<float>(camera_mouse.first), static_cast<float>(camera_mouse.second)},
                                                      static_cast<float>(std::min(sixtieths, 4.0)));
                    camera_mouse = {};
                }
                if (camera_taken.stick) input.c_stick_x = input.c_stick_y = 0;
                if (!camera_taken.mouse) {
                    const double full = mouse_full * 100.0 / camera_settings.mouse_speed;
                    const float sx = static_cast<float>(std::clamp(mouse_moved_x / full, -1.0, 1.0));
                    const float sy = static_cast<float>(std::clamp(-mouse_moved_y / full, -1.0, 1.0));
                    if (std::fabs(sx) > std::fabs(input.c_stick_x)) input.c_stick_x = sx;
                    if (std::fabs(sy) > std::fabs(input.c_stick_y)) input.c_stick_y = sy;
                }
            }
            if (frames != 0 && frame_number >= frames) {
                break;
            }

            // No faster than the console, and a slow moment is not made up for by rushing afterwards.
            const double guest = static_cast<double>(process.ticks()) / static_cast<double>(mhf::ctr::kTicksPerSecond);
            const double real = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (real - guest > 0.1) {
                start += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(real - guest));
            }
            // P pauses and goes on, and the in-game menu pauses while it is open. Either way the clock starts again from
            // where the game is, so that nothing waits or rushes afterwards.
            const bool p_key = !hidden && !menu.is_open() && keys != nullptr && keys[SDL_SCANCODE_P];
            if (p_key && !p_held) {
                paused = !paused;
                std::printf("%s\n", paused ? "paused" : "going on");
                std::fflush(stdout);
            }
            p_held = p_key;
            const bool halted = paused || menu.is_open();
            if (halted) {
                start = std::chrono::steady_clock::now() - std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(guest));
            }
            const bool ahead = paced && guest > real;

            if (!stopped && !ahead && !halted) {
                if (quest_hud_on) {
                    // Whole is the quest menu, whose pieces stand where the HUD's do: it keeps its size.
                    mhf::mh4u::HudSize::set(process.pica(), hud_size, quest.show == mhf::mh4u::QuestHud::Show::Panels,
                                            mhf::mh4u::Widescreen::layout_width(), is_mh3u);
                }
                const mhf::ctr::Stop stop = process.run(50'000'000, true);
                if (stop.kind != mhf::ctr::Stop::Kind::Budget) {
                    for (const std::string& line : recent) {
                        std::printf("  %s\n", line.c_str());
                    }
                    std::printf("stopped: %s\n", stop.message.c_str());
                    std::fflush(stdout);
                    stopped = true;
                    if (hidden) quit = true; // nobody is there to see it
                    if (!hidden) { // rather than a picture that no longer moves
                        const std::string text = "The game stopped and cannot go on.\n\n" + stop.message +
                                                 (mods_path.empty() ? "" : "\n\nMods are on: one of them may be the cause. Game settings > Mods turns them off.") +
                                                 "\n\nThe console window has the details.";
                        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, game_name.c_str(), text.c_str(), nullptr);
                    }
                }
            }
            std::vector<std::int16_t> sound = process.take_audio();
            if (paced) {
                // The device plays on whatever happens here, so it gets a cushion to live on through a late frame, filled
                // again if it ever runs dry. Time the game loses is made up without changing the sound's pitch
                // (host/audio_stretch.hpp).
                const std::size_t waiting = waiting_sound.size();
                waiting_sound.insert(waiting_sound.end(), sound.begin(), sound.end());
                if (volume < 100) { // the player's volume, on what the device plays only
                    for (std::size_t i = waiting; i < waiting_sound.size(); ++i) {
                        waiting_sound[i] = static_cast<std::int16_t>(waiting_sound[i] * volume / 100);
                    }
                }
                sound_made += sound.size() / 2;
                if (!sound.empty()) {
                    const auto now = std::chrono::steady_clock::now();
                    longest_gap = std::max(longest_gap, std::chrono::duration<double>(now - last_sound).count());
                    last_sound = now;
                }
                const std::size_t queued = host.queued_audio_frames();
                lowest_queue = std::min(lowest_queue, queued);
                if (std::chrono::steady_clock::now() >= next_report) { // what the device went through, for the log
                    std::printf("sound: lowest queue %zu of %zu frames, speed %.3f, ran dry %u times, made %.1f%% of real time, longest wait %.0f ms, stretched %+d ms\n", lowest_queue, cushion,
                                static_cast<double>(sound_speed), underruns, static_cast<double>(sound_made) * 100.0 / (32728.0 * 10.0), longest_gap * 1000.0, stretched * 1000 / 32728);
                    stretched = 0;
                    const std::uint64_t idle = process.counters().idle_ticks;
                    std::printf("[perf] %.1f of 59.8 refreshes a second, %.1f new pictures, the title waiting %.0f%% of its time\n",
                                static_cast<double>(refreshes - reported_refreshes) / 10.0, static_cast<double>(flips - reported_flips) / 10.0,
                                refreshes == reported_refreshes ? 0.0
                                    : 100.0 * static_cast<double>(idle - reported_idle) / (static_cast<double>(mhf::ctr::kTicksPerSecond) / 59.83 * static_cast<double>(refreshes - reported_refreshes)));
                    reported_refreshes = refreshes;
                    reported_flips = flips;
                    reported_idle = idle;
                    if (gl != nullptr && std::getenv("MHF_GL_STATS") != nullptr) std::printf("  gl: %s\n", gl->take_stats().c_str());
                    std::fflush(stdout);
                    lowest_queue = ~std::size_t{0};
                    sound_made = 0;
                    longest_gap = 0;
                    next_report = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                }
                // Not 0: SDL's resampler holds a few frames back, so a stream with nothing left to play never reads empty, and
                // feeding one that has run out frame by frame leaves a hole whenever the device asks between two frames.
                if (queued < kSoundDry && sound_started && !filling) {
                    ++underruns;
                    filling = true;
                }
                // Filling again is silence heard, so it waits for half a cushion, and the speed brings the other half.
                if (!filling || waiting_sound.size() / 2 >= (sound_started ? cushion / 2 : cushion)) {
                    if (!waiting_sound.empty()) {
                        if (cushion != 0) {
                            using Want = mhf::host::AudioStretch::Want;
                            if (filling) stretch.reset();
                            const float level = static_cast<float>(queued) / static_cast<float>(cushion);
                            const bool low = sound_started && level < 0.4f;
                            const Want want = low || sound_level < 0.75f ? Want::Longer : sound_level > 1.6f ? Want::Shorter : Want::AsIs;
                            stretched += stretch.next(waiting_sound, want, low);
                        }
                        host.queue_audio(waiting_sound.data(), waiting_sound.size() / 2);
                        waiting_sound.clear();
                        sound_started = true;
                    }
                    filling = false;
                }
                if (cushion != 0) {
                    // The game's clock and the device's differ a little: a speed too close to 1 to be heard keeps them together.
                    const auto now = std::chrono::steady_clock::now();
                    const float elapsed = std::min(std::chrono::duration<float>(now - last_level).count(), 0.1f);
                    last_level = now;
                    const float level = static_cast<float>(queued) / static_cast<float>(cushion);
                    if (sound_started && !filling) sound_level += (level - sound_level) * std::min(elapsed * 5.0f, 1.0f);
                    else sound_level = 1.0f;
                    sound_speed = std::clamp(1.0f + (sound_level - 1.0f) * 0.015f, 0.994f, 1.006f);
                    host.set_audio_speed(sound_speed);
                }
            }
            if (!wav.empty()) {
                kept_sound.insert(kept_sound.end(), sound.begin(), sound.end());
            }
            if (menu.is_open() && gl != nullptr) {
                int shown_width = 0;
                int shown_height = 0;
                host.window_pixel_size(shown_width, shown_height);
                std::vector<std::uint32_t> pixels;
                int width = 0;
                int height = 0;
                float place[4] = {};
                if (menu.picture(shown_width, shown_height, pixels, width, height, place)) {
                    gl->set_overlay(std::move(pixels), width, height, place[0], place[1], place[2], place[3], 0.55f);
                }
            }
            if (gl != nullptr && !menu.is_open() && writing && process.keyboard()) {
                int shown_width = 0;
                int shown_height = 0;
                host.window_pixel_size(shown_width, shown_height);
                const auto& keyboard = *process.keyboard();
                const std::string title = written + "_";
                const std::string detail = !keyboard.error.empty() ? keyboard.error : !keyboard.hint.empty() ? keyboard.hint : keyboard.can_cancel ? "Enter: OK. Esc: Cancel." : "Enter: OK.";
                if (const std::string now = title + "\n" + detail + std::to_string(shown_width) + "x" + std::to_string(shown_height); now != written_shown) {
                    written_shown = now;
                    std::vector<std::uint32_t> pixels;
                    int width = 0;
                    int height = 0;
                    float place[4] = {};
                    if (menu.notice(title, detail, shown_width, shown_height, pixels, width, height, place)) {
                        gl->set_overlay(std::move(pixels), width, height, place[0], place[1], place[2], place[3], 0.35f);
                    }
                }
            } else if (gl != nullptr && !menu.is_open()) {
                if (!hint_given && quest.show == mhf::mh4u::QuestHud::Show::Panels) {
                    hint_given = true;
                    int shown_width = 0;
                    int shown_height = 0;
                    host.window_pixel_size(shown_width, shown_height);
                    std::vector<std::uint32_t> pixels;
                    int width = 0;
                    int height = 0;
                    float place[4] = {};
                    if (menu.notice("Kick: F or L3", "Target camera: T or R3. Menu: Esc or the guide button.", shown_width, shown_height, pixels,
                                    width, height, place)) {
                        gl->set_overlay(std::move(pixels), width, height, place[0], place[1], place[2], place[3], 0.0f);
                        hint_until = frame_number + 480;
                        hint_shown_now = true;
                    }
                } else if (hint_until != 0 && frame_number >= hint_until) {
                    gl->set_overlay({}, 0, 0, 0, 0, 0, 0, 0);
                    hint_until = 0;
                }
            } else if (menu.is_open()) {
                hint_until = 0; // the menu's picture took its place, and closing it takes everything down
            }
            if (fresh) {
                if (gl != nullptr) {
                    if (!window_dump.empty() && ((frames != 0 && frame_number + 1 >= frames) || (live != nullptr && frame_number + 1 >= script_end))) {
                        gl->dump_window(window_dump);
                    }
                    if (shot_stage == 2 && (menu.is_open() || frame_number >= shot_frame + 60)) {
                        gl->dump_window(shot_file);
                        shot_stage = 3;
                        quit = true;
                    }
                    gl->present(screens[0], screens[1], placement);
                } else {
                    host.present(frame.data(), kWidth, kHeight, kWidth);
                }
                fresh = false;
            }
            if (stopped || ahead || halted) {
                std::this_thread::sleep_for(std::chrono::milliseconds(stopped || halted ? 16 : 1));
            }
        }
        // What the in-game menu changed, for the launcher to keep (it reads the file when the game ends).
        if ((menu_changed_screens || menu_changed_volume || menu_changed_camera || menu.bindings_changed() || menu.actions().changed() || hint_shown_now) && !controls_file.empty()) {
            std::ofstream out(controls_file, std::ios::binary | std::ios::trunc);
            if (hint_shown_now) out << "option.controlsHintSeen=true\n";
            if (menu_changed_volume) out << "volume=" << volume << "\n";
            if (menu_changed_camera) {
                out << "option.analogCamera=" << (camera_settings.analog ? "true" : "false") << "\n";
                out << "option.analogCameraTurnSpeed=" << camera_settings.turn_speed << "\n";
                out << "option.analogCameraTiltSpeed=" << camera_settings.tilt_speed << "\n";
                out << "option.analogAimSpeed=" << camera_settings.aim_speed << "\n";
                out << "option.mouseCameraSpeed=" << camera_settings.mouse_speed << "\n";
            }
            if (menu_changed_screens) {
                out << "option.screenLayout=" << mhf::ctr::layout_name(layout) << "\n";
                out << "option.cornerSize=" << corner_size << "\n";
                out << "option.renderScale=" << render << "\n";
                out << "option.integerScale=" << (integer_scale ? "true" : "false") << "\n";
                if (quest_hud_on) out << "hud-size=" << hud_size << "\n";
                if (engine_known) out << "option.widescreen=" << (top_aspect != mhf::ctr::kTopAspect ? "true" : "false") << "\n";
                if (has_between) {
                    out << "option.fps=" << chosen_rate << "\n";
                    out << "option.nativeFrameRate=" << (shown_rate == 0 ? "true" : "false") << "\n";
                } else if (engine_known) {
                    out << "option.frameCap=" << (frame_rate.pictures == 30 ? 30 : 60) << "\n";
                }
                out << "option.screenFilter=" << (sharp ? "sharp" : "smooth") << "\n";
            }
            if (menu.actions().changed()) out << "actions=" << mhf::host::format_action_map(menu.actions().map()) << "\n";
            if (menu.bindings_changed()) {
                out << "keymap=" << mhf::host::format_keymap(menu.keys()) << "\n";
                out << "padmap=" << mhf::host::format_padmap(menu.pad()) << "\n";
            }
        }
        if (!wav.empty()) {
            write_wav(wav, kept_sound);
        }
        if (mhf::ctr::Sampler* sampler = mhf::ctr::global_sampler()) sampler->report(40);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}

#if defined(__ANDROID__)
// The touch controls (platforms/android/touch_pad.cpp) have the buttons of this console, leave the touch screen's own part of
// the window to it, step aside while the menu takes the touches, and are edited when the menu asks for it.
#define MHF_FOR_APP extern "C" __attribute__((visibility("default")))
MHF_FOR_APP bool mhf_android_3ds_pad() { return true; }
MHF_FOR_APP bool mhf_android_menu_open() { return android_menu_open.load(); }
MHF_FOR_APP bool mhf_android_take_touch_edit() { return android_touch_edit.exchange(false); }
// A point of the window, in fractions of it from its top left: whether the touch screen is there.
MHF_FOR_APP bool mhf_android_touch_screen_at(float x, float y) {
    const std::lock_guard lock(android_touch_mutex);
    int tx = 0;
    int ty = 0;
    return mhf::ctr::touch_at(android_placement, x, y, tx, ty);
}
// The finger that touches it now: where, or no longer (`down` false).
MHF_FOR_APP void mhf_android_touch_screen(float x, float y, bool down) {
    const std::lock_guard lock(android_touch_mutex);
    if (down) {
        (void)mhf::ctr::touch_at(android_placement, x, y, android_touch.x, android_touch.y); // past its edge: the last place on it
        android_touch.fresh = android_touch.fresh || !android_touch.down;
    }
    android_touch.down = down;
}
#endif
