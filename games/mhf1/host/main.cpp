// Monster Hunter Freedom (PSP) on the MHForever PSP platform (docs/16-mhf1-module.md).
//
// The game program: loads the developer's prepared executable, installs the recompiled code (the executable's and its
// overlays'), connects the hooks its region map names and runs the game, in a window (platforms/psp/frontend) or
// headless for tests.
//
// Usage: mhf1 --iso <image.iso> --exe <prepared executable> [--memstick <dir>] [--window] [--fullscreen] [--renderer gl|vulkan] [--scale N]
//             [--fps 30..180] [--widescreen] [--seconds N] [--dump-frames <dir> [--dump-every N] [--dump-from S]]
//             [--input "<seconds>:<button>,..."] [--name <text>] [--auto-dialogs] [--trace] [--quiet-overlays]
//             [--adhoc-server host[:port]|vpn] [--adhoc-nick <name>] [--adhoc-mac AA:BB:CC:DD:EE:FF] [--adhoc-room CODE] [--hall-chat]
//             [--vpn-profile <certificate.ovpn>] [--vpn-host host[:port]] (docs/34-vpn-server.md)
//             [--skip-intro] [--fast-transitions] [--hold-to-gather] [--sharpness-gauge] [--extract-wiki <file>]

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

#if !__has_include("mhf1_region_data.hpp")
#error "mhf1_region_data.hpp is missing from MHF_MHF1_GENERATED: re-run games/mhf1/tools/prepare.py"
#endif
#include "mhf1_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

#include "../../shared/analog_camera.hpp"
#include "../../shared/enhancements.hpp"
#include "../../shared/hall_chat.hpp"
#include "../../shared/widescreen.hpp"
#include "../wiki/wiki.hpp"
#if defined(MHF_HAS_FRONTEND)
#include "../../shared/hunter_state.hpp"
#include "achievement_notices.hpp"
#include "psp_frontend.hpp"
#include "texture_images.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <optional>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::psp::generated {
std::span<const Program *const> mhf1_programs(); // the recompiled programs: the executable's, then its overlays'
}

