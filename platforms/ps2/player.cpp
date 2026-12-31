// A PlayStation 2 game in a window.
//
//   <program> --iso <image> --saves <folder> [--scale 1..10] [--fps 30..180]
//             [--texture-filter auto|linear|nearest] [--fullscreen] [--widescreen] [--volume 0..100] [--keymap <keys>]
//             [--padmap <buttons>] [--actions <advanced controls>] [--controls-file <file>]
//             [--mods <list>] [--texture-pack <folder> [--pack-mipmaps] [--anisotropy 1|2|4|8|16]] [--dump-textures <folder>]
//             [the game's options] [--hidden] [--seconds <n>]
//
// The list of mods has a line for each file that takes the place of one of the disc's (tools/modded_disc.hpp):
//   file DATA.BIN/0/123=<path>
//
// The memory card is <saves>/mc0.ps2. The in-game menu (Esc or the guide button) changes the settings while playing, and
// what it changed is written to --controls-file for the launcher. --hidden and --seconds are for tests, and so are
//   MHF_MENU_SHOT="<frame>,<file>[,<keys>]"  opens the menu at that frame, presses the keys (u d l r arrows, a Enter,
//                                            b Esc, n p sections), writes the window to the PPM file and ends;
//   MHF_WINDOW_DUMP="<folder>,<seconds>[,<width>x<height>]"  writes the window there every so often; the size is the
//                                            window's too.

#include "player.hpp"

#include "texture_pack.hpp"

#include "achievements/achievements.hpp"
#include "achievements/sounds.hpp"
#include "base/version.hpp"
#include "host/action_player.hpp"
#include "host/cores.hpp"
#include "host/game_actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "host/sdl_host.hpp"
#include "modded_disc.hpp"
#include "play_menu.hpp"
#include "screen.hpp"

#include "changed_code.hpp"
#include "ps2_runtime.h"
#include "runtime/ps2_disc_image.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::ps2 {
namespace {

constexpr int kSoundRate = 48000;

std::filesystem::path path_from(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

// The game's sound on a stream of its own that asks for it as the device plays: the console is what makes it on time.
class Sound {
public:
    explicit Sound(int volume) : volume_(volume) {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, kSoundRate};
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &Sound::fill, this);
        if (stream_ == nullptr) std::fprintf(stderr, "[ps2] no sound: %s\n", SDL_GetError());
        else SDL_ResumeAudioStreamDevice(stream_);
    }
    ~Sound() {
        if (stream_ != nullptr) SDL_DestroyAudioStream(stream_);
    }
    Sound(const Sound&) = delete;
    Sound& operator=(const Sound&) = delete;

    void set_volume(int percent) { volume_ = percent; }
    void set_paused(bool paused) { paused_ = paused; }
    void play(std::shared_ptr<const std::vector<std::int16_t>> stereo) {
        const std::lock_guard lock(mutex_);
        over_.push_back({std::move(stereo), 0});
    }

private:
    struct Over {
        std::shared_ptr<const std::vector<std::int16_t>> samples;
        std::size_t at = 0;
    };

    static void SDLCALL fill(void* self, SDL_AudioStream* stream, int needed, int /*total*/) {
        if (needed > 0) static_cast<Sound*>(self)->make(stream, static_cast<std::size_t>(needed) / 4 + 1);
    }

    void make(SDL_AudioStream* stream, std::size_t frames) {
        buffer_.assign(frames * 2, 0);
        if (!paused_) spu2AudioPop(buffer_.data(), frames);
        const int volume = volume_;
        const std::lock_guard lock(mutex_);
        for (std::size_t i = 0; i < buffer_.size(); ++i) {
            int sample = buffer_[i];
            for (Over& o : over_) {
                if (o.at < o.samples->size()) sample += (*o.samples)[o.at++];
            }
            buffer_[i] = static_cast<std::int16_t>(std::clamp(sample * volume / 100, -32768, 32767));
        }
        std::erase_if(over_, [](const Over& o) { return o.at >= o.samples->size(); });
        SDL_PutAudioStreamData(stream, buffer_.data(), static_cast<int>(buffer_.size() * sizeof(std::int16_t)));
    }

    SDL_AudioStream* stream_{};
    std::atomic<int> volume_;
    std::atomic<bool> paused_{false};
    std::mutex mutex_;
    std::vector<Over> over_;
    std::vector<std::int16_t> buffer_;
};

// RetroAchievements' cards and its progress indicator, and the game's own notices, one card at a time, in the window's
// top right corner.
class Corner {
public:
    Corner(const std::filesystem::path& fonts, Sound& sound) : fonts_(fonts), sound_(sound) {}

