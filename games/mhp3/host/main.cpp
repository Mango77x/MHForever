// Monster Hunter Portable 3rd (PSP), its HD Ver. included, on the MHForever PSP platform (docs/20-mhp3-module.md).
//
// The game program: loads the developer's prepared executable, installs the recompiled code (the executable's and its
// overlays'), connects the hooks its region map names and runs the game, in a window (platforms/psp/frontend) or
// headless for tests.
//
// Usage: mhp3 --iso <image.iso> --exe <prepared executable> [--memstick <dir>] [--window] [--fullscreen] [--renderer gl|vulkan] [--scale N]
//             [--fps 30..180] [--widescreen] [--seconds N] [--dump-frames <dir> [--dump-every N] [--dump-from S]]
//             [--damage-numbers] [--damage-only-mine] [--damage-style 0|1] [--damage-size N] [--damage-duration MS] [--damage-spread N]
//             [--input "<seconds>:<button>,..."] [--name <text>] [--auto-dialogs] [--trace] [--quiet-overlays]
//             [--skip-intro] [--fast-transitions] [--hold-to-gather] [--sharpness-gauge] [--fast-supply-box]
//             [--extract-wiki <file>]
//             [--adhoc-server host[:port]|vpn] [--adhoc-nick <name>] [--adhoc-mac AA:BB:CC:DD:EE:FF] [--adhoc-room CODE] [--hall-chat]
//             [--vpn-profile <certificate.ovpn>] [--vpn-host host[:port]] (docs/34-vpn-server.md)

#include "mhf/psp/abi.hpp"
#include "mhf/psp/achievements.hpp"
#include "mhf/psp/frame_dump.hpp"
#include "mhf/psp/generated.hpp"
#include "mhf/psp/host.hpp"
#include "mhf/psp/runtime.hpp"
#include "iso9660.hpp"
#include "param_sfo.hpp"

#include "host/actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"

#if !__has_include("mhp3_region_data.hpp")
#error "mhp3_region_data.hpp is missing from MHF_MHP3_GENERATED: re-run games/mhp3/tools/prepare.py"
#endif
#include "mhp3_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

#include "../../shared/analog_camera.hpp"
#include "../../shared/enhancements.hpp"
#include "../../shared/hall_chat.hpp"
#include "../../shared/widescreen.hpp"
#include "enhancements.hpp"
#include "../wiki/wiki.hpp"
#if defined(MHF_HAS_FRONTEND)
#include "texture_images.hpp"
#include "achievement_notices.hpp"
#include "action_state.hpp"
#include "psp_frontend.hpp"
#include "damage.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::psp::generated {
std::span<const Program *const> mhp3_programs(); // the recompiled programs: the executable's, then its overlays'
}