namespace {

using mhf::psp::Context;
using mhf::psp::Runtime;
namespace region = mhf::psp::generated::mhf1_region_data;

// The enhancements Freedom shares with Freedom Unite (games/shared, docs/06-mhfu-module.md section 9): where this release
// keeps what they read. Off by default; the in-game menu turns them on and off, except Skip intro.
constexpr std::uint32_t kCockpitMenu = 0x2CB, kCockpitWindow = 0x22F; // Cockpit: not 0 while a menu, a window is open
mhf::shared::SkipIntro g_skip_intro{{.first_scene = region::mh_intro_first_scene.value_or(0),
                                     .title_scene = region::mh_intro_title_scene.value_or(0),
                                     .sound_sets = region::mh_intro_sound_sets.value_or(0),
                                     .sound_banks = region::mh_intro_sound_banks.value_or(0),
                                     .sub = region::mh_intro_sub.value_or(0)}};
mhf::shared::FastTransitions g_fast_transitions{{.frame_started = region::mh_frame_started.value_or(0),
                                                 .frame_vblanks = region::mh_frame_vblanks.value_or(0),
                                                 .fade_task = region::mh_fade_task.value_or(0),
                                                 .file_system = region::mh_file_system.value_or(0),
                                                 .loading_screen_on = 0x2660C,
                                                 .fade_fields = 0x18}};
constexpr mhf::shared::HoldLayout kHoldLayout{.game_sys = region::mh_game_sys.value_or(0),
                                              .player_manager = region::mh_player_manager.value_or(0),
                                              .cockpit = region::mh_cockpit.value_or(0),
                                              .pad_pressed = region::mh_pad_pressed.value_or(0),
                                              .stage_manager = region::mh_stage_manager.value_or(0),
                                              .stage_nodes = region::mh_stage_gathering_nodes.value_or(0),
                                              .dynamic_nodes = region::mh_gathering_dynamic_nodes.value_or(0),
                                              .farm_control = region::mh_farm_control.value_or(0),
                                              .cockpit_menu = kCockpitMenu,
                                              .inventory = 0x5AA,
                                              .player_inventory = true,
                                              .selected_item = 0x62E,
                                              .wide_area = false,
                                              .dynamic_node_size = 28,
                                              .farm = 0x4730,
                                              .farm_spot = 0x534,
                                              .farm_lists = mhf::shared::kFreedomFarm,
                                              .cockpit_window = kCockpitWindow,
                                              .position = 0x230,
                                              .area = 0x2CA,
                                              .action_group = 0x2C8,
                                              .action_phase = 0x1F5,
                                              .stance = 0x42C,
                                              .ready = 0,
                                              .farm_busy = 0x21,
                                              .wide_farm_busy = false,
                                              .pickaxes = {0x71, 0x72, 0x73, 0xBD},
                                              .bug_nets = {0x75, 0x76, 0x77, 0xBE}};
mhf::shared::HoldToGather g_hold_to_gather{kHoldLayout};
[[maybe_unused]] constexpr mhf::shared::SharpnessLayout kSharpnessLayout{.game_sys = region::mh_game_sys.value_or(0),
                                                        .player_manager = region::mh_player_manager.value_or(0),
                                                        .cockpit = region::mh_cockpit.value_or(0),
                                                        .weapons = region::mh_blademaster_weapons.value_or(0),
                                                        .model_classes = region::mh_weapon_model_classes.value_or(0),
                                                        .bars = region::mh_sharpness_bars.value_or(0),
                                                        .cockpit_menu = kCockpitMenu, .cockpit_window = kCockpitWindow,
                                                        .most = 0x10F6, .left = 0x10F4, .colours = 6, .weapon = 0x508,
                                                        .weapon_bytes = 20, .weapon_bar = 2, .weapon_classes = 7,
                                                        .wide_model = false};
std::atomic<bool> g_sharpness_gauge{false};

mhf::shared::FastSupplyBox g_fast_supply_box{.cooldown = 0x53E};
// The hunter's name, for the ad hoc server when the player gave no nickname.
std::string hunter_name(Runtime &rt) { return mhf::shared::hunter_name(rt, region::mh_game_sys.value_or(0), 0x2A4); }
void on_supply_box_update(Runtime &rt, Context &ctx) { g_fast_supply_box.update(rt, ctx.gpr[5]); }
void on_intro_title_screen(Runtime &rt, Context &ctx) { g_skip_intro.title_screen(rt, ctx); }
void on_pad_updated(Runtime &rt, Context &ctx) { g_hold_to_gather.pad_updated(rt, ctx); }

#if defined(MHF_HAS_FRONTEND)
// The advanced controls: where this release keeps what they read. All 0 (nothing is known, every button keeps its simple
// meaning) in a release whose map lacks them.
constexpr mhf::shared::HunterLayout kHunterLayout{.game_sys = region::mh_game_sys.value_or(0),
                                                  .player_manager = region::mh_player_manager.value_or(0),
                                                  .cockpit = region::mh_cockpit.value_or(0),
                                                  .farm_control = region::mh_farm_control.value_or(0),
                                                  .blade_weapons = region::mh_blademaster_weapons.value_or(0),
                                                  .gun_weapons = region::mh_gun_weapons.value_or(0),
                                                  .model_classes = region::mh_weapon_model_classes.value_or(0),
                                                  .weapon_classes = 7,
                                                  .cockpit_menu = kCockpitMenu,
                                                  .control_busy = 0x12,
                                                  .stance = 0x42C,
                                                  .weapon = 0x508,
                                                  .blade_bytes = 20,
                                                  .gun_bytes = 20,
                                                  .wide_model = false,
                                                  .box_flags = 0x5FC,
                                                  .box_open = 0x2,
                                                  .stage_manager = region::mh_stage_manager.value_or(0),
                                                  .results_step = 0x2C,
                                                  .results_steps = 0x1C};
#endif

bool g_log_overlays = true;

// Hook on mh_overlay_prepare(image, size): the overlay image (header included) is in guest memory and its static
// initializers are about to run, so its recompiled code becomes the active one for its region now. The overlay's id is
// the header's second word, as in Freedom Unite.
void on_overlay_prepare(Runtime &rt, Context &ctx) {
    const std::uint32_t image = ctx.gpr[4];
    const auto overlay_id = static_cast<std::int32_t>(rt.memory().load32(image + 4));
    const bool ok = rt.activate_overlay(overlay_id, &ctx);
    if (g_log_overlays || !ok) {
        std::fprintf(stderr, "[mhf1] overlay %d %s at %08X\n", overlay_id, ok ? "activated" : "UNKNOWN", image);
    }
    if (ok) g_skip_intro.overlay_loaded(rt);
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

// --analog-camera and --mouse-camera (games/shared/analog_camera.hpp): the hooks in the camera's d-pad code. The camera
// is in s4 and its tilt state in s0.
constexpr int kRegV0 = 2, kRegV1 = 3, kRegA0 = 4, kRegS0 = 16, kRegS2 = 18, kRegS4 = 20;
constexpr std::uint32_t kCameraPresetTable = 0x6C; // u32 in the camera: the presets (the area's own, or the default)
constexpr std::uint32_t kCameraButtons = 0x84;     // u16 in the camera: the buttons held, copied from the pad each frame
constexpr std::uint32_t kTiltLevel = 0x14;         // u8 in the tilt state: 0 (from above) to 4 (from below)
constexpr std::uint32_t kGameSysCameraSetting = 0x492F; // s8 in GameSys: the camera setting, not 0 reverses the tilt

constexpr std::uint32_t kPlayerFlags = 0x4A0, kPlayerFlagKeepsTurn = 0x100; // u32 in the Player

// While the hunter aims through a bowgun's scope, the camera does not take the whole pad and the hunter's aim state is
// not 0 (each step of the aim sets it to 5 or 10 and it counts down): the mouse and the stick then move the aim.
constexpr mhf::shared::AimLayout kPlayerAim{.yaw = 0x224, .yaw_copy = 0x350, .scope = 0x544, .height = 0x66C};

// The camera takes this frame's whole pad; its last step comes right after (the next hook), whether it does or not.
bool g_camera_takes_pad = false;
void on_camera_takes_pad(Runtime &, Context &) { g_camera_takes_pad = true; }

// The camera has its buttons (into s0, its button copy). In some of the hunter's moves (v0 is 1, a flag in the Player,
// s2) it leaves Left and Right out.
void on_camera_buttons_copied(Runtime &rt, Context &ctx) {
    const bool whole = std::exchange(g_camera_takes_pad, false);
    const std::uint32_t copy = ctx.gpr[kRegS0] + kCameraButtons, flags = ctx.gpr[kRegS2] + kPlayerFlags;
    const bool turns = !whole || (ctx.gpr[kRegV0] & 0xFFu) != 1u || !rt.memory().contains(flags, 4) ||
                       (rt.memory().load32(flags) & kPlayerFlagKeepsTurn) == 0;
    mhf::shared::camera_buttons_copied(rt, {copy, copy + 2}, whole, turns, ctx.gpr[kRegS2], &kPlayerAim);
}

// Before the camera tests the turn buttons (its button copy is in v0 as well).
void on_camera_turn_buttons_test(Runtime &rt, Context &ctx) {
    if (const auto held = mhf::shared::camera_turn_buttons(rt, ctx.gpr[kRegS4] + kCameraButtons)) ctx.gpr[kRegV0] = *held;
}

void on_camera_turn_amount_chosen(Runtime &, Context &ctx) { ctx.gpr[kRegV1] = mhf::shared::camera_turn_amount(ctx.gpr[kRegV1]); }

void on_camera_tilt_preset_chosen(Runtime &rt, Context &ctx) {
    const auto &memory = rt.memory();
    const std::uint32_t camera = ctx.gpr[kRegS4], setting = memory.load32(*region::mh_game_sys) + kGameSysCameraSetting;
    if (!memory.contains(camera + kCameraPresetTable, 4)) return;
    const bool reversed = memory.contains(setting) && memory.load8(setting) != 0;
    mhf::shared::camera_tilt(rt, camera, ctx.gpr[kRegS0] + kTiltLevel, mhf::shared::table_views(memory.load32(camera + kCameraPresetTable)), reversed);
}

// --widescreen (games/shared/widescreen.hpp).
mhf::shared::WideCamera g_wide_camera;
void on_camera_aspect_made(Runtime &, Context &ctx) { g_wide_camera.set_up(ctx, ctx.gpr[kRegS0]); }
void on_camera_aspect_reset(Runtime &, Context &ctx) { g_wide_camera.set_up(ctx, ctx.gpr[kRegA0]); }
// Who is drawn follows the picture's shape and field of view (games/shared/widescreen.hpp).
void on_camera_aspect_culling(Runtime &rt, Context &ctx) { mhf::shared::widen_culling(rt.memory(), ctx.gpr[16], 0xBB0); } // s0 is the camera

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

// The disc's product code ("ULES00318") from its PARAM.SFO: what texture packs name the game by.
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

// --extract-wiki: the game wiki's data from the player's own copy (games/mhf1/wiki, docs/29-wiki-mhf1.md), for the launcher.
// Runs before anything else starts and exits: no window, no game. 3 when this release's tables are not mapped.
int extract_wiki(const std::filesystem::path &iso, const std::string &exe, const std::filesystem::path &out) {
    mhf::mhf1::wiki::Layout layout;
    bool mapped = true;
    for (const auto &[to, value] : std::initializer_list<std::pair<std::uint32_t *, std::optional<std::uint32_t>>>{
             {&layout.items, region::mh_wiki_items},
             {&layout.blade_weapons, region::mh_wiki_blade_weapons},
             {&layout.gun_weapons, region::mh_wiki_gun_weapons},
             {&layout.armor, region::mh_wiki_armor},
             {&layout.weapon_model_classes, region::mh_wiki_weapon_model_classes},
             {&layout.attack_multipliers, region::mh_wiki_attack_multipliers},
             {&layout.sharpness_bars, region::mh_wiki_sharpness_bars},
             {&layout.armor_recipes, region::mh_wiki_armor_recipes},
             {&layout.weapon_recipes, region::mh_wiki_weapon_recipes},
             {&layout.weapon_upgrades, region::mh_wiki_weapon_upgrades},
             {&layout.skill_activations, region::mh_wiki_skill_activations},
             {&layout.combo_list, region::mh_wiki_combo_list},
             {&layout.combo_index, region::mh_wiki_combo_index},
             {&layout.combo_records, region::mh_wiki_combo_records},
             {&layout.combo_amounts, region::mh_wiki_combo_amounts},
             {&layout.combo_rates, region::mh_wiki_combo_rates},
             {&layout.sprites, region::mh_wiki_sprites},
             {&layout.item_icon_colors, region::mh_wiki_item_icon_colors},
             {&layout.weapon_class_sprites, region::mh_wiki_weapon_class_sprites},
             {&layout.rarity_colors, region::mh_wiki_rarity_colors},
             {&layout.rarity_palette, region::mh_wiki_rarity_palette},
             {&layout.monster_notes, region::mh_wiki_monster_notes},
             {&layout.key_quests_hall, region::mh_wiki_key_quests_hall},
             {&layout.key_quests_village, region::mh_wiki_key_quests_village},
             {&layout.lobby.file, region::mh_wiki_lobby_file},
             {&layout.lobby.address, region::mh_wiki_lobby_address},
             {&layout.quest.file, region::mh_wiki_quest_file},
             {&layout.quest.address, region::mh_wiki_quest_address},
             {&layout.game.file, region::mh_wiki_game_file},
             {&layout.game.address, region::mh_wiki_game_address},
             {&layout.monster_parts, region::mh_wiki_monster_parts},
             {&layout.shop_store, region::mh_wiki_shop_store},
             {&layout.shop_store_87, region::mh_wiki_shop_store_87},
             {&layout.shop_books, region::mh_wiki_shop_books},
             {&layout.shop_peddler, region::mh_wiki_shop_peddler},
             {&layout.carve_columns, region::mh_wiki_carve_columns},
             {&layout.draw_lists, region::mh_wiki_draw_lists},
             {&layout.map_areas, region::mh_wiki_map_areas},
             {&layout.farm_mining[0], region::mh_wiki_farm_mining_1},
             {&layout.farm_mining[1], region::mh_wiki_farm_mining_2},
             {&layout.farm_mining[2], region::mh_wiki_farm_mining_3},
             {&layout.farm_bugs[0], region::mh_wiki_farm_bugs_1},
             {&layout.farm_bugs[1], region::mh_wiki_farm_bugs_2},
             {&layout.farm_bugs[2], region::mh_wiki_farm_bugs_3},
             {&layout.farm_fishing, region::mh_wiki_farm_fishing},
             {&layout.farm_field, region::mh_wiki_farm_field},
             {&layout.farm_seed_red, region::mh_wiki_farm_seed_red},
             {&layout.farm_seed_green, region::mh_wiki_farm_seed_green},
             {&layout.text_first, region::mh_wiki_text_first},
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
        std::fprintf(stderr, "[mhf1] --extract-wiki: the wiki is not mapped for this release\n");
        return 3;
    }
    decltype(mhf::mhf1::wiki::Input::encode_png) encode_png;
#if defined(MHF_HAS_FRONTEND)
    encode_png = [](std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
        return mhf::psp::textures::encode_png(width, height, rgba.data());
    };
#endif
    return mhf::mhf1::wiki::extract_file(iso, exe, out, layout, disc_product_code(iso), encode_png);
}

} // namespace

int main(int argc, char **argv) {
    mhf::psp::RuntimeOptions options;
    std::string exe;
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
    std::string wiki_out;              // --extract-wiki <file>: the wiki's data, then exit
    std::string friends_file, friend_actions_file; // --friends-file, --friend-actions-file: friends in the Online tab
    std::string adhoc_nick;                        // --adhoc-nick: the name other players see online (default: --name)
    bool hall_chat = false;                        // --hall-chat: the players of a hall write to each other (T key)
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--iso" && i + 1 < argc) options.disc_image = argv[++i];
        else if (a == "--exe" && i + 1 < argc) exe = argv[++i];
        else if (a == "--mods" && i + 1 < argc) options.mods = argv[++i]; // the list of files the player's mods replace
        else if (a == "--extract-wiki" && i + 1 < argc) wiki_out = argv[++i];
        else if (a == "--memstick" && i + 1 < argc) options.memstick_root = argv[++i];
        else if (a == "--trace") options.trace_imports = true;
        else if (a == "--quiet-overlays") g_log_overlays = false;
        else if (a == "--dump-frames" && i + 1 < argc) dump_folder = argv[++i];
        else if (a == "--dump-every" && i + 1 < argc) dump_every = std::max(1u, static_cast<unsigned>(std::stoul(argv[++i])));
        else if (a == "--dump-from" && i + 1 < argc) dump_from = std::stod(argv[++i]);
        else if (a == "--seconds" && i + 1 < argc) seconds = std::stod(argv[++i]);
        else if (a == "--window") window = true;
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
            else std::fprintf(stderr, "[mhf1] --texture-filter: unknown mode '%s' (auto, linear, nearest), ignored\n", mode.c_str());
        }
        else if (a == "--smaa") smaa = true;
        else if (a == "--widescreen") widescreen = true; // enhancement, off by default
        else if (a == "--hud-size" && i + 1 < argc) hud_size = std::clamp(std::stoi(argv[++i]), 50, 100); // enhancement
        else if (a == "--music-volume" && i + 1 < argc) options.music_volume = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--sfx-volume" && i + 1 < argc) options.sfx_volume = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--language" && i + 1 < argc) {
            // The PSP's system language, which the game reads with sceUtilityGetSystemParamInt(8): it preselects the
            // language on the boot's language screen.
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
                std::fprintf(stderr, "[mhf1] --adhoc-mac: not a MAC address, ignored\n");
            }
        }
        else if (a == "--skip-intro") g_skip_intro.on = true; // enhancements, off by default
        else if (a == "--fast-transitions") g_fast_transitions.on = true;
        else if (a == "--fast-supply-box") g_fast_supply_box.on = true;
        else if (a == "--hall-chat") hall_chat = true;
        else if (a == "--hold-to-gather") g_hold_to_gather.on = true;
        else if (a == "--sharpness-gauge") g_sharpness_gauge = true;
        else if (mhf::shared::camera_option(argc, argv, i)) {} // the analog and mouse cameras: enhancements, off by default
        else if (a.starts_with("--")) {
            // An option of another game's enhancements (the launcher passes the player's settings to every game):
            // not available in Freedom yet, so it is skipped with its value, if it has one.
            const bool has_value = i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--");
            std::fprintf(stderr, "[mhf1] %s: not available in Freedom yet, ignored\n", a.c_str());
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
    if (!options.adhoc_server.empty()) options.adhoc_product_code = disc_product_code(options.disc_image);
    // The halls' names start with this in every release (docs/14-rooms-and-friends.md section 1). Any other prefix the
    // game uses is learnt when it joins a hall.
    options.adhoc_hall_prefixes = {"MHPSP0"};
    try {
        options.executable = exe;
        Runtime runtime{options};
        runtime.start_adhoc_network(); // a VPN server's VPN takes seconds: it starts while the game loads
        runtime.load_elf(exe);
        const auto programs = mhf::psp::generated::mhf1_programs();
        for (std::size_t i = 1; i < programs.size(); ++i) runtime.add_overlay(*programs[i]);
        // Nobody chose a nickname: the others see the hunter's name, in the chat and in the hall's list.
        if (hall_chat && options.adhoc_nickname == mhf::psp::RuntimeOptions{}.osk_default_text) runtime.set_adhoc_name_source(&hunter_name);
        runtime.register_hook("mh_overlay_prepare", &on_overlay_prepare);
        runtime.register_hook("mh_draw_wait", &on_draw_wait);
        // The analog camera (region map call patches); each reads the switch, so the in-game menu turns it on and off.
        runtime.register_hook("mh_camera_takes_pad", &on_camera_takes_pad);
        runtime.register_hook("mh_camera_buttons_copied", &on_camera_buttons_copied);
        runtime.register_hook("mh_camera_turn_buttons_test", &on_camera_turn_buttons_test);
        runtime.register_hook("mh_camera_turn_amount_chosen", &on_camera_turn_amount_chosen);
        runtime.register_hook("mh_camera_tilt_preset_chosen", &on_camera_tilt_preset_chosen);
        runtime.register_hook("mh_camera_aspect_made", &on_camera_aspect_made); // --widescreen
        runtime.register_hook("mh_camera_aspect_reset", &on_camera_aspect_reset);
        runtime.register_hook("mh_camera_aspect_culling", &on_camera_aspect_culling);
        runtime.register_hook("mh_intro_title_screen", &on_intro_title_screen); // --skip-intro's sounds
        runtime.register_hook("mh_supply_box_update", &on_supply_box_update);
        runtime.register_hook("mh_pad_updated", &on_pad_updated);               // hold to gather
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
                    std::fprintf(stderr, "[mhf1] time limit reached\n");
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
            std::fprintf(stderr, "[mhf1] --renderer %s: not a renderer (gl, vulkan)\n", renderer.c_str());
            return 2;
        }
        const mhf::psp::TextureFilter filter_mode =
            mhf::psp::parse_texture_filter(texture_filter).value_or(mhf::psp::TextureFilter::Auto);
        if (window && frontend.open(window_title(options.disc_image).c_str(), false, 2, true, render_scale, fullscreen,
                                    filter_mode, target_fps, keyboard, controller)) {
            frontend.set_controls_file(controls_file);
            frontend.set_friends_files(friends_file, friend_actions_file);
            achievement_notice = mhf::psp::achievement_window_notices(frontend);
            frontend.set_hud(hud_size);
            frontend.set_world_scale(1000.0f); // it draws a hunter's step as 0.1, Freedom Unite as 100
            frontend.set_smaa(smaa);
            frontend.set_widescreen(widescreen);
            if (!texture_pack.empty()) {
                frontend.set_texture_pack(texture_pack, disc_product_code(options.disc_image), pack_mipmaps, anisotropy);
            }
            mhf::shared::add_camera_options(frontend);
            g_hold_to_gather.input_blocked = [&frontend] { return frontend.game_input_blocked(); };
            if (kHoldLayout.quest_mapped()) mhf::shared::offer_hold_to_gather(frontend, g_hold_to_gather);
            if (kSharpnessLayout.mapped()) mhf::shared::offer_sharpness_gauge(frontend, g_sharpness_gauge);
            if (g_fast_transitions.mapped()) mhf::shared::offer_fast_transitions(frontend, g_fast_transitions);
            mhf::shared::offer_fast_supply_box(frontend, g_fast_supply_box);
            if (!options.adhoc_server.empty()) mhf::shared::offer_hall_chat(frontend, hall_chat);
            extra = [rt = &runtime, fe = &frontend, read_at = std::uint64_t{0}, previous = std::move(extra)]() mutable {
                g_wide_camera.keep(rt->memory(), fe->game_aspect());
                if (previous) previous();
                if (const std::uint64_t now = rt->now_us(); now < read_at || now - read_at >= 50'000) { // a few times a second
                    read_at = now;
                    fe->set_sharpness(g_sharpness_gauge ? mhf::shared::sharpness_left(*rt, kSharpnessLayout) : std::nullopt);
                }
            };
            frontend.set_actions("mhf1", actions, [rt = &runtime] { return mhf::shared::hunter_state(*rt, kHunterLayout); });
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
        if (window) std::fprintf(stderr, "[mhf1] built without the SDL frontend; running headless\n");
        if (extra) runtime.kernel_host_poll(extra);
#endif
        const auto achievements = mhf::psp::start_achievements(runtime, options.disc_image, achievement_notice);
        return runtime.run(*programs[0], "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN");
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