    // From any thread.
    void post(achievements::Notice n) {
        using Kind = achievements::Notice::Kind;
        if (n.kind != Kind::progress && n.kind != Kind::progress_done) {
            std::fprintf(stderr, "[notice] %s | %s | %s\n", n.eyebrow.c_str(), n.title.c_str(), n.detail.c_str());
        }
        if (n.kind == Kind::unlocked) sound_.play(std::make_shared<const std::vector<std::int16_t>>(achievements::unlock_sound(kSoundRate)));
        if (n.kind == Kind::completed) sound_.play(std::make_shared<const std::vector<std::int16_t>>(achievements::completion_sound(kSoundRate)));
        const std::lock_guard lock(mutex_);
        if (n.kind == Kind::progress || n.kind == Kind::progress_done) {
            indicator_.reset();
            if (n.kind == Kind::progress) indicator_ = std::move(n);
            indicator_until_ = Clock::now() + std::chrono::seconds(3);
            changed_ = true;
        } else if (waiting_.size() < 16) {
            waiting_.push_back(std::move(n));
        }
    }

    // Puts the screen's overlay up to date. True when the window has to be drawn again.
    bool update(Screen& screen, int width, int height) {
        const std::lock_guard lock(mutex_);
        const auto now = Clock::now();
        if (card_ && now >= card_until_) {
            card_.reset();
            changed_ = true;
        }
        if (indicator_ && now >= indicator_until_) {
            indicator_.reset();
            changed_ = true;
        }
        if (!card_ && !waiting_.empty()) {
            card_ = std::move(waiting_.front());
            waiting_.pop_front();
            card_until_ = now + std::chrono::seconds(std::clamp(card_->seconds, 1, 30));
            changed_ = true;
        }
        if (width != width_ || height != height_) changed_ = changed_ || card_ || indicator_;
        if (!changed_) return false;
        changed_ = false;
        width_ = width;
        height_ = height;
        if (!card_ && !indicator_) {
            screen.set_overlay({}, 0, 0, nullptr, 0);
            return true;
        }
        if (!renderer_) renderer_ = std::make_unique<overlay::MenuRenderer>(fonts_);
        overlay::MenuRenderer::CornerCard card;
        overlay::MenuRenderer::CornerIndicator indicator;
        if (card_) {
            card.eyebrow = card_->eyebrow;
            card.title = card_->title;
            card.detail = card_->detail;
            card.icon = card_->badge.size > 0 ? card_->badge.pixels.data() : nullptr;
            card.icon_size = card_->badge.size;
        }
        if (indicator_) {
            indicator.text = indicator_->detail;
            indicator.name = indicator_->title;
            indicator.icon = indicator_->badge.size > 0 ? indicator_->badge.pixels.data() : nullptr;
            indicator.icon_size = indicator_->badge.size;
        }
        // The overlay's canvas (480x272) at the window's height, against its right side.
        const int canvas_height = height, canvas_width = height * 480 / 272;
        std::vector<std::uint32_t> pixels;
        if (!renderer_->render_corner(card_ ? &card : nullptr, indicator_ ? &indicator : nullptr, canvas_width, canvas_height, pixels)) return false;
        const float place[4] = {1.0f - static_cast<float>(canvas_width) / static_cast<float>(width), 0, 1, 1};
        screen.set_overlay(pixels, canvas_width, canvas_height, place, 0);
        return true;
    }

    // The menu had the overlay: what was up goes up again.
    void show_again() {
        const std::lock_guard lock(mutex_);
        changed_ = true;
    }

private:
    using Clock = std::chrono::steady_clock;
    std::filesystem::path fonts_;
    Sound& sound_;
    std::mutex mutex_;
    std::deque<achievements::Notice> waiting_;
    std::optional<achievements::Notice> card_, indicator_;
    Clock::time_point card_until_{}, indicator_until_{};
    bool changed_ = false;
    int width_ = 0, height_ = 0;
    std::unique_ptr<overlay::MenuRenderer> renderer_;
};

std::mutex notify_mutex;
Corner* notify_corner = nullptr; // while a game runs

// How many times wider than the console's 4:3 the picture is shown in a window of this size.
float stretch_for(bool widescreen, int width, int height) {
    if (!widescreen || width <= 0 || height <= 0) return 1;
    return std::clamp(static_cast<float>(width) / static_cast<float>(height) / (4.0f / 3.0f), 1.0f, (32.0f / 9.0f) / (4.0f / 3.0f));
}