namespace {

using mhf::psp::Context;
using mhf::psp::Runtime;
namespace region = mhf::psp::generated::mhp3_region_data;

#if defined(MHF_HAS_FRONTEND)
mhf::mhp3::damage::Hud g_damage;
#endif

bool g_log_overlays = true;

// The enhancements Portable 3rd shares with Freedom Unite (docs/20-mhp3-module.md). Off by default; the in-game menu
// turns them on and off, except Skip intro.
mhf::shared::SkipIntro g_skip_intro{{.sound_sets = region::mh_intro_sound_sets.value_or(0),
                                     .sound_banks = region::mh_intro_sound_banks.value_or(0),
                                     .sub = region::mh_intro_sub.value_or(0)}};
mhf::shared::FastTransitions g_fast_transitions{{.frame_started = region::mh_frame_started.value_or(0),
                                                 .frame_vblanks = region::mh_frame_vblanks.value_or(0),
                                                 .fade_task = region::mh_fade_task.value_or(0),
                                                 .file_system = region::mh_file_system.value_or(0),
                                                 .loading_screen_on = region::mh_loading_screen_on.value_or(0),
                                                 .fade_fields = 0x18,
                                                 .fade_held = 4}};
mhf::shared::FastSupplyBox g_fast_supply_box{.cooldown = region::mh_player_supply_wait.value_or(0)};
// The hunter's name, for the ad hoc server when the player gave no nickname.
std::string hunter_name(Runtime &rt) { return mhf::shared::hunter_name(rt, region::mh_game_sys.value_or(0), 0x85C); }
void on_supply_box_update(Runtime &rt, Context &) {
    if (const auto player = mhf::mhp3::local_player(rt.memory(), g_fast_supply_box.cooldown + 1)) g_fast_supply_box.update(rt, *player);
}
mhf::mhp3::HoldToGather g_hold_to_gather;
std::atomic<bool> g_sharpness_gauge{false};
std::optional<float> g_sharpness_left; // read in on_pad_updated, shown at the next host poll (the same thread)

// The start-up has looked at the memory stick (the menu's cursor depends on it); v0 is the screen that comes next.
void on_intro_next_screen(Runtime &, Context &ctx) {
    if (g_skip_intro.on && region::mh_intro_title) ctx.gpr[2] = *region::mh_intro_title;
}
void on_intro_title_screen(Runtime &rt, Context &ctx) { g_skip_intro.title_screen(rt, ctx); }
void on_pad_updated(Runtime &rt, Context &ctx) {
    g_hold_to_gather.pad_updated(rt);
    g_sharpness_left = g_sharpness_gauge ? mhf::mhp3::sharpness_left(rt, ctx) : std::nullopt;
}

// Hook on mh_overlay_prepare(image, size): the overlay image (header included) is in guest memory and its static
// initializers are about to run, so its recompiled code becomes the active one for its region now. The overlay's id is
// the header's second word, as in Freedom Unite.
void on_overlay_prepare(Runtime &rt, Context &ctx) {
    const std::uint32_t image = ctx.gpr[4];
    const auto overlay_id = static_cast<std::int32_t>(rt.memory().load32(image + 4));
    const bool ok = rt.activate_overlay(overlay_id, &ctx);
#if defined(MHF_HAS_FRONTEND)
    g_damage.overlay_changed(rt);
#endif
    if (g_log_overlays || !ok) {
        std::fprintf(stderr, "[mhp3] overlay %d %s at %08X\n", overlay_id, ok ? "activated" : "UNKNOWN", image);
    }
}

// The game's wait for its draw-done flag (region map mh_draw_wait): a loop that reads the flag until an interrupt (a
// finished display list) sets it. Hooked at its start, the host sleeps until an interrupt may be due instead of keeping
// a core busy, services it and looks again; the game's own loop then finds the flag set and returns.
constexpr bool kDrawWaitMapped = region::mh_draw_done.has_value();
void on_draw_wait([[maybe_unused]] Runtime &rt, Context &) {
    if constexpr (kDrawWaitMapped) {
        while (rt.memory().load8(*region::mh_draw_done) == 0) {
            mhf::psp::abi::wait_for_interrupt();
            mhf::psp::abi::service_interrupts(rt);
        }
    }
}

// --widescreen, as in Freedom Unite (games/mhfu/host/main.cpp): the game's 3D camera keeps its aspect ratio (width over
// height) at camera + 8, which the projection reads for every picture. The two functions that set a camera up store the
// PSP's 480:272 there (loaded into f0); their call patches (the region map's mh_camera_aspect_made and
// mh_camera_aspect_reset) put the window's shape in f0 instead. Every camera set up is remembered, and at every host
// poll each one that still holds 480:272 or a shape put there before gets the wanted shape, so a change of window or
// setting applies at once. The camera's update builds its projection again only when camera + 12 differs from the copy
// it keeps at camera + 16, so a shape written from outside also changes that copy. The GL backend stretches the picture
// to the same shape.
constexpr std::uint32_t kCameraAspect = 8;             // float
constexpr std::uint32_t kCameraBuilt = 12;             // float, read by the projection
constexpr std::uint32_t kCameraBuiltCopy = 16;         // float, kCameraBuilt as the projection was last built
constexpr std::uint32_t kPspAspectBits = 0x3FE1E1E2u;  // 480 / 272, as the game builds it
std::atomic<std::uint32_t> g_wanted_aspect{kPspAspectBits}; // from the frontend at every poll
std::vector<std::uint32_t> g_cameras;                   // the cameras set up so far (the latest last)
std::vector<std::uint32_t> g_aspects_put;               // the shapes put into them so far (wider than 480:272)

void set_camera_aspect(Context &ctx, std::uint32_t camera) {
    const std::uint32_t wanted = g_wanted_aspect.load();
    ctx.set_fpr_bits(0, wanted); // f0: what the next instruction stores at camera + 8
    std::erase(g_cameras, camera);
    g_cameras.push_back(camera);
    if (g_cameras.size() > 16) g_cameras.erase(g_cameras.begin()); // the oldest: long gone
    if (wanted != kPspAspectBits && std::find(g_aspects_put.begin(), g_aspects_put.end(), wanted) == g_aspects_put.end()) {
        if (g_aspects_put.empty()) {
            std::fprintf(stderr, "[mhp3] widescreen: the camera at %08X draws at %.3f:1\n", camera, std::bit_cast<float>(wanted));
        }
        g_aspects_put.push_back(wanted);
    }
}
void on_camera_aspect_made(Runtime &, Context &ctx) { set_camera_aspect(ctx, ctx.gpr[4]); }   // a0 is the camera
void on_camera_aspect_reset(Runtime &, Context &ctx) { set_camera_aspect(ctx, ctx.gpr[4]); }  // a0 is the camera
// Who is drawn follows the picture's shape and field of view (games/shared/widescreen.hpp).
void on_camera_aspect_culling(Runtime &rt, Context &ctx) { mhf::shared::widen_culling(rt.memory(), ctx.gpr[16], region::mh_camera_culling.value_or(0)); } // s0 is the camera

// At every host poll: the shape the frontend wants, into every remembered camera that holds 480:272 or a shape put there
// before. A camera holding anything else is left alone (the game set it itself, or that memory is something else now).
[[maybe_unused]] void keep_camera_aspect(Runtime &rt, float aspect) {
    const std::uint32_t wanted = aspect > 0.0f ? std::bit_cast<std::uint32_t>(aspect) : kPspAspectBits;
    g_wanted_aspect = wanted;
    if (wanted != kPspAspectBits && std::find(g_aspects_put.begin(), g_aspects_put.end(), wanted) == g_aspects_put.end()) {
        g_aspects_put.push_back(wanted);
    }
    auto &memory = rt.memory();
    for (const std::uint32_t camera : g_cameras) {
        if (!memory.contains(camera + kCameraAspect, kCameraBuiltCopy - kCameraAspect + 4)) continue;
        const std::uint32_t now = memory.load32(camera + kCameraAspect);
        if (now == wanted) continue;
        if (now == kPspAspectBits || std::find(g_aspects_put.begin(), g_aspects_put.end(), now) != g_aspects_put.end()) {
            memory.store32(camera + kCameraAspect, wanted);
            memory.store32(camera + kCameraBuiltCopy, memory.load32(camera + kCameraBuilt) ^ 1u); // build it again
        }
    }
}

// Manage Equipment, Equip Set: a registered set keeps the numbers of box slots, not the pieces, and a player's save had a
// weapon in the slot of a set's armour. The game shows the armour that has the weapon's number, and works out its defence
// with a table of the five kinds of armour: it takes whatever follows the table as an address, outside the memory, which
// ends the game. A piece that is not armour counts as no piece there (its number 0), so it adds no defence.
constexpr std::uint32_t kPieceKind = 1;   // u8: 0 to 4 for armour, 5 and up for weapons
constexpr std::uint32_t kArmourKinds = 5;
void on_armour_defence(Runtime &rt, Context &ctx) {
    if (rt.memory().load8(ctx.gpr[5] + kPieceKind) >= kArmourKinds) ctx.set_gpr(8, 0); // a1 is the piece, t0 its number
}

// --analog-camera and --mouse-camera (games/shared/analog_camera.hpp): the hooks in the camera's d-pad code. The camera
// is in s1 and its tilt state in s3.
constexpr int kRegV1 = 3, kRegA1 = 5, kRegA2 = 6, kRegS1 = 17, kRegS3 = 19, kRegF4 = 4;
constexpr std::uint32_t kCameraFov = 0x64;         // f32 in the camera: the field of view
constexpr std::uint32_t kCameraPresetTable = 0x6C; // u32 in the camera: the presets (the area's own, or the default)
constexpr std::uint32_t kCameraPreset = 0x70;      // u32 in the camera: the preset it moves to
constexpr std::uint32_t kCameraButtons = 0x84;     // u16 in the camera: the buttons held, then pressed, from the pad
constexpr std::uint32_t kTiltLevel = 0x14;         // u8 in the tilt state: 0 (from above) to 4 (from below)
constexpr std::uint32_t kGameSysCameraSetting = 0x5FBDD; // s8 in GameSys: the camera setting, not 0 reverses the tilt

// While the hunter aims a bow or a bowgun, the camera does not take the whole pad: the mouse then moves the aim. The height
// is after the weapon, which is later in the HD Ver.'s Player: it is given from the supply box's wait.
constexpr mhf::shared::AimLayout kPlayerAim{.yaw = 0x188, .yaw_copy = 0x74,
                                            .height = region::mh_player_supply_wait.value_or(0) + (0xC12 - 0x516), .raise = 8.0f};

// The game moves a hunter's aim (their Player is in s1), once per frame while they aim.
std::uint32_t g_aiming_player = 0;
void on_player_aims(Runtime &rt, Context &ctx) {
    if (mhf::mhp3::local_player(rt.memory(), kPlayerAim.height + 1) == ctx.gpr[kRegS1]) g_aiming_player = ctx.gpr[kRegS1];
}

// The camera takes this frame's whole pad; its last step comes right after (the next hook), whether it does or not.
bool g_camera_takes_pad = false;
void on_camera_takes_pad(Runtime &, Context &) { g_camera_takes_pad = true; }

// The camera has its buttons, in the register the region map says (its button copy).
void on_camera_buttons_copied(Runtime &rt, Context &ctx) {
    const std::uint32_t camera = ctx.gpr[region::mh_camera_pad_register.value_or(kRegS1)], copy = camera + kCameraButtons;
    mhf::shared::camera_buttons_copied(rt, {copy, copy + 2}, std::exchange(g_camera_takes_pad, false), true,
                                       std::exchange(g_aiming_player, 0), &kPlayerAim);
    if constexpr (region::mh_camera_second_stick.has_value()) { // the HD Ver.'s own right stick would move the camera too
        const std::uint32_t stick = camera + *region::mh_camera_second_stick;
        if (mhf::shared::camera_settings.analog.load() && rt.memory().contains(stick, 8)) {
            rt.memory().store32(stick, 0);
            rt.memory().store32(stick + 4, 0);
        }
    }
}

// Before the camera tests the turn buttons (its button copy is in a1 and a2 as well).
void on_camera_turn_buttons_test(Runtime &rt, Context &ctx) {
    if (const auto held = mhf::shared::camera_turn_buttons(rt, ctx.gpr[kRegS1] + kCameraButtons)) ctx.gpr[kRegA1] = ctx.gpr[kRegA2] = *held;
}

// Left and Right each have a place where the turn is used: whichever comes first scales it.
void on_camera_turn_amount_chosen(Runtime &, Context &ctx) { ctx.gpr[kRegV1] = mhf::shared::camera_turn_amount(ctx.gpr[kRegV1]); }

// The views of the tilt levels. Portable 3rd has presets of its own next to the table's: closer views for levels 1 and 3,
// lower ones for some places (mh_camera_low_views runs when it takes them) and a wider set for another state of the
// hunter.
bool g_camera_low_views = false;
void on_camera_low_views(Runtime &, Context &) { g_camera_low_views = true; }

constexpr float kFovClose = std::bit_cast<float>(0x3F3BA866u); // 42 degrees
constexpr float kFovFar = std::bit_cast<float>(0x3F860A92u);   // 60 degrees

mhf::shared::TiltViews tilt_views(std::uint32_t table, std::uint32_t chosen, bool low) {
    constexpr std::uint32_t own = region::mh_camera_presets.value_or(0);
    if (chosen >= own + 0x200u && chosen <= own + 0x280u) {
        return {{own + 0x280u, own + 0x200u, own + 0x220u, own + 0x240u, own + 0x260u}, {kFovFar, kFovFar, kFovFar, kFovFar, kFovFar}};
    }
    mhf::shared::TiltViews views = mhf::shared::table_views(table);
    if (low) views.presets[0] = own + 0x180u;
    views.presets[1] = low ? own + 0x100u : own;
    views.presets[3] = own + 0x40u;
    views.fov[1] = kFovClose;
    return views;
}

void on_camera_tilt_preset_chosen(Runtime &rt, Context &ctx) {
    const bool low = std::exchange(g_camera_low_views, false);
    const auto &memory = rt.memory();
    const std::uint32_t camera = ctx.gpr[kRegS1], setting = memory.load32(*region::mh_game_sys) + kGameSysCameraSetting;
    if (!memory.contains(camera + kCameraPresetTable, 8)) return;
    const bool reversed = memory.contains(setting) && memory.load8(setting) != 0;
    const mhf::shared::TiltViews views = tilt_views(memory.load32(camera + kCameraPresetTable), memory.load32(camera + kCameraPreset), low);
    if (mhf::shared::camera_tilt(rt, camera, ctx.gpr[kRegS3] + kTiltLevel, views, reversed)) {
        ctx.set_fpr_bits(kRegF4, memory.load32(camera + kCameraFov)); // the game goes on with it in f4 too
    }
}

// Scripted input for unattended runs: "12.5:cross,15:start" presses each button for 150 ms at that time; "20:sup/3"
// holds the analog stick up (sup, sdown, sleft, sright), the right one (rup, rdown, rleft, rright) or a button for 3 seconds.
struct ScriptedPress {
    double at_seconds;
    std::uint32_t buttons;
    double duration = 0.15;
    int stick_x = 0, stick_y = 0;
    float right_x = 0.0f, right_y = 0.0f;
};

std::vector<ScriptedPress> parse_input_script(const std::string &text) {
    static const std::pair<const char *, std::uint32_t> names[] = {
        {"cross", mhf::psp::buttons::kCross}, {"circle", mhf::psp::buttons::kCircle},
        {"square", mhf::psp::buttons::kSquare}, {"triangle", mhf::psp::buttons::kTriangle},
        {"start", mhf::psp::buttons::kStart}, {"select", mhf::psp::buttons::kSelect},
        {"up", mhf::psp::buttons::kUp}, {"down", mhf::psp::buttons::kDown},
        {"left", mhf::psp::buttons::kLeft}, {"right", mhf::psp::buttons::kRight},
        {"l", mhf::psp::buttons::kLTrigger}, {"r", mhf::psp::buttons::kRTrigger},
    };
    std::vector<ScriptedPress> out;
    std::size_t start = 0;
    while (start < text.size()) {
        const auto comma = text.find(',', start);
        const std::string item = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (const auto colon = item.find(':'); colon != std::string::npos) {
            std::string name = item.substr(colon + 1);
            double duration = 0.15;
            if (const auto slash = name.find('/'); slash != std::string::npos) {
                duration = std::stod(name.substr(slash + 1));
                name.resize(slash);
            }
            const double at = std::stod(item.substr(0, colon));
            for (const auto &[n, bit] : names) {
                if (name == n) out.push_back({at, bit, duration});
            }
            if (name == "sup") out.push_back({at, 0, duration, 0, -127});
            if (name == "sdown") out.push_back({at, 0, duration, 0, 127});
            if (name == "sleft") out.push_back({at, 0, duration, -127, 0});
            if (name == "sright") out.push_back({at, 0, duration, 127, 0});
            // The right stick, which the frontend also makes the d-pad (map_input).
            if (name == "rup") out.push_back({at, mhf::psp::buttons::kUp, duration, 0, 0, 0.0f, -1.0f});
            if (name == "rdown") out.push_back({at, mhf::psp::buttons::kDown, duration, 0, 0, 0.0f, 1.0f});
            if (name == "rleft") out.push_back({at, mhf::psp::buttons::kLeft, duration, 0, 0, -1.0f, 0.0f});
            if (name == "rright") out.push_back({at, mhf::psp::buttons::kRight, duration, 0, 0, 1.0f, 0.0f});
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out;
}

// The disc's product code ("ULES00851") from its PARAM.SFO: what texture packs name the game by.
std::string disc_product_code(const std::filesystem::path &disc_image) {
    try {
        mhf::psp::IsoImage image(disc_image);
        if (const auto entry = image.find("/PSP_GAME/PARAM.SFO")) {
            if (const auto sfo = mhf::psp::ParamSfo::parse(image.read_file(*entry, 0, entry->size))) return sfo->string("DISC_ID");
        }
    } catch (const std::exception &) {
    }
    return {};
}

// The window's title: the disc's own (PARAM.SFO), without its trademark sign.
std::string window_title(const std::filesystem::path &disc_image) {
    std::string title;
    try {
        mhf::psp::IsoImage image(disc_image);
        if (const auto entry = image.find("/PSP_GAME/PARAM.SFO")) {
            if (const auto sfo = mhf::psp::ParamSfo::parse(image.read_file(*entry, 0, entry->size))) title = sfo->string("TITLE");
        }
    } catch (const std::exception &) {
    }
    for (const std::string mark : {"(TM)", "\xE2\x84\xA2", "\xC2\xAE"}) {
        for (auto at = title.find(mark); at != std::string::npos; at = title.find(mark)) title.erase(at, mark.size());
    }
    return title.empty() ? std::string("MHForever") : "MHForever - " + title;
}

// --extract-wiki: the game wiki's data from the player's own copy (games/mhp3/wiki, docs/27-wiki-mhp3.md), for the launcher.
// Runs before anything else starts and exits: no window, no game. 3 when this release's tables are not mapped.
int extract_wiki(const std::filesystem::path &iso, const std::string &exe, const std::filesystem::path &out) {
    mhf::mhp3::wiki::Layout layout;
    bool mapped = true;
    for (const auto &[to, value] : std::initializer_list<std::pair<std::uint32_t *, std::optional<std::uint32_t>>>{
             {&layout.items, region::mh_wiki_items},
             {&layout.armor, region::mh_wiki_armor},
             {&layout.ranged_weapons, region::mh_wiki_ranged_weapons},
             {&layout.blade_weapons, region::mh_wiki_blade_weapons},
             {&layout.descriptions, region::mh_wiki_descriptions},
             {&layout.weapon_upgrades, region::mh_wiki_weapon_upgrades},
             {&layout.weapon_recipes, region::mh_wiki_weapon_recipes},
             {&layout.armor_recipes, region::mh_wiki_armor_recipes},
             {&layout.decoration_recipes, region::mh_wiki_decoration_recipes},
             {&layout.decorations, region::mh_wiki_decorations},
             {&layout.skill_activations, region::mh_wiki_skill_activations},
             {&layout.sharpness_bars, region::mh_wiki_sharpness_bars},
             {&layout.combo_list, region::mh_wiki_combo_list},
             {&layout.combo_index, region::mh_wiki_combo_index},
             {&layout.combo_records, region::mh_wiki_combo_records},
             {&layout.combo_rates, region::mh_wiki_combo_rates},
             {&layout.combo_most, region::mh_wiki_combo_most},
             {&layout.combo_least, region::mh_wiki_combo_least},
             {&layout.item_icon_sprites, region::mh_wiki_item_icon_sprites},
             {&layout.weapon_icon_sprites, region::mh_wiki_weapon_icon_sprites},
             {&layout.sprites, region::mh_wiki_sprites},
             {&layout.rarity_colors, region::mh_wiki_rarity_colors},
             {&layout.color_palettes, region::mh_wiki_color_palettes},
             {&layout.quest_moduli, region::mh_wiki_quest_moduli},
             {&layout.quest_multipliers, region::mh_wiki_quest_multipliers},
             {&layout.quest_salt, region::mh_wiki_quest_salt},
             {&layout.lobby.file, region::mh_wiki_lobby_file},
             {&layout.lobby.address, region::mh_wiki_lobby_address},
             {&layout.quest.file, region::mh_wiki_quest_file},
             {&layout.quest.address, region::mh_wiki_quest_address},
             {&layout.shop_village, region::mh_wiki_shop_village},
             {&layout.shop_guild, region::mh_wiki_shop_guild},
             {&layout.reward_first, region::mh_wiki_reward_first},
             {&layout.reward_lists, region::mh_wiki_reward_lists},
             {&layout.carve_columns, region::mh_wiki_carve_columns},
             {&layout.monster_carves, region::mh_wiki_monster_carves},
             {&layout.shiny_drops, region::mh_wiki_shiny_drops},
             {&layout.text, region::mh_wiki_text},
             {&layout.icons, region::mh_wiki_icons},
             {&layout.quest_data_first, region::mh_wiki_quest_data_first},
             {&layout.quest_data_last, region::mh_wiki_quest_data_last},
             {&layout.quest_files_first, region::mh_wiki_quest_files_first},
             {&layout.quest_files_last, region::mh_wiki_quest_files_last},
         }) {
        mapped = mapped && value.has_value();
        *to = value.value_or(0);
    }
    if (!mapped) {
        std::fprintf(stderr, "[mhp3] --extract-wiki: the wiki is not mapped for this release\n");
        return 3;
    }
    decltype(mhf::mhp3::wiki::Input::encode_png) encode_png;
#if defined(MHF_HAS_FRONTEND)
    encode_png = [](std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
        return mhf::psp::textures::encode_png(width, height, rgba.data());
    };
#endif
    return mhf::mhp3::wiki::extract_file(iso, exe, out, layout, disc_product_code(iso), encode_png);
}

} // namespace

int main(int argc, char **argv) {
    mhf::psp::RuntimeOptions options;
    std::string exe;
    std::filesystem::path wiki_out; // --extract-wiki: write the wiki's data there and exit
    std::filesystem::path dump_folder;
    unsigned dump_every = 30;
    double dump_from = 0.0;
    double seconds = 0;
    bool window = false, auto_dialogs = false, fullscreen = false, smaa = false;
    bool widescreen = false; // --widescreen: the 3D fills a window wider than the PSP's screen (enhancement)
    int hud_size = 100; // --hud-size N: the quest HUD's size in percent (enhancement)
    std::string texture_filter = "auto";
    int render_scale = 4, target_fps = 30;
    std::string renderer = "gl"; // --renderer gl|vulkan: the GPU renderer (Vulkan is experimental, issue #216)
    std::vector<ScriptedPress> script;
    mhf::host::KeyBindings keyboard;   // --keymap: the launcher's keyboard bindings
    mhf::host::PadBindings controller; // --padmap: the launcher's controller bindings
    std::vector<mhf::host::ActionBindings> actions; // --actions: the advanced controls
    std::string controls_file;         // --controls-file: where the in-game menu writes the bindings the player changes
    std::string texture_pack;          // --texture-pack: a texture pack's folder
    bool pack_mipmaps = false;
    int anisotropy = 16;
    std::string friends_file, friend_actions_file; // --friends-file, --friend-actions-file: friends in the Online tab
    std::string adhoc_nick;                        // --adhoc-nick: the name other players see online (default: --name)
    bool hall_chat = false;                        // --hall-chat: the players of a hall write to each other (T key)
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--iso" && i + 1 < argc) options.disc_image = argv[++i];
        else if (a == "--exe" && i + 1 < argc) exe = argv[++i];
        else if (a == "--mods" && i + 1 < argc) options.mods = argv[++i]; // the list of files the player's mods replace
        else if (a == "--memstick" && i + 1 < argc) options.memstick_root = argv[++i];
        else if (a == "--extract-wiki" && i + 1 < argc) wiki_out = argv[++i];
        else if (a == "--trace") options.trace_imports = true;
        else if (a == "--quiet-overlays") g_log_overlays = false;
        else if (a == "--dump-frames" && i + 1 < argc) dump_folder = argv[++i];
        else if (a == "--dump-every" && i + 1 < argc) dump_every = std::max(1u, static_cast<unsigned>(std::stoul(argv[++i])));
        else if (a == "--dump-from" && i + 1 < argc) dump_from = std::stod(argv[++i]);
        else if (a == "--seconds" && i + 1 < argc) seconds = std::stod(argv[++i]);
        else if (a == "--window") window = true;
#if defined(MHF_HAS_FRONTEND)
        else if (a == "--damage-numbers") g_damage.enabled = true;
        else if (a == "--damage-calculated") continue; // older launchers, now automatic
        else if (a == "--damage-only-mine") g_damage.tuning.only_mine = 1;
        else if (a == "--damage-style" && i + 1 < argc) g_damage.tuning.style = std::clamp(std::stoi(argv[++i]), 0, 1);
        else if (a == "--damage-size" && i + 1 < argc) g_damage.tuning.size = std::clamp(std::stoi(argv[++i]), 30, 300);
        else if (a == "--damage-duration" && i + 1 < argc) g_damage.tuning.duration_ms = std::clamp(std::stoi(argv[++i]), 400, 2000);
        else if (a == "--damage-spread" && i + 1 < argc) g_damage.tuning.spread = std::clamp(std::stoi(argv[++i]), 0, 200);
#endif
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--renderer" && i + 1 < argc) renderer = argv[++i];
        else if (a == "--scale" && i + 1 < argc) render_scale = std::clamp(std::stoi(argv[++i]), 1, 10);
        else if (a == "--fps" && i + 1 < argc) target_fps = std::clamp(std::stoi(argv[++i]), 30, 180);
        else if (a == "--input" && i + 1 < argc) script = parse_input_script(argv[++i]);
        else if (a == "--name" && i + 1 < argc) options.osk_default_text = argv[++i];
        else if (a == "--font" && i + 1 < argc) options.custom_font = argv[++i]; // a font file of the player's
        else if (a == "--auto-dialogs") auto_dialogs = true;
        else if (a == "--smooth-textures") texture_filter = "linear";
        else if (a == "--texture-filter" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "auto" || mode == "linear" || mode == "nearest") texture_filter = mode;
            else std::fprintf(stderr, "[mhp3] --texture-filter: unknown mode '%s' (auto, linear, nearest), ignored\n", mode.c_str());
        }
        else if (a == "--smaa") smaa = true;
        else if (a == "--widescreen") widescreen = true; // enhancement, off by default
        else if (a == "--skip-intro") g_skip_intro.on = true; // enhancements, off by default
        else if (a == "--fast-transitions") g_fast_transitions.on = true;
        else if (a == "--fast-supply-box") g_fast_supply_box.on = true;
        else if (a == "--hall-chat") hall_chat = true;
        else if (a == "--hold-to-gather") g_hold_to_gather.on = true;
        else if (a == "--sharpness-gauge") g_sharpness_gauge = true;
        else if (a == "--hud-size" && i + 1 < argc) hud_size = std::clamp(std::stoi(argv[++i]), 50, 100); // enhancement
        else if (a == "--music-volume" && i + 1 < argc) options.music_volume = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--sfx-volume" && i + 1 < argc) options.sfx_volume = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--language" && i + 1 < argc) {
            // The PSP's system language. The launcher passes it to every game; this one has a single language.
            static const std::pair<std::string_view, int> languages[] = {
                {"jp", 0}, {"en", 1}, {"fr", 2}, {"es", 3}, {"de", 4}, {"it", 5},
            };
            const std::string_view code = argv[++i];
            for (const auto &[name, value] : languages) {
                if (code == name) options.system_language = value;
            }
        }
        else if (a == "--keymap" && i + 1 < argc) keyboard = mhf::host::parse_keymap(argv[++i]);
        else if (a == "--padmap" && i + 1 < argc) controller = mhf::host::parse_padmap(argv[++i]);
        else if (a == "--actions" && i + 1 < argc) actions = mhf::host::parse_action_map(argv[++i]);
        else if (a == "--controls-file" && i + 1 < argc) controls_file = argv[++i];
        else if (a == "--texture-pack" && i + 1 < argc) texture_pack = argv[++i];
        else if (a == "--pack-mipmaps") pack_mipmaps = true;
        else if (a == "--anisotropy" && i + 1 < argc) anisotropy = std::clamp(std::stoi(argv[++i]), 1, 16);
        else if (a == "--friends-file" && i + 1 < argc) friends_file = argv[++i];
        else if (a == "--friend-actions-file" && i + 1 < argc) friend_actions_file = argv[++i];
        else if (a == "--adhoc-server" && i + 1 < argc) options.adhoc_server = argv[++i]; // online play: an ad hoc server (PPSSPP's)
        else if (a == "--vpn-profile" && i + 1 < argc) options.vpn_profile = argv[++i]; // the player's .ovpn file
        else if (a == "--vpn-host" && i + 1 < argc) options.vpn_host = argv[++i]; // its server on the VPN
        else if (a == "--adhoc-nick" && i + 1 < argc) adhoc_nick = argv[++i];
        else if (a == "--adhoc-room" && i + 1 < argc) options.adhoc_room = argv[++i]; // a private room's code
        else if (a == "--adhoc-mac" && i + 1 < argc) {
            if (!mhf::psp::parse_adhoc_mac(argv[++i], options.adhoc_mac)) {
                std::fprintf(stderr, "[mhp3] --adhoc-mac: not a MAC address, ignored\n");
            }
        }
        else if (mhf::shared::camera_option(argc, argv, i)) {} // the analog and mouse cameras: enhancements, off by default
        else if (a.starts_with("--")) {
            // An option of another game's enhancements (the launcher passes the player's settings to every game):
            // not available in Portable 3rd yet, so it is skipped with its value, if it has one.
            const bool has_value = i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--");
            std::fprintf(stderr, "[mhp3] %s: not available in Portable 3rd yet, ignored\n", a.c_str());
            if (has_value) ++i;
        }
        else {
            std::fprintf(stderr, "usage: %s --iso <image.iso> --exe <prepared executable> [--memstick <dir>] [--window]\n", argv[0]);
            return 2;
        }
    }
    if (texture_pack.empty()) {
        if (const char *pack = std::getenv("MHF_TEXTURE_PACK")) texture_pack = pack;
    }
    if (options.disc_image.empty() || exe.empty()) {
        std::fprintf(stderr, "error: --iso and --exe are required\n");
        return 2;
    }
    if (!wiki_out.empty()) return extract_wiki(options.disc_image, exe, wiki_out);
    options.interactive_dialogs = window && !auto_dialogs; // in a window the player answers the system dialogs
    if (options.adhoc_server.empty()) {
        if (const char *server = std::getenv("MHF_ADHOC_SERVER")) options.adhoc_server = server;
    }
    options.adhoc_nickname = adhoc_nick.empty() ? options.osk_default_text : adhoc_nick;
    const std::string product_code = disc_product_code(options.disc_image);
    // The HD Ver. is a PSP remaster for the PS3: it needs the 64 MB and the second stick it had there.
    const bool remaster = product_code == "NPJB40001";
    if (remaster) {
        options.ram_size = 64u * 1024u * 1024u;
        options.second_stick = true;
    }
    // The HD Ver. gives the ad hoc library the PSP release's product code: the two play together.
    if (!options.adhoc_server.empty()) options.adhoc_product_code = remaster ? "ULJM05800" : product_code;
    // The halls' names start with this in every release (docs/14-rooms-and-friends.md section 1). Any other prefix the
    // game uses is learnt when it joins a hall.
    options.adhoc_hall_prefixes = {"MHP3Q0", "MHP3A0"};
    try {
        options.executable = exe;
        Runtime runtime{options};
        runtime.start_adhoc_network(); // a VPN server's VPN takes seconds: it starts while the game loads
        runtime.load_elf(exe);
        const auto programs = mhf::psp::generated::mhp3_programs();
        for (std::size_t i = 1; i < programs.size(); ++i) runtime.add_overlay(*programs[i]);
        // Nobody chose a nickname: the others see the hunter's name, in the chat and in the hall's list.
        if (hall_chat && options.adhoc_nickname == mhf::psp::RuntimeOptions{}.osk_default_text) runtime.set_adhoc_name_source(&hunter_name);
        runtime.register_hook("mh_overlay_prepare", &on_overlay_prepare);
        runtime.register_hook("mh_draw_wait", &on_draw_wait);
        runtime.register_hook("mh_camera_aspect_made", &on_camera_aspect_made); // widescreen (region map call patches)
        runtime.register_hook("mh_camera_aspect_reset", &on_camera_aspect_reset);
        runtime.register_hook("mh_camera_aspect_culling", &on_camera_aspect_culling);
        runtime.register_hook("mh_armour_defence", &on_armour_defence); // a set with a weapon in an armour's place
        // The analog camera (region map call patches); each reads the switch, so the in-game menu turns it on and off.
        runtime.register_hook("mh_camera_takes_pad", &on_camera_takes_pad);
        runtime.register_hook("mh_camera_buttons_copied", &on_camera_buttons_copied);
        runtime.register_hook("mh_camera_turn_buttons_test", &on_camera_turn_buttons_test);
        runtime.register_hook("mh_camera_turn_amount_chosen", &on_camera_turn_amount_chosen);
        runtime.register_hook("mh_camera_tilt_preset_chosen", &on_camera_tilt_preset_chosen);
        runtime.register_hook("mh_camera_turn_amount_right", &on_camera_turn_amount_chosen);
        runtime.register_hook("mh_camera_low_views", &on_camera_low_views);
        runtime.register_hook("mh_player_aims", &on_player_aims); // the stick's and the mouse's aim

        runtime.register_hook("mh_intro_next_screen", &on_intro_next_screen); // --skip-intro
        runtime.register_hook("mh_intro_title_screen", &on_intro_title_screen);
        runtime.register_hook("mh_supply_box_update", &on_supply_box_update);
        runtime.register_hook("mh_pad_updated", &on_pad_updated); // hold to gather and the sharpness gauge
        if (g_fast_transitions.mapped()) runtime.kernel_idle_poll([rt = &runtime] { return g_fast_transitions.hurry(*rt); });

        // Unattended runs: a time limit, scripted input and dumps of the screen.
        std::function<void()> extra;
        if (!dump_folder.empty() || seconds > 0 || !script.empty()) {
            if (!dump_folder.empty()) std::filesystem::create_directories(dump_folder);
            std::uint64_t last_slot = 0;
            unsigned frame = 0;
            bool was_active = false;
            extra = [=, rt = &runtime]() mutable {
                const std::uint64_t now = rt->now_us();
                if (seconds > 0 && static_cast<double>(now) > seconds * 1e6) {
                    std::fprintf(stderr, "[mhp3] time limit reached\n");
                    rt->dump_threads();
                    rt->exit_program_from_host(0);
                }
                if (!script.empty()) {
                    mhf::psp::ControllerState pad;
                    bool active = false;
                    const double t = static_cast<double>(now) / 1e6;
                    for (const auto &p : script) {
                        if (t < p.at_seconds || t >= p.at_seconds + p.duration) continue;
                        active = true;
                        pad.buttons |= p.buttons;
                        if (p.right_x == 0.0f && p.right_y == 0.0f) { // the d-pad itself, not the right stick
                            pad.dpad_buttons |= p.buttons & (mhf::psp::buttons::kUp | mhf::psp::buttons::kDown |
                                                             mhf::psp::buttons::kLeft | mhf::psp::buttons::kRight);
                        }
                        if (p.stick_x != 0) pad.lx = static_cast<std::uint8_t>(128 + p.stick_x);
                        if (p.stick_y != 0) pad.ly = static_cast<std::uint8_t>(128 + p.stick_y);
                        if (p.right_x != 0.0f) pad.right_stick_x = p.right_x;
                        if (p.right_y != 0.0f) pad.right_stick_y = p.right_y;
                    }
                    if (active || was_active) mhf::psp::set_controller_state(*rt, pad); // else the window's own input
                    was_active = active;
                }
                const std::uint64_t slot = now / mhf::psp::kVblankPeriodUs / dump_every;
                if (dump_folder.empty() || slot == last_slot || static_cast<double>(now) < dump_from * 1e6) return;
                last_slot = slot;
                char name[32];
                std::snprintf(name, sizeof name, "frame_%06u.png", ++frame);
                mhf::psp::dump_display(*rt, dump_folder / name);
            };
        }
        // RetroAchievements' notices (casual mode, when the launcher signed the player in): over the game in a window, in
        // the log otherwise.
        std::function<void(mhf::achievements::Notice)> achievement_notice = mhf::psp::achievement_log_notices();
#if defined(MHF_HAS_FRONTEND)
        mhf::psp::Frontend frontend;
        if (!frontend.set_renderer(renderer)) {
            std::fprintf(stderr, "[mhp3] --renderer %s: not a renderer (gl, vulkan)\n", renderer.c_str());
            return 2;
        }
        const mhf::psp::TextureFilter filter_mode =
            mhf::psp::parse_texture_filter(texture_filter).value_or(mhf::psp::TextureFilter::Auto);
        if (window && frontend.open(window_title(options.disc_image).c_str(), false, 2, true, render_scale, fullscreen,
                                    filter_mode, target_fps, keyboard, controller)) {
            if (region::mh_damage_ready.value_or(0)) {
                mhf::mhp3::damage::register_hooks<g_damage>(runtime);
                for (auto &option : g_damage.options()) frontend.add_enhancement("Hunting", std::move(option));
            } else {
                g_damage.enabled = false;
            }
            frontend.set_controls_file(controls_file);
            frontend.set_friends_files(friends_file, friend_actions_file);
            achievement_notice = mhf::psp::achievement_window_notices(frontend);
            frontend.set_smaa(smaa);
            frontend.set_hud(hud_size);
            frontend.set_widescreen(widescreen);
            if (!texture_pack.empty()) {
                frontend.set_texture_pack(texture_pack, product_code, pack_mipmaps, anisotropy);
            }
            mhf::shared::add_camera_options(frontend);
            frontend.set_actions("mhp3", actions, [rt = &runtime] { return mhf::mhp3::action_state(*rt); });
            g_hold_to_gather.input_blocked = [&frontend] { return frontend.game_input_blocked(); };
            if (mhf::mhp3::hold_to_gather_mapped()) mhf::shared::offer_hold_to_gather(frontend, g_hold_to_gather.on);
            if (mhf::mhp3::sharpness_mapped()) mhf::shared::offer_sharpness_gauge(frontend, g_sharpness_gauge);
            if (g_fast_transitions.mapped()) mhf::shared::offer_fast_transitions(frontend, g_fast_transitions);
            if (region::mh_player_supply_wait) mhf::shared::offer_fast_supply_box(frontend, g_fast_supply_box);
            if (!options.adhoc_server.empty()) mhf::shared::offer_hall_chat(frontend, hall_chat);
            // Widescreen: the shape the frontend works out from the window reaches the game's camera at every poll.
            extra = [rt = &runtime, fe = &frontend, previous = std::move(extra)]() {
                keep_camera_aspect(*rt, fe->game_aspect());
                fe->set_sharpness(g_sharpness_left);
                g_damage.refresh(*fe, *rt);
                if (previous) previous();
            };
            frontend.attach(runtime, extra);
        } else if (window) {
            std::fprintf(stderr, "error: the game window could not be opened (see the messages above)\n");
            return 3;
        } else if (extra) {
            runtime.kernel_host_poll(extra);
        }
#else
        (void)fullscreen;
        (void)render_scale;
        (void)target_fps;
        (void)texture_filter;
        (void)smaa;
        (void)hud_size;
        (void)widescreen;
        (void)keyboard;
        (void)actions;
        (void)controller;
        (void)controls_file;
        (void)friends_file;
        (void)friend_actions_file;
        (void)pack_mipmaps;
        (void)anisotropy;
        if (window) std::fprintf(stderr, "[mhp3] built without the SDL frontend; running headless\n");
        if (extra) runtime.kernel_host_poll(extra);
#endif
        const auto achievements = mhf::psp::start_achievements(runtime, options.disc_image, achievement_notice);
        const int status = runtime.run(*programs[0], "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN");
#if defined(MHF_HAS_FRONTEND)
        g_damage.report();
#endif
        return status;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