#if defined(__ANDROID__)
// What the app's touch controls ask the game (platforms/android/touch_pad.cpp).
std::atomic<bool> android_menu_open{false}, android_touch_edit{false};

// Android takes the window away while the app is in the background: SDL then holds this program's thread, the one that
// draws the window, and the console waits too.
struct Background {
    PS2Runtime& runtime;
    std::atomic<bool> away{false}, back{false};
    explicit Background(PS2Runtime& console) : runtime(console) { SDL_AddEventWatch(&Background::watch, this); }
    ~Background() { SDL_RemoveEventWatch(&Background::watch, this); }
    Background(const Background&) = delete;
    Background& operator=(const Background&) = delete;
    static bool SDLCALL watch(void* self, SDL_Event* event) {
        auto& b = *static_cast<Background*>(self);
        if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND && !b.away.exchange(true)) b.runtime.setPaused(true);
        if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND && b.away.exchange(false)) b.back = true;
        return true;
    }
};
#endif

std::string take_env(const char* name) {
    const char* value = SDL_getenv(name);
    std::string out = value != nullptr ? value : "";
    if (value != nullptr) SDL_unsetenv_unsafe(name);
#if defined(_WIN32)
    if (value != nullptr) _putenv_s(name, "");
#endif
    return out;
}

// The player's RetroAchievements, when the launcher gave a sign-in (docs/21-retroachievements.md).
std::unique_ptr<achievements::Session> start_achievements(PS2Runtime& runtime, Corner& corner) {
    achievements::Options o;
    o.username = take_env("MHF_RA_USER");
    o.token = take_env("MHF_RA_TOKEN");
    o.host = take_env("MHF_RA_HOST");
    PS2DiscImage* disc = PS2DiscImage::current();
    PS2DiscImage::Entry entry;
    if (o.username.empty() || o.token.empty() || disc == nullptr || !disc->find(runtime.bootFile(), entry)) return nullptr;
    o.game_hash = achievements::ps2_disc_hash(runtime.bootFile(), disc->readFile(entry));
    o.version = std::string(mhf::version());
    o.console = achievements::kConsolePs2;
    // RetroAchievements' addresses: the main memory from 0, then the scratchpad.
    o.read_memory = [&runtime](std::uint32_t address, std::uint8_t* buffer, std::uint32_t size) -> std::uint32_t {
        const bool scratchpad = address >= PS2_RAM_SIZE;
        const std::uint32_t at = scratchpad ? address - PS2_RAM_SIZE : address;
        const std::uint32_t end = scratchpad ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
        if (at >= end) return 0;
        const std::uint32_t n = std::min(size, end - at);
        std::memcpy(buffer, (scratchpad ? runtime.memory().getScratchpad() : runtime.memory().getRDRAM()) + at, n);
        return n;
    };
    o.notify = [&corner](achievements::Notice n) { corner.post(std::move(n)); };
    o.log = [](std::string_view line) { std::fprintf(stderr, "[achievements] %.*s\n", static_cast<int>(line.size()), line.data()); };
    return std::make_unique<achievements::Session>(std::move(o));
}

bool binds(const host::PadBindings& pad, std::string_view source) {
    return std::ranges::any_of(host::kPadActions, [&](std::string_view action) {
        const std::string* value = host::pad_binding(pad, action);
        return value != nullptr && ("+" + *value + "+").find("+" + std::string(source) + "+") != std::string::npos;
    });
}

bool binds(const host::KeyBindings& keys, std::string_view key) {
    return std::ranges::any_of(host::kKeyActions, [&](std::string_view action) {
        const std::string* value = host::key_binding(keys, action);
        return value != nullptr && *value == key;
    });
}

struct Controls {
    std::uint16_t held = 0;
    float lx = 0, ly = 0, rx = 0, ry = 0;
};

// What the player holds: the bindings every console has, and the buttons only this one has, on the triggers, the sticks'
// clicks and a few keys, unless the player bound those to something.
Controls read_controls(const host::GamepadState& p, const host::KeyBindings& keys, const host::PadBindings& pad) {
    using B = PSPadBackend;
    Controls c;
    const auto hold = [&c](bool on, std::uint16_t button) {
        if (on) c.held |= button;
    };
    hold(p.south, B::Cross);
    hold(p.east, B::Circle);
    hold(p.west, B::Square);
    hold(p.north, B::Triangle);
    hold(p.left_shoulder, B::L1);
    hold(p.right_shoulder, B::R1);
    hold(p.start, B::Start);
    hold(p.select, B::Select);
    hold(p.up, B::Up);
    hold(p.down, B::Down);
    hold(p.left, B::Left);
    hold(p.right, B::Right);
    c.lx = p.left_x;
    c.ly = p.left_y;
    c.rx = p.right_x;
    c.ry = p.right_y;

    const bool l2 = !binds(pad, "left_trigger"), r2 = !binds(pad, "right_trigger");
    const bool l3 = !binds(pad, "left_stick"), r3 = !binds(pad, "right_stick");
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) {
            SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);
            if (g == nullptr) continue;
            hold(l2 && SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000, B::L2);
            hold(r2 && SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000, B::R2);
            hold(l3 && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_STICK), B::L3);
            hold(r3 && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_STICK), B::R3);
        }
        SDL_free(ids);
    }
    if (const bool* down = SDL_GetKeyboardState(nullptr)) {
        const auto key = [&](SDL_Scancode code, std::string_view name) { return down[code] && !binds(keys, name); };
        hold(key(SDL_SCANCODE_Z, "KeyZ"), B::L2);
        hold(key(SDL_SCANCODE_C, "KeyC"), B::R2);
        hold(key(SDL_SCANCODE_F, "KeyF"), B::L3);
        hold(key(SDL_SCANCODE_T, "KeyT"), B::R3);
        if (key(SDL_SCANCODE_KP_4, "Numpad4")) c.rx = -1;
        if (key(SDL_SCANCODE_KP_6, "Numpad6")) c.rx = 1;
        if (key(SDL_SCANCODE_KP_8, "Numpad8")) c.ry = -1;
        if (key(SDL_SCANCODE_KP_2, "Numpad2")) c.ry = 1;
    }
    return c;
}

std::uint8_t axis(float v) { return static_cast<std::uint8_t>(std::clamp(128.0f + v * 127.0f, 0.0f, 255.0f)); }

constexpr std::string_view kFilters[] = {"auto", "linear", "nearest"};

struct Arguments {
    std::string iso, saves, controls_file, mods;
    PlaySettings settings;
    TexturePackOptions pack;
    host::KeyBindings keys;
    host::PadBindings pad = console_pad({});
    std::vector<host::ActionBindings> actions;
    bool hidden = false;
    int seconds = 0;
};

// False (and says why) when they cannot be used.
bool parse(int argc, char** argv, Arguments& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const auto option = std::ranges::find_if(a.settings.options, [&](const GameOption& o) { return arg == "--" + o.flag; });
        if (option != a.settings.options.end() && !option->slider) {
            option->value = 1;
            continue;
        }
        if (arg == "--fullscreen") {
            a.settings.fullscreen = true;
            continue;
        }
        if (arg == "--widescreen") {
            a.settings.widescreen = true;
            continue;
        }
        if (arg == "--pack-mipmaps") {
            a.pack.mipmaps = true;
            continue;
        }
        if (arg == "--hidden") {
            a.hidden = true;
            continue;
        }
        if (i + 1 >= argc) {
            std::fprintf(stderr, "unknown option, or one without its value: %s\n", argv[i]);
            return false;
        }
        const std::string value = argv[++i];
        if (option != a.settings.options.end()) option->value = std::clamp(std::atoi(value.c_str()), option->min, option->max);
        else if (arg == "--iso") a.iso = value;
        else if (arg == "--saves") a.saves = value;
        else if (arg == "--scale") a.settings.scale = std::clamp(std::atoi(value.c_str()), 1, kMaxScale);
        else if (arg == "--fps") a.settings.fps = std::clamp((std::atoi(value.c_str()) + kFpsStep / 2) / kFpsStep, 1, kMaxFps / kFpsStep) * kFpsStep;
        else if (arg == "--texture-filter") a.settings.texture_filter = static_cast<int>(std::max<std::ptrdiff_t>(0, std::ranges::find(kFilters, value) - std::begin(kFilters)) % 3);
        else if (arg == "--volume") a.settings.volume = std::clamp(std::atoi(value.c_str()), 0, 100);
        else if (arg == "--keymap") a.keys = host::parse_keymap(value);
        else if (arg == "--padmap") a.pad = console_pad(host::parse_padmap(value));
        else if (arg == "--actions") a.actions = host::parse_action_map(value);
        else if (arg == "--controls-file") a.controls_file = value;
        else if (arg == "--mods") a.mods = value;
        else if (arg == "--texture-pack") a.pack.folder = path_from(value);
        else if (arg == "--dump-textures") a.pack.dump = path_from(value);
        else if (arg == "--anisotropy") a.pack.anisotropy = std::clamp(std::atoi(value.c_str()), 1, 16);
        else if (arg == "--seconds") a.seconds = std::atoi(value.c_str());
        else {
            std::fprintf(stderr, "unknown option: %s\n", argv[i - 1]);
            return false;
        }
    }
    if (a.iso.empty() || a.saves.empty()) {
        std::fprintf(stderr, "usage: %s --iso <image> --saves <folder> [options]\n", argv[0]);
        return false;
    }
    return true;
}

// What the player changed in the menu, for the launcher to keep (it reads the file when the game ends).
void save_changes(const std::string& path, const PlaySettings& before, const PlaySettings& now, const PlayMenu& menu) {
    if (path.empty()) return;
    std::ostringstream out;
    if (now.volume != before.volume) out << "volume=" << now.volume << "\n";
    if (now.scale != before.scale) out << "option.scale=" << now.scale << "\n";
    if (now.fps != before.fps) out << "option.fps=" << now.fps << "\n";
    if (now.texture_filter != before.texture_filter) out << "option.textureFilter=" << kFilters[now.texture_filter] << "\n";
    if (now.widescreen != before.widescreen) out << "option.widescreen=" << (now.widescreen ? "true" : "false") << "\n";
    for (std::size_t i = 0; i < now.options.size(); ++i) {
        const GameOption& o = now.options[i];
        if (o.value == before.options[i].value) continue;
        out << "option." << o.setting << "=" << (o.slider ? std::to_string(o.value) : o.value != 0 ? "true" : "false") << "\n";
    }
    if (menu.actions().changed()) out << "actions=" << host::format_action_map(menu.actions().map()) << "\n";
    if (menu.bindings_changed()) out << "keymap=" << host::format_keymap(menu.keys()) << "\npadmap=" << host::format_padmap(menu.pad()) << "\n";
    if (!out.str().empty()) std::ofstream(path_from(path), std::ios::binary | std::ios::trunc) << out.str();
}

int failed(const std::string& name, const std::string& why, bool hidden) {
    std::fprintf(stderr, "[ps2] %s\n", why.c_str());
    if (!hidden) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, name.c_str(), why.c_str(), nullptr);
    return 1;
}

// The changes to the game's code in the list of mods, `patch=<file>`.
std::vector<PatchGroup> patches_in(const std::string& list) {
    std::vector<PatchGroup> out;
    std::ifstream in(path_from(list), std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.starts_with("patch=")) continue;
        std::ifstream file(path_from(line.substr(6)), std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        for (PatchGroup& group : read_pnach(text.str())) out.push_back(std::move(group));
    }
    return out;
}

// The disc with the files of the player's mods in it.
class ModsLayer : public PS2DiscImage::Layer {
public:
    // Null when there are no mods, or nothing they change is on the disc.
    static std::unique_ptr<ModsLayer> open(const std::string& list, PS2DiscImage& disc) {
        std::map<std::string, std::filesystem::path> files;
        std::ifstream in(path_from(list), std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::size_t equals = line.find('=');
            if (line.starts_with("file ") && equals != std::string::npos) files[line.substr(5, equals - 5)] = path_from(line.substr(equals + 1));
        }
        if (files.empty()) return nullptr;
        const auto find = [&disc](const std::string& path) -> std::optional<ModdedDisc::Entry> {
            PS2DiscImage::Entry entry;
            if (!disc.find(path, entry) || entry.directory) return std::nullopt;
            return ModdedDisc::Entry{entry.lsn, entry.size};
        };
        std::vector<std::string> problems;
        std::optional<ModdedDisc> modded = ModdedDisc::open(
            [&disc](std::uint64_t offset, void* out, std::size_t size) { return disc.readImage(offset, out, size); }, disc.size(), find, files, problems);
        for (const std::string& problem : problems) std::fprintf(stderr, "[mods] %s\n", problem.c_str());
        if (!modded) return nullptr;
        std::fprintf(stderr, "[mods] %zu files replaced\n", modded->replaced());
        return std::unique_ptr<ModsLayer>(new ModsLayer(std::move(*modded)));
    }

    [[nodiscard]] uint64_t size() const override { return disc_.size(); }
    bool read(uint64_t offset, void* out, size_t size) override { return disc_.read(offset, out, size); }
    void place(const std::string& key, PS2DiscImage::Entry& entry) const override {
        const auto it = disc_.entries().find(key);
        if (it == disc_.entries().end()) return;
        entry.lsn = static_cast<uint32_t>(it->second.sector);
        entry.size = static_cast<uint32_t>(it->second.size);
    }

private:
    explicit ModsLayer(ModdedDisc disc) : disc_(std::move(disc)) {}
    ModdedDisc disc_;
};

int run(Arguments& a, const Game& game) {
// Only an x86-64 desktop build asks for AVX2: Android is built for what every phone has, ARM (Apple Silicon too) goes
// through sse2neon (third_party/ps2recomp/CMakeLists.txt).
#if !defined(__ANDROID__) && (defined(__x86_64__) || defined(_M_X64))
    if (!SDL_HasAVX2()) return failed(game.name, "This game needs a processor with AVX2 (Intel from 2013, AMD from 2015).", a.hidden);
#endif
    const std::filesystem::path saves = path_from(a.saves);
    std::filesystem::create_directories(saves);

    std::string dump_folder;
    double dump_every = 1;
    int dump_width = 960, dump_height = 720;
    if (const char* d = std::getenv("MHF_WINDOW_DUMP")) {
        std::stringstream parts(d);
        std::string part;
        std::getline(parts, dump_folder, ',');
        if (std::getline(parts, part, ',')) dump_every = std::max(0.05, std::atof(part.c_str()));
        if (std::getline(parts, part, ',')) (void)std::sscanf(part.c_str(), "%dx%d", &dump_width, &dump_height);
    }

    host::HostOptions window;
    const std::string title = "MHForever - " + game.name;
    window.title = title.c_str();
    window.width = dump_width / 2;
    window.height = dump_height / 2;
    window.scale = 2;
    window.opengl = true;
    window.hidden = a.hidden;
    window.audio_rate = kSoundRate;
    host::SdlHost host;
    if (!host.open(window)) return failed(game.name, "The window could not be opened.", a.hidden);
    host.set_mouse_events(true);
    host.set_keymap(a.keys);
    host.set_padmap(a.pad);
    if (a.settings.fullscreen && !a.hidden) host.toggle_fullscreen();

    Screen screen(host.window_handle());
    const char* base = SDL_GetBasePath();
    const std::filesystem::path fonts = path_from(base != nullptr ? base : "") / "fonts";
    PlaySettings settings = a.settings;
    const PlaySettings started = a.settings;
    for (const GameOption& o : settings.options) o.changed(o.value);

    auto runtime = std::make_unique<PS2Runtime>();
    host::ActionPlayer actions;
    if (game.action_state) {
        actions.set(host, host::game_actions(game.actions), a.actions, [&game, &runtime] { return game.action_state(*runtime); });
    }
    if (!runtime->initialize()) return failed(game.name, "The console could not be started.", a.hidden);
    game.prepare(*runtime);
    std::unique_ptr<ModsLayer> mods; // outlives the image: the disc is closed when the runtime ends
    if (!a.mods.empty()) {
        PS2DiscImage::onOpen([&mods, &a](PS2DiscImage& disc) {
            mods = ModsLayer::open(a.mods, disc);
            disc.setLayer(mods.get());
        });
    }
    if (!runtime->loadDisc(path_from(a.iso), saves)) return failed(game.name, "The disc image could not be read.", a.hidden);
    if (!a.mods.empty()) watch_code(*runtime, game.code, patches_in(a.mods));
    auto renderer = screen.make_renderer(settings.scale);
    if (!renderer) return failed(game.name, "The graphics card has no OpenGL 3.3 or OpenGL ES 3.0.", a.hidden);
    renderer->SetTextureFilter(settings.texture_filter);
    renderer->SetFrameRate(settings.fps);
    if (auto pack = open_texture_pack(a.pack)) renderer->SetTexturePack(std::move(pack));
    runtime->setGpuRenderer(std::move(renderer));

    std::optional<Sound> sound(std::in_place, settings.volume);
    Corner corner(fonts, *sound);
    const auto corner_in_use = [](Corner* c) {
        const std::lock_guard lock(notify_mutex);
        notify_corner = c;
    };
    corner_in_use(&corner);
    std::unique_ptr<achievements::Session> session = start_achievements(*runtime, corner);
    std::atomic<std::uint64_t> frame{0};
    runtime->setFrameHook([&] {
        ++frame;
        patch_frame();
        if (session) session->do_frame();
    });
    host::use_cores(host::Cores::Fast); // this thread draws the window, and the console's take it from here
    runtime->start();

#if defined(__ANDROID__)
    Background background(*runtime);
#endif

    PlayMenu menu(fonts, game.name, game.widen != nullptr);
    menu.set_bindings(a.keys, a.pad);
    if (game.action_state) menu.set_actions(game.actions, a.actions);

    std::uint64_t shot_frame = 0;
    std::string shot_file, shot_keys;
    int shot_stage = 0; // 0 waiting, 1 open, 2 keys pressed
    if (const char* m = std::getenv("MHF_MENU_SHOT")) {
        std::stringstream parts(m);
        std::string part;
        if (std::getline(parts, part, ',')) shot_frame = std::strtoull(part.c_str(), nullptr, 10);
        std::getline(parts, shot_file, ',');
        std::getline(parts, shot_keys, ',');
    }

    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    auto next_dump = start;
    int dumps = 0;
    bool guide_held = false, latched = false, quit = false;
    std::uint64_t shown = 0;
#if defined(__ANDROID__)
    int redraw = 0; // times to draw whatever happens
#endif
    int shown_width = 0, shown_height = 0;
    float stretch = 0; // how the picture is shown now; the game and its renderer are told of a change
    int told_height = 0; // the window's, as the renderer knows it
    auto next_told = start;
    GSGpuRenderer::Picture picture;
    while (!quit && host.poll()) {
        const auto action_time = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
        const host::ActionOutput acted = actions.update(host, static_cast<std::uint64_t>(action_time), false, menu.is_open());
        const host::GamepadState pad = host.input();
        std::vector<host::KeyEvent> key_events = host.take_key_events();
        if (shot_stage == 1) {
            for (const char c : shot_keys) {
                using K = host::KeyEvent::Kind;
                key_events.push_back({c == 'u' ? K::Up : c == 'd' ? K::Down : c == 'l' ? K::Left : c == 'r' ? K::Right : c == 'a' ? K::Enter
                                      : c == 'b' ? K::Escape : c == 'n' ? K::NextTab : K::PrevTab, {}});
            }
            shot_stage = 2;
        }
        int width = 0, height = 0;
        host.window_pixel_size(width, height);
        bool draw = width != shown_width || height != shown_height;
        GSGpuRenderer* gpu = runtime->gpuRenderer();
#if defined(__ANDROID__)
        if (background.back.exchange(false)) {
            redraw = 60; // the window is a new one, and the first pictures may not reach it: a still menu would leave it black
            if (!menu.is_open()) runtime->setPaused(false);
        }
        if (redraw > 0) {
            --redraw;
            draw = true;
        }
#endif

        if (menu.is_open()) {
            const PlaySettings before = settings;
            settings.fullscreen = host.window_rect().fullscreen; // F11 works in the menu too
            const auto outcome = menu.step(host, key_events, settings);
            if (settings.fullscreen != host.window_rect().fullscreen) host.toggle_fullscreen();
            if (settings.volume != before.volume) sound->set_volume(settings.volume);
            if (settings.scale != before.scale) gpu->SetScale(settings.scale);
            if (settings.fps != before.fps) gpu->SetFrameRate(settings.fps);
            if (settings.texture_filter != before.texture_filter) gpu->SetTextureFilter(settings.texture_filter);
            if (menu.take_action_change()) actions.bind(host, menu.actions().map());
            for (std::size_t i = 0; i < settings.options.size(); ++i) {
                if (settings.options[i].value != before.options[i].value) settings.options[i].changed(settings.options[i].value);
            }
            quit = outcome == PlayMenu::Outcome::Quit;
#if defined(__ANDROID__)
            if (menu.take_touch_edit()) android_touch_edit = true;
#endif
            if (outcome != PlayMenu::Outcome::Open) {
                screen.set_overlay({}, 0, 0, nullptr, 0);
                corner.show_again();
                draw = true;
                latched = true;
                guide_held = true; // the guide button that closed it must not open it again
                sound->set_paused(false);
                runtime->setPaused(false);
            }
        } else {
            (void)host.take_mouse_events();
            bool open = pad.guide && !guide_held;
            for (const host::KeyEvent& k : key_events) open = open || k.kind == host::KeyEvent::Kind::Escape;
            if (shot_stage == 0 && !shot_file.empty() && frame >= shot_frame) {
                shot_stage = 1;
                open = true;
            }
            if (open) {
                runtime->setPaused(true);
                sound->set_paused(true);
                settings.fullscreen = host.window_rect().fullscreen;
                menu.look_at(actions.look());
                menu.open(settings);
            }
        }
        guide_held = pad.guide;
#if defined(__ANDROID__)
        android_menu_open = menu.is_open();
#endif

        // While the menu is up, and after it until what was held is let go, the game sees nothing pressed.
        Controls c = read_controls(pad, menu.keys(), menu.pad());
        if (menu.is_open()) c = {};
        if (latched) {
            if (c.held == 0) latched = false;
            c.held = 0;
        }
        c.held |= static_cast<std::uint16_t>(acted.buttons);
        if (acted.stick_x != 0) c.lx = static_cast<float>(acted.stick_x);
        if (acted.stick_y != 0) c.ly = static_cast<float>(acted.stick_y);
#if !defined(__ANDROID__)
        if (game.wants_mouse) {
            host.set_relative_mouse(!menu.is_open() && game.wants_mouse());
            double mouse_x = 0, mouse_y = 0;
            host.mouse_motion(mouse_x, mouse_y);
            game.mouse_moved(mouse_x, mouse_y);
        }
#endif
        if (game.hunter_buttons) game.hunter_buttons(static_cast<std::uint16_t>(acted.buttons >> 16));
        runtime->padBackend().set(c.held, axis(c.lx), axis(c.ly), axis(c.rx), axis(c.ry));

        if (menu.is_open()) {
            if (session) session->idle();
            std::vector<std::uint32_t> pixels;
            int w = 0, h = 0;
            float place[4] = {};
            if (menu.picture(width, height, pixels, w, h, place)) {
                screen.set_overlay(pixels, w, h, place, 0.55f);
                draw = true;
            }
        } else if (corner.update(screen, width, height)) {
            draw = true;
        }

        if (gpu != nullptr) {
            if (const float now = stretch_for(settings.widescreen && game.widen, width, height); now != stretch) {
                stretch = now;
                if (game.widen) game.widen(now);
                gpu->SetWide(now);
                draw = true;
            }
            if (const auto now = Clock::now(); height != told_height || now >= next_told) { // it may be on another screen by now
                told_height = height;
                next_told = now + std::chrono::seconds(2);
                gpu->SetWindow(height, screen.refresh_rate());
            }
            const GSGpuRenderer::Picture newest = gpu->Acquire();
            if (newest.serial != shown) draw = true;
            shown = newest.serial;
            picture = newest;
        }
        if (draw) {
            screen.present(picture, stretch, width, height);
            shown_width = width;
            shown_height = height;
        } else {
            SDL_Delay(1);
        }

        const auto now = Clock::now();
        if (!dump_folder.empty() && now >= next_dump) {
            next_dump = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(dump_every));
            char name[32];
            std::snprintf(name, sizeof name, "w%05d.ppm", dumps++);
            screen.dump((path_from(dump_folder) / name).string(), picture, stretch, dump_width, dump_height);
        }
        if (shot_stage == 2 && (menu.is_open() || frame >= shot_frame + 60)) {
            screen.dump(shot_file, picture, stretch, width, height);
            quit = true;
        }
        if (a.seconds != 0 && now - start >= std::chrono::seconds(a.seconds)) quit = true;
        if (!runtime->running()) {
            corner_in_use(nullptr);
            sound.reset();
            return failed(game.name, "The game stopped and cannot go on. The game's log has the details.", a.hidden);
        }
    }

    // The game's thread first, then what it uses; the window's contexts go last.
    corner_in_use(nullptr);
    sound.reset();
    runtime->stop();
    session.reset();
    save_changes(a.controls_file, started, settings, menu);
    runtime.reset();
    PS2DiscImage::close();
    return 0;
}

} // namespace

#if defined(__ANDROID__)
// The touch controls (platforms/android/touch_pad.cpp) have the buttons of this console's controller, step aside while the
// menu takes the touches, and are edited when the menu asks for it.
extern "C" __attribute__((visibility("default"))) bool mhf_android_ps2_pad() { return true; }
extern "C" __attribute__((visibility("default"))) bool mhf_android_menu_open() { return android_menu_open.load(); }
extern "C" __attribute__((visibility("default"))) bool mhf_android_take_touch_edit() { return android_touch_edit.exchange(false); }
#endif

void notify(std::string eyebrow, std::string title, std::string detail) {
    const std::lock_guard lock(notify_mutex);
    if (notify_corner == nullptr) return;
    achievements::Notice n;
    n.kind = achievements::Notice::Kind::problem; // a card without a sound
    n.eyebrow = std::move(eyebrow);
    n.title = std::move(title);
    n.detail = std::move(detail);
    notify_corner->post(std::move(n));
}

int play(int argc, char** argv, Game game) {
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    Arguments a;
    a.settings.options = game.options;
    if (!parse(argc, argv, a)) return 2;
    try {
        return run(a, game);
    } catch (const std::exception& e) {
        return failed(game.name, e.what(), a.hidden);
    }
}

} // namespace mhf::ps2
