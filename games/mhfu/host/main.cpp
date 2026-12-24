// Freedom Unite host: runs the recompiled game against the player's own ISO (docs/06-mhfu-module.md).
//
// usage: mhfu --iso <image.iso> --exe <decrypted executable> [--trace] [--memstick <dir>]
//             [--window] [--auto-dialogs] [--dump-frames <dir> [--dump-every N] [--dump-from S]] [--seconds S] [--quiet-overlays]
//             [--input "<seconds>:<button>,..."] [--name <text>] [--software] [--renderer gl|vulkan] [--scale N] [--fullscreen]
//             [--texture-filter auto|linear|nearest] [--smaa] [--texture-pack <folder> [--pack-mipmaps] [--anisotropy 1|2|4|8|16]] [--fps 30..180] [--fps-counter] [--hud-size 50-100] [--widescreen] [--true-weapon-values] [--fast-supply-box] [--fast-transitions] [--quest-return] [--key-quests] [--loadouts] [--weapon-tree | --weapon-tree-all] [--hall-chat] [--hall-change-equipment] [--hall-felyne-meal]
//             [--sharpness-gauge] [--extract-wiki <file>]
//             [--damage-numbers] [--damage-only-mine] [--damage-style 0|1] [--damage-size N] [--damage-duration MS] [--damage-spread N]
//             [--smithy-browse [--smithy-layout]]
//             [--analog-camera [--analog-camera-turn-speed 50-200] [--analog-camera-tilt-speed 50-200]]
//             [--mouse-camera [--mouse-camera-speed 25-300]]
//             [--gathering-indicators] [--auto-gathering-tools] [--hold-to-gather]
//             [--horn-songs [--horn-songs-place next-to-sheet|top-middle|under-names|bottom-left|custom:X,Y]]
//             [--projected-shadows [--no-whole-map-shadows] [--shadow-quality 0-2] [--shadow-darkness 0-100]]
//             [--music-volume 0-100] [--sfx-volume 0-100] [--font <font file>]
//             [--language en|fr|de|es|it|jp] [--skip-intro]
//             [--keymap "south=KeyK,east=KeyL,..."] [--padmap "south=south,left_shoulder=left_shoulder+left_trigger,..."]
//             [--actions "hunt.gather=KeyE|Mouse4,..."] (core/host/actions.hpp)
//             [--controls-file <path>]
//             [--adhoc-server host[:port]] [--adhoc-nick <name>] [--adhoc-mac AA:BB:CC:DD:EE:FF] [--adhoc-room CODE]
// The executable supplies the initial data sections. The launcher's installer prepares it from the player's own disc image
// (launcher/native/install/); developer builds can also point --exe at a file that matches region.toml's dev_executable.

#include "gathering.hpp"
#include "gathering_game_art.hpp"
#include "data_bin.hpp"
#include "key_quests.hpp"
#include "quest_return.hpp"
#include "wiki_extract.hpp"
#include "texture_images.hpp"
#include "texture_pack.hpp"
#include "mhf/psp/abi.hpp"
#include "mhf/psp/achievements.hpp"
#include "mhf/psp/frame_dump.hpp"
#include "mhf/psp/generated.hpp"
#include "mhf/psp/host.hpp"
#include "mhf/psp/runtime.hpp"
#include "iso9660.hpp"
#include "param_sfo.hpp"

#include "host/actions.hpp"
#include "host/game_actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"

#if !__has_include("mhfu_region_data.hpp")
#error "mhfu_region_data.hpp is missing from MHF_MHFU_GENERATED: re-run games/mhfu/tools/prepare.py"
#endif
#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>

#if defined(MHF_HAS_FRONTEND)
#include "horn_songs.hpp"
#include "sharpness.hpp"
#include "action_state.hpp"
#include "achievement_notices.hpp"
#include "loadouts.hpp"
#include "weapon_tree.hpp"
#include "psp_frontend.hpp"
#include "damage/hud.hpp"
#include "shadow_textures.hpp"
#endif
#include <cstdlib>
#include <cstring>
#include <exception>
#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// The PSP's system languages, by the value sceUtilityGetSystemParamInt(8) reports for each.
constexpr std::pair<std::string_view, int> kLanguages[] = {
    {"jp", 0}, {"en", 1}, {"fr", 2}, {"es", 3}, {"de", 4}, {"it", 5},
};

// Where the boot's language screen waits: the region map's data entry (`mh_language_screen_stage` in its
// symbols.toml), generated into mhfu_region_data.hpp. Never a number here — the same address means something else in
// another build, so pressing at it there could answer the wrong screen. A release whose map does not name it (the
// Japanese one, single-language and with no such screen) only gets the language preselected, with no press at all.
constexpr std::optional<std::uint32_t> kLanguageScreenStageAddress =
    mhf::psp::generated::mhfu_region_data::mh_language_screen_stage;
constexpr std::uint32_t kLanguageScreenStageValue = 7u;

namespace mhf::psp::generated {
std::span<const Program *const> mhfu_programs();
}

namespace {

using mhf::psp::Context;
using mhf::psp::Runtime;
namespace region = mhf::psp::generated::mhfu_region_data;
mhf::mhfu::Gathering g_gathering;
void on_gathering_update(Runtime &rt, Context &ctx) { g_gathering.update(rt, ctx); }
void on_pad_updated(Runtime &rt, Context &) { g_gathering.pad_updated(rt); }

#if defined(MHF_HAS_FRONTEND)
mhf::mhfu::damage::Hud g_damage;
#endif

bool g_log_overlays = true;

// The "0" the element value formats print after the value, for every language a release can load; each release maps
// its own languages. The chosen language's menu text is loaded at run time, each language at its own place, so only
// that language's entries hold the formats.
constexpr std::optional<std::uint32_t> kElementValueFormatZeros[] = {
    region::mh_element_value_format_zero_en, region::mh_dual_element_value_zero_en,
    region::mh_element_value_format_zero_fr, region::mh_dual_element_value_zero_fr,
    region::mh_element_value_format_zero_de, region::mh_dual_element_value_zero_de,
    region::mh_element_value_format_zero_es, region::mh_dual_element_value_zero_es,
    region::mh_element_value_format_zero_it, region::mh_dual_element_value_zero_it,
    region::mh_element_value_format_zero_ja, region::mh_dual_element_value_zero_ja,
};

// --true-weapon-values needs the multipliers and the formats of at least one language; a release without them does not
// offer it.
// The FUComplete program (MHF_MHFU_PROGRAM_NAME mhfu-fuc): its own options replace true weapon values, and it rewrites
// the camera function the analog camera's call patches are in (they do not run there).
#if defined(MHF_MHFU_FUC) && MHF_MHFU_FUC
constexpr bool kFucomplete = true;
#else
constexpr bool kFucomplete = false;
#endif

constexpr bool kTrueWeaponValuesMapped =
    region::mh_attack_display_multipliers &&
    std::ranges::any_of(kElementValueFormatZeros,
                        [](const std::optional<std::uint32_t> &zero) { return zero.has_value(); });

// True when the byte at `zero` is the "0" that ends a "%<digit>d0" format: the loaded language's text is there, not
// another language's (and not one this function already cut short). The "0" must be the format's last character, so
// cutting it never drops more text.
bool is_value_format_zero(const psprecomp::GuestMemory &memory, std::uint32_t zero) {
    const std::uint8_t width = memory.load8(zero - 2u);
    return memory.load8(zero - 3u) == '%' && width >= '0' && width <= '9' && memory.load8(zero - 1u) == 'd' &&
           memory.load8(zero) == '0' && memory.load8(zero + 1u) == 0;
}

// Menus show a weapon's attack multiplied by its class's display multiplier / 100, and print a "0" after element
// values; damage uses the stored values. Writing 100 into every multiplier and ending the format text before that "0"
// shows the stored values. Done on every host poll: the game loads the format text after start-up and again when the
// player changes the language.
// The in-game menu turns it on and off while playing: off puts the game's multipliers back (read when the executable
// is loaded) and the "0" this cut, when the format text it cut is still there.
constexpr std::uint32_t kWeaponClasses = 11;
std::atomic<bool> g_true_weapon_values{false};
std::array<std::uint32_t, kWeaponClasses> g_display_multipliers{}; // the game's own, from the executable
bool g_true_values_shown = false;                                   // the multipliers hold 100 now

void read_display_multipliers([[maybe_unused]] Runtime &rt) {
    if constexpr (kTrueWeaponValuesMapped) {
        for (std::uint32_t i = 0; i < kWeaponClasses; ++i) {
            g_display_multipliers[i] = rt.memory().load32(*region::mh_attack_display_multipliers + i * 4u);
        }
    }
}

// True when the format at `zero` is one this cut short: "%<digit>d" then the end of the text where the "0" was.
bool is_cut_value_format(const psprecomp::GuestMemory &memory, std::uint32_t zero) {
    const std::uint8_t width = memory.load8(zero - 2u);
    return memory.load8(zero - 3u) == '%' && width >= '0' && width <= '9' && memory.load8(zero - 1u) == 'd' &&
           memory.load8(zero) == 0 && memory.load8(zero + 1u) == 0;
}

void show_true_weapon_values([[maybe_unused]] Runtime &rt) {
    if constexpr (kTrueWeaponValuesMapped) {
        const bool on = g_true_weapon_values.load();
        if (!on && !g_true_values_shown) return;
        for (std::uint32_t i = 0; i < kWeaponClasses; ++i) {
            rt.memory().store32(*region::mh_attack_display_multipliers + i * 4u, on ? 100u : g_display_multipliers[i]);
        }
        for (const auto &zero : kElementValueFormatZeros) {
            if (!zero) continue;
            if (on && is_value_format_zero(rt.memory(), *zero)) rt.memory().store8(*zero, std::uint8_t{0});
            if (!on && is_cut_value_format(rt.memory(), *zero)) rt.memory().store8(*zero, std::uint8_t{'0'});
        }
        g_true_values_shown = on;
    }
}

// Scripted input for unattended runs: "12.5:cross,15:start" presses each button for 150 ms at that time;
// "20:sup/3" holds the analog stick up (sup, sdown, sleft, sright) or a button for 3 seconds.
struct ScriptedPress {
    double at_seconds;
    std::uint32_t buttons;
    double duration = 0.15;
    int stick_x = 0, stick_y = 0;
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
        const auto colon = item.find(':');
        if (colon != std::string::npos) {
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
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out;
}

// --skip-intro. The demo_task overlay runs the start-up screens one after another (the memory stick check, the violence
// notice, the company and audio logos, the opening movie, the title screen): each, when it ends, names the next screen
// by a record {0, -1, screen, 0} in the overlay's data. The region map names two of those words: the screen that follows
// the memory stick check, and the title screen as the game's own shortcut to it names it. Copying the second into the
// first sends the boot from the memory stick check straight to the title screen. The title's own wait still plays the
// logos and the movie when left alone, as the original does.
constexpr bool kSkipIntroMapped = region::mh_intro_first_scene.has_value() && region::mh_intro_title_scene.has_value();
bool g_skip_intro = false;

// A next-screen record of `overlay` around the screen word at `address`.
bool scene_record_at(psprecomp::GuestMemory &memory, const mhf::psp::Program &overlay, std::uint32_t address) {
    const std::uint32_t screen = memory.load32(address);
    return memory.load32(address - 8) == 0u && memory.load32(address - 4) == 0xFFFFFFFFu && memory.load32(address + 4) == 0u &&
           screen >= overlay.code_start && screen < overlay.code_end;
}

// The skipped screens are also where the game loads its sounds: the violence notice (Europe and North America) or the
// company logo (Japan) loads the sound effects, one set a frame, and the company logo the sound banks, one a frame, each
// by a step function of demo_sub.ovl that the screen calls every frame until it reports done. Without them the title
// screen and the menus are silent. So while the title screen runs, the host takes the same steps for it, in the same
// order; it is done within about a second. Once per start: later visits to the title (after quitting a game) come by
// the game's own shortcut, with the sounds already in.
constexpr bool kIntroSoundsMapped = kSkipIntroMapped && region::mh_intro_sound_sets.has_value() &&
                                    region::mh_intro_sound_banks.has_value() && region::mh_intro_sub.has_value();
bool g_intro_sounds_done = false;

void on_intro_title_screen([[maybe_unused]] Runtime &rt, [[maybe_unused]] Context &ctx) {
    if constexpr (kIntroSoundsMapped) {
        if (!g_skip_intro || g_intro_sounds_done) return;
        const mhf::psp::Program *sub = rt.active_overlay_at(*region::mh_intro_sound_banks);
        if (sub == nullptr || !std::string_view(sub->name).ends_with("_ovl_demo_sub")) return;
        const std::uint32_t object = rt.memory().load32(*region::mh_intro_sub);
        if (object == 0 || !rt.memory().contains(object)) return;
        constexpr std::uint8_t kSetsLoaded = 0x02, kBanksLoaded = 0x04; // the flags the two steps set when done
        const std::uint8_t flags = rt.memory().load8(object);
        if ((flags & kBanksLoaded) != 0) {
            g_intro_sounds_done = true;
            return;
        }
        Context call = ctx;
        call.gpr[4] = object;
        rt.call(call, (flags & kSetsLoaded) != 0 ? *region::mh_intro_sound_banks : *region::mh_intro_sound_sets);
    }
}

// When demo_task has just been loaded: points the screen after the memory stick check at the title screen. Nothing is
// written unless both words hold such records of that overlay, so a release whose data differs keeps its intro.
void skip_intro(Runtime &rt) {
    if constexpr (kSkipIntroMapped) {
        const std::uint32_t first = *region::mh_intro_first_scene, title = *region::mh_intro_title_scene;
        const mhf::psp::Program *overlay = rt.active_overlay_at(first);
        if (overlay == nullptr || !std::string_view(overlay->name).ends_with("_ovl_demo_task")) return;
        psprecomp::GuestMemory &memory = rt.memory();
        if (!scene_record_at(memory, *overlay, first) || !scene_record_at(memory, *overlay, title)) {
            std::fprintf(stderr, "[mhfu] --skip-intro: the start-up screens are not where the region map says, ignored\n");
            return;
        }
        memory.store32(first, memory.load32(title));
    }
}

// Hook on mh_overlay_prepare(image, size): the overlay image (header included) is already in guest memory and its
// static initializers are about to run, so its recompiled code must become the active one for its region now.
void on_overlay_prepare(Runtime &rt, Context &ctx) {
    const std::uint32_t image = ctx.gpr[4];
    const auto overlay_id = static_cast<std::int32_t>(rt.memory().load32(image + 4));
#if defined(MHF_HAS_FRONTEND)
    g_damage.clear();
#endif
    const bool ok = rt.activate_overlay(overlay_id);
    if (g_log_overlays || !ok) {
        std::fprintf(stderr, "[mhfu] overlay %d %s at %08X\n", overlay_id, ok ? "activated" : "UNKNOWN", image);
    }
    if (ok && g_skip_intro) skip_intro(rt);
}

// --fast-supply-box. Taking an item out of the supply box sets a cooldown in the Player to 30 frames, and the box ignores
// every button until mh_supply_box_update has counted it down to 0. The offset is the same in the three releases.
constexpr std::uint32_t kPlayerSupplyBoxCooldown = 0x55E; // u8, frames
constexpr std::uint8_t kFastSupplyBoxFrames = 2;          // what is left of it: the box takes the next button 2 frames later

// Hook on mh_supply_box_update(?, Player*), before the game counts the cooldown down.
std::atomic<bool> g_fast_supply_box{false}; // the in-game menu turns it on and off while playing

// --hall-change-equipment. The hall's Small Item Box refuses Change Equipment (mh_hall_box_change_equipment_gate), and
// the swap the home chest runs loads the new pieces into model slot 1, then trades them with the player's (slot 0). In
// an online hall slot 1 is another hunter, whose model the swap would overwrite (the game crashed). The region map's
// patches make the swap use slot 4, which the lobby gives no memory: on_lobby_model_memory_set gives it a block of its
// own, the size of slot 0's, each time lobby_task has set the model memory up (village and hall alike).
constexpr const char *kHallEquipmentPatches[] = {
    "mh_hall_box_change_equipment_gate", "mh_equip_swap_unload_slot_a",    "mh_equip_swap_unload_slot_b",
    "mh_equip_swap_model_slot",          "mh_equip_swap_release_weapon_a", "mh_equip_swap_release_weapon_b",
    "mh_equip_swap_weapon_slot",         "mh_equip_swap_copy_source",      "mh_equip_swap_release_slot",
};
constexpr bool kHallEquipmentMapped = region::mh_obj_manager.has_value();
// ObjManager's model memory tables, 6 slots of 8 pieces (index slot * 8 + piece).
constexpr std::uint32_t kObjMapEntries = 0x800A8;         // {u8 load; u32 size}[48], load 1 = fixed memory
constexpr std::uint32_t kObjResourceAddresses = 0x80258;  // u32[48]
constexpr std::uint32_t kObjResourceSizes = 0x80318;      // u32[48]
constexpr std::uint32_t kObjResourceStates = 0x803D8;     // u8[48], 3 = loaded
constexpr std::uint32_t kObjResourceFiles = 0x80408;      // u16[48], FFFF = none
constexpr std::uint32_t kModelPieces = 8;
constexpr std::uint32_t kStagingSlot = 4;                 // the patches' slot: free in the village and the hall
constexpr std::uint32_t kStagingBlockSize = 0x30000;      // slot 0 takes 0x29000 in the hall
std::uint32_t g_staging_block = 0;
// Each player slot also has 0x1A800 bytes of VRAM (ObjManager::getPlayerFixVram: base + slot * 0x1A800), which the lobby
// sets up for slots 0-3 only: the staging slot's would be the hall's other models, whose display lists then break. It
// gets its part in main memory instead, which the GE draws from as well.
constexpr std::uint32_t kPlayerFixVramSize = 0x1A800;
std::uint32_t g_staging_fix_vram = 0;

// The hall's box menu takes its texts from its own list, whose Change Equipment text is drawn greyed; it gets the
// village's, white like the other entries.
void show_hall_change_equipment(psprecomp::GuestMemory &m) {
    if constexpr (region::mh_box_menu_texts_village.has_value() && region::mh_box_menu_texts_hall.has_value()) {
        constexpr std::uint32_t kChangeEquipmentEntry = 3 * 2;
        const std::uint32_t village = *region::mh_box_menu_texts_village + kChangeEquipmentEntry;
        const std::uint32_t hall = *region::mh_box_menu_texts_hall + kChangeEquipmentEntry;
        if (!m.contains(village, 2) || !m.contains(hall, 2)) return;
        const std::uint16_t text = m.load16(village);
        if (m.load16(hall) != text) m.store16(hall, text);
    }
}

void on_lobby_model_memory_set(Runtime &rt, Context &) {
    if constexpr (kHallEquipmentMapped) {
        psprecomp::GuestMemory &m = rt.memory();
        show_hall_change_equipment(m);
        const std::uint32_t objects = m.load32(*region::mh_obj_manager);
        if (objects == 0 || !m.contains(objects + kObjResourceFiles, 2 * 6 * kModelPieces)) return;
        std::uint32_t total = 0;
        for (std::uint32_t piece = 0; piece < kModelPieces; ++piece) {
            if (m.load8(objects + kObjMapEntries + piece * 8) != 1) return; // slot 0 not in fixed memory: not set up yet
            total += (m.load32(objects + kObjMapEntries + piece * 8 + 4) + 63u) & ~63u;
        }
        if (total > kStagingBlockSize) {
            std::fprintf(stderr, "[hall-equipment] slot 0 needs 0x%X bytes, more than the staging block\n", total);
            return;
        }
        if (g_staging_block == 0) return; // reserved at start (reserve_staging_block)
        std::uint32_t at = g_staging_block;
        for (std::uint32_t piece = 0; piece < kModelPieces; ++piece) {
            const std::uint32_t size = m.load32(objects + kObjMapEntries + piece * 8 + 4);
            const std::uint32_t entry = kStagingSlot * kModelPieces + piece;
            m.store8(objects + kObjMapEntries + entry * 8, 1);
            m.store32(objects + kObjMapEntries + entry * 8 + 4, size);
            m.store32(objects + kObjResourceAddresses + entry * 4, at);
            m.store32(objects + kObjResourceSizes + entry * 4, size);
            m.store8(objects + kObjResourceStates + entry, 0);
            m.store16(objects + kObjResourceFiles + entry * 2, 0xFFFF);
            at += (size + 63u) & ~63u;
        }
    }
}

// Before getPlayerFixVram returns v1 + v0 (in the jr's delay slot): a1 is slot * 0x1A800, v1 the lobby's VRAM base + a1.
void on_player_fix_vram_end(Runtime &, Context &ctx) {
    if (g_staging_fix_vram != 0 && ctx.gpr[5] == kStagingSlot * kPlayerFixVramSize) ctx.gpr[3] = g_staging_fix_vram;
}

// The staging slot's memory comes from the user partition, before the game starts and takes what is free: the game's
// file loader leaves a buffer below 0x08800000 empty (the swap then found no weapon and crashed).
void reserve_staging_block(Runtime &rt) {
    const std::uint32_t free_before = rt.user_free();
    if (const auto block = rt.allocate_user_block("hall equipment staging slot", kStagingBlockSize)) g_staging_block = *block;
    std::fprintf(stderr, "[hall-equipment] staging slot memory at 0x%08X (user partition had 0x%X free)\n", g_staging_block,
                 free_before);
    if (const auto block = rt.allocate_user_block("hall equipment staging slot VRAM part", kPlayerFixVramSize)) g_staging_fix_vram = *block;
}

// The others see a hunter's equipment only from the block the game sends when the hunter enters the hall. After a swap
// the game program sends its own message (Runtime::send_adhoc_message): the 6 equipment entries. Each receiving
// program writes them into that hunter's peer entry and, in the lobby, has the game queue the hunter's departure and
// arrival, which load the model again from the entry, as when someone leaves and comes back.
constexpr std::uint32_t kGameSysEquipment = 0x4C0;   // 6 entries of 12 bytes {u8 kind, u8 piece, u16 id, ...}
constexpr std::uint32_t kEquipmentEntries = 6, kEquipmentEntrySize = 12;
constexpr std::uint32_t kPeerCount = 0xEE3, kPeerEntries = 0x57C, kPeerEntrySize = 0xC8, kPeerEquipment = 0x40;
constexpr std::uint32_t kLobbySlotMacs = 0x50;       // lobby object: the MAC of each player slot, 8 bytes apart
constexpr std::uint8_t kMessageEquipment = 'E', kMessageVersion = 1;
constexpr std::size_t kEquipmentMessageSize = 8 + kEquipmentEntries * kEquipmentEntrySize;
// The hunter's name, for the ad hoc server when the player gave no nickname ("" when none is loaded or it is not mapped):
// GameSys + 0x4A0, 8 UTF-16 characters.
std::string hunter_name(Runtime &rt) {
    std::string name;
    if constexpr (static_cast<bool>(region::mh_game_sys_ptr)) {
        auto &m = rt.memory();
        const std::uint32_t at = m.load32(*region::mh_game_sys_ptr) + 0x4A0;
        if (!m.contains(at, 16)) return name;
        for (std::uint32_t i = 0; i < 8; ++i) {
            const std::uint32_t c = m.load16(at + i * 2);
            if (c == 0) break;
            if (c < 0x20 || (c >= 0xD800 && c < 0xE000)) return {}; // not a name
            if (c < 0x80) {
                name.push_back(static_cast<char>(c));
            } else if (c < 0x800) {
                name.push_back(static_cast<char>(0xC0 | (c >> 6)));
                name.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            } else {
                name.push_back(static_cast<char>(0xE0 | (c >> 12)));
                name.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
                name.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
        }
    }
    return name;
}

constexpr bool kHallAppearanceMapped = region::mh_game_sys_ptr && region::mh_peer_table_ptr &&
                                       region::mh_lobby_player_queue_ptr && region::mh_lobby_player_leave &&
                                       region::mh_lobby_player_arrive && region::mh_hall_local_mac;
std::vector<std::array<std::uint8_t, 6>> g_appearance_reloads; // hunters whose entry changed, for the lobby

std::string mac_text(const std::array<std::uint8_t, 6> &mac) {
    char text[18];
    std::snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

// The peer entry of `mac`, or 0.
std::uint32_t find_peer(psprecomp::GuestMemory &m, const std::array<std::uint8_t, 6> &mac) {
    const std::uint32_t table = m.load32(*region::mh_peer_table_ptr);
    if (table == 0 || !m.contains(table, kPeerEntries + 4 * kPeerEntrySize)) return 0;
    const auto count = static_cast<std::int8_t>(m.load8(table + kPeerCount));
    for (int i = 0; i < count && i < 4; ++i) {
        const std::uint32_t entry = table + kPeerEntries + static_cast<std::uint32_t>(i) * kPeerEntrySize;
        bool same = true;
        for (std::uint32_t b = 0; b < 6 && same; ++b) same = m.load8(entry + b) == mac[b];
        if (same) return entry;
    }
    return 0;
}

// Writes 6 equipment entries into a hunter's row of the peer table, matched by piece (byte 1), whatever the order.
bool store_row_equipment(psprecomp::GuestMemory &m, std::uint32_t row, std::span<const std::uint8_t> equipment) {
    bool changed = false;
    for (std::uint32_t i = 0; i < kEquipmentEntries; ++i) {
        const auto in = equipment.subspan(i * kEquipmentEntrySize, kEquipmentEntrySize);
        for (std::uint32_t j = 0; j < kEquipmentEntries; ++j) {
            const std::uint32_t slot = row + kPeerEquipment + j * kEquipmentEntrySize;
            if (m.load8(slot + 1) != in[1]) continue;
            for (std::uint32_t b = 0; b < kEquipmentEntrySize; ++b) {
                if (m.load8(slot + b) != in[b]) { m.store8(slot + b, in[b]); changed = true; }
            }
            break;
        }
    }
    return changed;
}

void send_equipment_message(Runtime &rt) {
    if constexpr (kHallAppearanceMapped) {
        psprecomp::GuestMemory &m = rt.memory();
        const std::uint32_t game = m.load32(*region::mh_game_sys_ptr);
        if (game == 0 || !m.contains(game + kGameSysEquipment, kEquipmentEntries * kEquipmentEntrySize)) return;
        std::vector<std::uint8_t> message(kEquipmentMessageSize, 0);
        std::copy(Runtime::kAdhocMessageMagic.begin(), Runtime::kAdhocMessageMagic.end(), message.begin());
        message[4] = kMessageEquipment;
        message[5] = kMessageVersion;
        for (std::uint32_t i = 0; i < kEquipmentEntries * kEquipmentEntrySize; ++i) message[8 + i] = m.load8(game + kGameSysEquipment + i);
        // A quest takes every hunter's equipment, this one's included, from the peer table, while this hunter's model
        // stays the one the swap loaded. Left as it was on entering the hall, the row gave the new weapon the old one's
        // class: a class with a second model (shield, second blade, quiver) then crashed the quest's first frame.
        std::array<std::uint8_t, 6> self{};
        m.copy_out(*region::mh_hall_local_mac, self);
        if (const std::uint32_t row = find_peer(m, self); row != 0) store_row_equipment(m, row, std::span<const std::uint8_t>(message).subspan(8));
        rt.send_adhoc_message(std::move(message));
        std::fprintf(stderr, "[hall-equipment] equipment sent to the hall (weapon %04X)\n", m.load16(game + kGameSysEquipment + 2));
    }
}

void on_adhoc_message(Runtime &rt, const std::array<std::uint8_t, 6> &source, std::span<const std::uint8_t> message) {
    if constexpr (kHallAppearanceMapped) {
        if (message.size() < kEquipmentMessageSize || message[4] != kMessageEquipment || message[5] != kMessageVersion) return;
        psprecomp::GuestMemory &m = rt.memory();
        const std::uint32_t entry = find_peer(m, source);
        if (entry == 0) {
            std::fprintf(stderr, "[hall-equipment] equipment from %s, not in the hall's peers\n", mac_text(source).c_str());
            return;
        }
        const bool changed = store_row_equipment(m, entry, message.subspan(8));
        std::fprintf(stderr, "[hall-equipment] equipment from %s%s\n", mac_text(source).c_str(), changed ? ", reloading its model" : ", unchanged");
        if (changed && std::find(g_appearance_reloads.begin(), g_appearance_reloads.end(), source) == g_appearance_reloads.end()) {
            g_appearance_reloads.push_back(source);
        }
    }
}

// Each frame in the hall (a0 the lobby object): a hunter whose equipment changed leaves its slot and arrives again.
void on_lobby_peers_update(Runtime &rt, Context &ctx) {
    if constexpr (kHallAppearanceMapped) {
        if (g_appearance_reloads.empty()) return;
        psprecomp::GuestMemory &m = rt.memory();
        const std::uint32_t lobby = ctx.gpr[4];
        const std::uint32_t queue = m.load32(*region::mh_lobby_player_queue_ptr);
        if (queue == 0 || !m.contains(lobby + kLobbySlotMacs, 4 * 8)) return;
        for (auto it = g_appearance_reloads.begin(); it != g_appearance_reloads.end();) {
            const std::uint32_t entry = find_peer(m, *it);
            int slot = 0;
            for (int k = 1; k < 4 && slot == 0 && entry != 0; ++k) {
                bool same = true;
                for (std::uint32_t b = 0; b < 6 && same; ++b) same = m.load8(lobby + kLobbySlotMacs + k * 8 + b) == (*it)[b];
                if (same) slot = k;
            }
            if (slot == 0) {
                std::fprintf(stderr, "[hall-equipment] %s has no player slot, no reload\n", mac_text(*it).c_str());
                it = g_appearance_reloads.erase(it);
                continue;
            }
            Context call = ctx;
            call.gpr[4] = queue;
            call.gpr[5] = static_cast<std::uint32_t>(slot);
            rt.call(call, *region::mh_lobby_player_leave);
            call = ctx;
            call.gpr[4] = queue;
            call.gpr[5] = static_cast<std::uint32_t>(slot);
            call.gpr[6] = entry + 0x20;
            rt.call(call, *region::mh_lobby_player_arrive);
            std::fprintf(stderr, "[hall-equipment] %s: slot %d leaves and arrives again\n", mac_text(*it).c_str(), slot);
            it = g_appearance_reloads.erase(it);
        }
    }
}

// The copy's mode (a3) is set in the call's delay slot from its source slot (a2), which mh_equip_swap_copy_source made
// 4: mode 1 is the home swap's, which trades only the pieces both slots hold.
void on_model_slots_copy(Runtime &rt, Context &ctx) {
    if (ctx.gpr[6] != kStagingSlot || ctx.gpr[7] != kStagingSlot) return;
    ctx.gpr[7] = 1;
    send_equipment_message(rt);
    if (std::getenv("MHF_HALL_EQUIPMENT_DEBUG") == nullptr) return;
    psprecomp::GuestMemory &m = rt.memory();
    const std::uint32_t objects = ctx.gpr[4];
    for (std::uint32_t piece = 0; piece < kModelPieces; ++piece) {
        const std::uint32_t entry = kStagingSlot * kModelPieces + piece;
        const std::uint32_t address = m.load32(objects + kObjResourceAddresses + entry * 4);
        std::fprintf(stderr, "[hall-equipment] copy: slot 4 piece %u file %04X state %u at 0x%08X first word %08X\n", piece,
                     m.load16(objects + kObjResourceFiles + entry * 2), m.load8(objects + kObjResourceStates + entry), address,
                     m.contains(address, 4) ? m.load32(address) : 0u);
    }
}

// --hall-felyne-meal. Seated at a hall table (the seat's idle step), Triangle, which the seat leaves unused, opens the
// Felyne Kitchen's own meal menu: the same meals for the chefs hired, the same price, paid in the menu. Ordering runs
// what the kitchen runs around its eating scene (the rolls, which meal the two ingredients make, the effects and skills
// with their messages in the log, the eaten flag), without the scene, its music or its camera. game_sub.ovl, which holds the
// kitchen, is loaded in the hall.
constexpr bool kHallMealMapped = region::mh_kitchen_ptr && region::mh_meal_menu_open && region::mh_meal_menu_update &&
                                 region::mh_meal_mode_set && region::mh_meal_clear && region::mh_meal_ordered &&
                                 region::mh_meal_roll && region::mh_meal_roll_skills && region::mh_meal_start_skills &&
                                 region::mh_meal_combine && region::mh_meal_apply && region::mh_meal_clear_skills &&
                                 region::mh_meal_set_eaten && region::mh_meal_eaten && region::mh_kitchen_chef_count;
constexpr std::uint32_t kPadTriangle = 0x1000;
struct HallMeal {
    std::uint32_t player = 0;  // the seated local hunter while the menu is open, else 0
    bool closed = false;       // the menu closed this frame: its last press is not the seat's
};
HallMeal g_hall_meal;

std::uint32_t meal_call(Runtime &rt, const Context &ctx, std::uint32_t function, std::uint32_t a0 = 0, std::uint32_t a1 = 0) {
    Context call = ctx;
    call.gpr[4] = a0;
    call.gpr[5] = a1;
    rt.call(call, function);
    return call.gpr[2];
}

// The action guide: seated, it shows "Square: Stand Up"; a second line below it, drawn the way the guide draws its
// second lines (the hall's door), shows "Triangle: Order Food" while the hunter can still eat.
constexpr bool kHallMealGuideMapped = region::mh_text_manager_ptr && region::mh_text_get && region::mh_guide_colon_text &&
                                      region::mh_guide_order_food_text && region::mh_font_ptr && region::mh_font_print_at && region::mh_font_text_width &&
                                      region::mh_guide_format && region::mh_guide_box && region::mh_guide_button;
constexpr std::uint32_t kGuideTriangleSprite = 0x34; // the hall door's Select Destination (Square 0x35, Circle 0x32)
constexpr std::uint32_t kGuideFrameColour = 0x801D3905;
constexpr std::uint32_t kGuideCockpitAlpha = 0x535;  // s8 in the cockpit
bool g_hall_meal_guide = false; // this frame's guide is the seat's Stand Up

void on_hall_guide_stand_up(Runtime &rt, Context &ctx) {
    if constexpr (kHallMealMapped && kHallMealGuideMapped) {
        constexpr std::uint32_t kPlayerSeatStep = 0x1D5; // 2: seated, idle
        g_hall_meal_guide = g_hall_meal.player == 0 && rt.memory().load8(ctx.gpr[19] + kPlayerSeatStep) == 2 &&
                            meal_call(rt, ctx, *region::mh_meal_eaten) == 0 &&
                            static_cast<std::int32_t>(meal_call(rt, ctx, *region::mh_kitchen_chef_count)) > 0;
    }
}

void on_hall_guide_done(Runtime &rt, Context &ctx) {
    if constexpr (kHallMealMapped && kHallMealGuideMapped) {
        if (!g_hall_meal_guide) return;
        g_hall_meal_guide = false;
        psprecomp::GuestMemory &m = rt.memory();
        const std::uint32_t texts = m.load32(*region::mh_text_manager_ptr);
        const std::uint32_t font = m.load32(*region::mh_font_ptr);
        const std::uint32_t cockpit = ctx.gpr[20];
        if (texts == 0 || font == 0 || cockpit == 0) return;
        const std::uint32_t colon = meal_call(rt, ctx, *region::mh_text_get, texts, m.load16(*region::mh_guide_colon_text));
        const std::uint32_t order = meal_call(rt, ctx, *region::mh_text_get, texts, m.load16(*region::mh_guide_order_food_text));
        constexpr std::uint32_t kLineY = 0x20; // the first line's frame is at 0x10, 16 high
        Context call = ctx;
        call.gpr[4] = font;
        call.gpr[5] = 0x24;
        call.gpr[6] = kLineY + 2;
        call.gpr[7] = *region::mh_guide_format;
        call.gpr[8] = colon;
        call.gpr[9] = order;
        rt.call(call, *region::mh_font_print_at);
        call = ctx;
        call.gpr[4] = cockpit;
        call.gpr[5] = 0;
        call.gpr[6] = kLineY;
        const auto text_width = static_cast<std::int32_t>(meal_call(rt, ctx, *region::mh_font_text_width, font, order));
        const std::int32_t width = std::max(static_cast<std::int32_t>(static_cast<std::int16_t>(ctx.gpr[18])), (text_width + 4) * 7 + 0x24);
        call.gpr[7] = static_cast<std::uint32_t>(width);
        call.gpr[8] = 0x10;
        call.gpr[9] = kGuideFrameColour;
        call.gpr[10] = 0;
        rt.call(call, *region::mh_guide_box);
        call = ctx;
        call.gpr[4] = cockpit;
        call.gpr[5] = 0x10;
        call.gpr[6] = kLineY;
        call.gpr[7] = kGuideTriangleSprite;
        call.gpr[8] = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(m.load8(cockpit + kGuideCockpitAlpha))));
        call.gpr[9] = 0x14;
        rt.call(call, *region::mh_guide_button);
    }
}

// Each frame a hunter sits at a table, before the seat reads the buttons: the open menu runs here.
void on_hall_seat_update(Runtime &rt, Context &ctx) {
    if constexpr (kHallMealMapped) {
        if (g_hall_meal.player == 0) return;
        if (ctx.gpr[17] != g_hall_meal.player) return; // another hunter's seat
        const std::uint32_t kitchen = rt.memory().load32(*region::mh_kitchen_ptr);
        if (kitchen == 0) {
            g_hall_meal = {};
            return;
        }
        const auto result = static_cast<std::int32_t>(meal_call(rt, ctx, *region::mh_meal_menu_update, kitchen));
        if (result == 0) return;
        if (result == 1) { // paid: what the kitchen runs around its eating scene
            meal_call(rt, ctx, *region::mh_meal_roll, kitchen);
            meal_call(rt, ctx, *region::mh_meal_ordered, kitchen);
            meal_call(rt, ctx, *region::mh_meal_roll_skills, kitchen);
            meal_call(rt, ctx, *region::mh_meal_start_skills, kitchen);
            meal_call(rt, ctx, *region::mh_meal_combine, kitchen);
            meal_call(rt, ctx, *region::mh_meal_apply, kitchen);
            meal_call(rt, ctx, *region::mh_meal_clear_skills, kitchen);
            meal_call(rt, ctx, *region::mh_meal_set_eaten);
            std::fprintf(stderr, "[hall-meal] ordered\n");
        }
        g_hall_meal = {};
        g_hall_meal.closed = true;
    }
}

// The local hunter seated, a0 its pressed buttons: Triangle opens the menu; while it is open the seat sees none.
void on_hall_seat_buttons(Runtime &rt, Context &ctx) {
    if constexpr (kHallMealMapped) {
        if (g_hall_meal.player != 0 || g_hall_meal.closed) {
            g_hall_meal.closed = false;
            ctx.gpr[4] = 0;
            return;
        }
        if ((ctx.gpr[4] & kPadTriangle) == 0) return;
        const std::uint32_t kitchen = rt.memory().load32(*region::mh_kitchen_ptr);
        if (kitchen == 0) return;
        if (meal_call(rt, ctx, *region::mh_meal_eaten) != 0) {
            std::fprintf(stderr, "[hall-meal] already eaten since the last quest\n");
            return;
        }
        if (static_cast<std::int32_t>(meal_call(rt, ctx, *region::mh_kitchen_chef_count)) <= 0) {
            std::fprintf(stderr, "[hall-meal] no chef hired\n");
            return;
        }
        meal_call(rt, ctx, *region::mh_meal_mode_set, kitchen, 1);
        meal_call(rt, ctx, *region::mh_meal_clear, kitchen);
        meal_call(rt, ctx, *region::mh_meal_menu_open, kitchen);
        g_hall_meal.player = ctx.gpr[17];
        ctx.gpr[4] = 0;
        std::fprintf(stderr, "[hall-meal] menu open\n");
    }
}
std::atomic<bool> g_sharpness_gauge{false}; // --sharpness-gauge; the in-game menu turns it on and off while playing

bool village_overlay_at(const Runtime &rt, std::uint32_t address);
bool quest_overlay_at(const Runtime &rt, std::uint32_t address);
bool training_overlay_at(const Runtime &rt, std::uint32_t address);

// The game's wait for its draw-done flag (region map mh_draw_wait): it reads the flag in a loop until an interrupt (a
// finished display list) sets it, which kept a core busy for as long as the drawing took and slowed busy scenes on
// machines with few cores, the projected shadows most. Hooked at its start: the host sleeps until an interrupt may be
// due, services it (the guest thread it wakes may set the flag) and looks again; the game's own loop then finds the
// flag set and returns.
constexpr bool kDrawWaitMapped = region::mh_draw_done.has_value();
void on_draw_wait([[maybe_unused]] Runtime &rt, Context &) {
    if constexpr (kDrawWaitMapped) {
        while (rt.memory().load8(*region::mh_draw_done) == 0) {
            mhf::psp::abi::wait_for_interrupt();
            mhf::psp::abi::service_interrupts(rt);
        }
    }
}

// --fast-transitions. Going from one place to another (village, house, farm, kitchen, offline hall, Training School), or
// between a solo quest's zones, takes the game tens of frames on a black or "Now Loading" screen, one step of the loading a frame, at 30 frames a second; the files themselves
// are read at once. While such a screen hides everything, the frames follow each other without waiting: their number, so
// everything the game counts in frames, stays the same. The sound threads keep their own clock.
// The game's vblank handler starts a frame on every second vblank, and only when the main thread asked for one (the
// frame flag is 0). When every thread waits and it has, the handler is run at once as that second vblank.
std::atomic<bool> g_fast_transitions{false}; // the in-game menu turns it on and off while playing
constexpr bool kFastTransitionsMapped = region::mh_frame_started && region::mh_frame_vblanks && region::mh_fade_task &&
                                        region::mh_file_system &&
                                        region::mh_loading_screen_on && region::mh_task_overlay_code;
constexpr std::uint32_t kFadeState = 0x1C;         // FadeTask: u32, 3 = the screen is held covered
constexpr std::uint32_t kFadeHeld = 3;
constexpr std::uint32_t kFadeColour = 0x2C;        // FadeTask: u8 r, g, b, alpha
constexpr std::uint32_t kLoadingScreenOn = region::mh_loading_screen_on.value_or(0); // FileSys: u8, the "Now Loading" screen is drawn
constexpr unsigned kFastTransitionFrames = 150;    // at most for one screen (5 s of the game's time): never run away
// Some loadings (the kitchen, the farm, the hall) first wait for the music to stop, about half a second on the sound
// threads' own clock. Frames that follow each other at once used up the whole allowance there, and the loading itself
// then went at 30 a second: in the village the frames keep a few milliseconds apart, with room for that wait.
constexpr unsigned kFastVillageFrames = 600;
constexpr unsigned kFastVillageAtOnce = 40; // the house's doors take 34: they never wait for the music
constexpr std::uint64_t kFastVillageFrameUs = 3000;

// The screen shows nothing of the game: black, or "Now Loading".
bool transition_screen(const psprecomp::GuestMemory &memory) {
    if constexpr (kFastTransitionsMapped) {
        const std::uint32_t files = memory.load32(*region::mh_file_system);
        if (files != 0 && memory.contains(files + kLoadingScreenOn) && memory.load8(files + kLoadingScreenOn) != 0) return true;
        const std::uint32_t fade = memory.load32(*region::mh_fade_task);
        return fade != 0 && memory.contains(fade + kFadeColour + 3) && memory.load32(fade + kFadeState) == kFadeHeld &&
               memory.load32(fade + kFadeColour) == 0xFF000000u;
    }
    return false;
}

// The fades to black (FadeTask state 2) and back (1) take 16 frames each, all of the wait of "Select destination" in the
// village. The hunter already answers the stick behind them, so the game must keep its speed: the fade's own step count
// moves on instead, and it ends in a quarter of the frames. The last step is left to the game, which ends the fade.
constexpr std::uint32_t kFadeFrames = 0x24; // FadeTask: u16, how many frames the fade takes
constexpr std::uint32_t kFadeStep = 0x26;   // FadeTask: u16, the frames done
constexpr std::uint16_t kFadeStepsSkipped = 3;
void shorten_black_fade(psprecomp::GuestMemory &memory) {
    if constexpr (kFastTransitionsMapped) {
        static std::uint32_t seen_state = 0;
        static std::uint16_t seen_step = 0;
        const std::uint32_t fade = memory.load32(*region::mh_fade_task);
        if (fade == 0 || !memory.contains(fade + kFadeColour + 3)) return;
        const std::uint32_t state = memory.load32(fade + kFadeState);
        if ((state != 1 && state != 2) || (memory.load32(fade + kFadeColour) & 0x00FFFFFFu) != 0) {
            seen_state = 0;
            return;
        }
        const std::uint16_t frames = memory.load16(fade + kFadeFrames), step = memory.load16(fade + kFadeStep);
        if (state == seen_state && step == seen_step) return; // the same frame: the scheduler polls many times in one
        seen_state = state;
        seen_step = step;
        if (frames < 2 || step == 0 || step + 1 >= frames) return;
        seen_step = static_cast<std::uint16_t>(std::min<unsigned>(step + kFadeStepsSkipped, frames - 1u));
        memory.store16(fade + kFadeStep, seen_step);
    }
}

// How long each covered screen lasted, in real time, for game.log: "[transition] quest 0.42 s, 38 frames hurried".
void log_transition(Runtime &rt, bool covered, const char *place, bool online, unsigned hurried) {
    using Clock = std::chrono::steady_clock;
    static std::optional<Clock::time_point> since;
    static const char *where = "";
    static bool with_others = false;
    static unsigned hurried_frames = 0;
    if (covered) {
        if (!since) {
            since = Clock::now();
            hurried_frames = 0;
        }
        where = place;
        with_others = online;
        hurried_frames = std::max(hurried_frames, hurried);
    } else if (since) {
        const double seconds = std::chrono::duration<double>(Clock::now() - *since).count();
        since.reset();
        std::fprintf(stderr, "[transition] t=%.2f s, %s%s: covered %.2f s, %u frames hurried (option %s)\n",
                     static_cast<double>(rt.now_us()) / 1e6, where, with_others ? " online" : "", seconds, hurried_frames,
                     g_fast_transitions.load() ? "on" : "off");
    }
}

// The scheduler's idle poll: every thread waits.
bool hurry_transition([[maybe_unused]] Runtime &rt) {
    if constexpr (kFastTransitionsMapped) {
        static unsigned frames = 0;
        psprecomp::GuestMemory &memory = rt.memory();
        if (static const bool trace = std::getenv("MHF_TRANSITION_TRACE") != nullptr; trace) { // research: the fade's state
            static std::array<std::uint32_t, 8> last{};
            const std::uint32_t fade = memory.load32(*region::mh_fade_task), files = memory.load32(*region::mh_file_system);
            std::array<std::uint32_t, 8> now{};
            if (fade != 0 && memory.contains(fade + 0x40)) for (std::uint32_t i = 0; i < 6; ++i) now[i] = memory.load32(fade + 0x18 + 4 * i);
            if (files != 0 && memory.contains(files + kLoadingScreenOn)) now[6] = memory.load8(files + kLoadingScreenOn);
            if (now != last) {
                last = now;
                std::fprintf(stderr, "[fade] t=%.3f +18 %08X %08X %08X %08X %08X %08X loading %u\n",
                             static_cast<double>(rt.now_us()) / 1e6, now[0], now[1], now[2], now[3], now[4], now[5], now[6]);
            }
        }
        const bool covered = transition_screen(memory);
        const bool village = village_overlay_at(rt, *region::mh_task_overlay_code) ||
                             training_overlay_at(rt, *region::mh_task_overlay_code);
        if (!covered) {
            if (village && g_fast_transitions.load() && !rt.adhoc_in_hall()) shorten_black_fade(memory);
            log_transition(rt, false, "", false, 0);
            frames = 0;
            return false;
        }
        const bool quest = !village && quest_overlay_at(rt, *region::mh_task_overlay_code);
        const bool online = rt.adhoc_in_hall();
        log_transition(rt, true, village ? "village" : quest ? "quest" : "other", online, frames);
        if (!g_fast_transitions.load()) return false;
        // Other players see this one's frames: never with them.
        if ((!village && !quest) || online) {
            frames = 0;
            return false;
        }
        if (frames >= (quest ? kFastTransitionFrames : kFastVillageFrames)) return false;
        // Each frame also waits for a vblank of its own, after its drawing.
        if (memory.load8(*region::mh_frame_started) != 0) return rt.wake_vblank_waiters();
        static std::uint64_t last_frame = 0;
        const std::uint64_t now = rt.now_us();
        if (!quest && frames >= kFastVillageAtOnce && now - last_frame < kFastVillageFrameUs) return false;
        last_frame = now;
        ++frames;
        memory.store32(*region::mh_frame_vblanks, 1);
        rt.run_vblank_handlers();
        return memory.load8(*region::mh_frame_started) != 0;
    }
    return false;
}

void on_supply_box_update(Runtime &rt, Context &ctx) {
    if (!g_fast_supply_box.load()) return;
    const std::uint32_t cooldown = ctx.gpr[5] + kPlayerSupplyBoxCooldown;
    if (rt.memory().contains(cooldown) && rt.memory().load8(cooldown) > kFastSupplyBoxFrames) {
        rt.memory().store8(cooldown, kFastSupplyBoxFrames);
    }
}

// --smithy-browse. The smithy's lists ignore the d-pad while the R panel (the materials) or the Info panel is open; the
// region map's [patches] take those tests away, so the cursor moves under the panel. The R panel reads the item under
// the cursor every frame, but the Info panel is built once, when the player opens it: after a move it is built again.
constexpr const char *kSmithyBrowsePatches[] = {
    "mh_smithy_create_requires_blocks_up_down",  "mh_smithy_create_requires_blocks_paging",
    "mh_smithy_create_info_blocks_up_down",      "mh_smithy_improve_requires_blocks_up_down",
    "mh_smithy_improve_info_blocks_up_down",     "mh_smithy_decoration_requires_blocks_up_down",
    "mh_smithy_decoration_requires_blocks_paging",
};
constexpr bool kSmithyBrowseMapped = region::mh_smithy_create_info_setup && region::mh_smithy_improve_info_setup;
constexpr std::uint32_t kSmithyListInfoLevel = 0x22; // u8 in the list: 0 the list alone, 1 Info, 2 its skill page
constexpr std::uint32_t kSmithyListCursor = 0x3C;    // s16 in the list: the highlighted row
constexpr std::uint32_t kSmithyListInfoPage = 0x36;  // s16 in the list: the Info page shown (left/right)
constexpr std::uint32_t kSmithyListInfoPages = 0x38; // u8 in the list: how many pages Info has, set when it is built

struct SmithyInfoState {
    std::uint32_t list = 0;
    std::int16_t cursor = 0;
};
SmithyInfoState g_smithy_create_info, g_smithy_improve_info;

// The hooked smithy functions start functions in other overlays too: only the village overlay's are the smithy's.
bool village_overlay_at(const Runtime &rt, std::uint32_t address) {
    const mhf::psp::Program *overlay = rt.active_overlay_at(address);
    return overlay != nullptr && std::string_view(overlay->name).ends_with("_ovl_lobby_task");
}

// The same for a quest's overlay, which takes the village's place in memory.
bool quest_overlay_at(const Runtime &rt, std::uint32_t address) {
    const mhf::psp::Program *overlay = rt.active_overlay_at(address);
    return overlay != nullptr && std::string_view(overlay->name).ends_with("_ovl_game_task");
}

// The same for the Training School's menu.
bool training_overlay_at(const Runtime &rt, std::uint32_t address) {
    const mhf::psp::Program *overlay = rt.active_overlay_at(address);
    return overlay != nullptr && std::string_view(overlay->name).ends_with("_ovl_arcade_task");
}

// When Info is open and the cursor has moved since the panel was built, build it again with the game's own function
// `setup`, on the page the player was reading (the game builds it on the first page).
void refresh_smithy_info(Runtime &rt, Context &ctx, std::uint32_t list, std::uint32_t setup, SmithyInfoState &seen) {
    psprecomp::GuestMemory &memory = rt.memory();
    const auto cursor = static_cast<std::int16_t>(memory.load16(list + kSmithyListCursor));
    if (memory.load8(list + kSmithyListInfoLevel) == 0 || list != seen.list) {
        seen = {list, cursor};
        return;
    }
    if (cursor == seen.cursor) return;
    seen.cursor = cursor;
    const std::uint16_t page = memory.load16(list + kSmithyListInfoPage);
    Context call = ctx;
    rt.call(call, setup);
    if (page < memory.load8(list + kSmithyListInfoPages)) memory.store16(list + kSmithyListInfoPage, page);
}

// --smithy-layout (needs --smithy-browse). While Info is open: Info in the left column, where the weapon model, its box,
// the question box and the help bar were (all moved off screen; the model is drawn into an empty rectangle); the list
// stays visible on the right (a patch), with the materials panel under it without its item header (both panels are
// drawn: on_smithy_panel_draw); left/right pages the list (a patch) and the left stick turns Info's pages. Everything
// is the game's own tables, changed when Info opens and put back when it closes.
constexpr const char *kSmithyLayoutPatches[] = {"mh_smithy_list_hidden_with_info",
                                                "mh_smithy_create_info_takes_left_right"};
constexpr bool kSmithyLayoutMapped = kSmithyBrowseMapped && region::mh_smithy_panel_layout &&
                                     region::mh_smithy_side_layout && region::mh_smithy_question_box &&
                                     region::mh_smithy_skill_info_hint && region::mh_smithy_model_scissor &&
                                     region::mh_smithy_panel_draw_entry && region::mh_pad_input;
constexpr std::uint32_t kSmithyListFlags = 0x4C;        // u32 in the list: 0x20 while the materials panel is open
constexpr std::uint32_t kSmithyMaterialsOpen = 0x20u;
bool g_smithy_layout = false;

struct SmithyLayoutWrite {
    std::uint32_t address;
    std::uint16_t value;
};

std::vector<SmithyLayoutWrite> smithy_layout_writes() {
    if constexpr (!kSmithyLayoutMapped) {
        return {};
    } else {
        constexpr std::uint16_t kOffScreen = 600; // x past the 480-pixel screen
        const std::uint32_t panel = *region::mh_smithy_panel_layout, side = *region::mh_smithy_side_layout;
        const std::uint32_t question = *region::mh_smithy_question_box, hint = *region::mh_smithy_skill_info_hint;
        const std::uint32_t model = *region::mh_smithy_model_scissor;
        const auto pair = [](std::uint32_t table, std::uint32_t entry) { return table + entry * 4u; };
        return {
            {pair(panel, 10), 0},              // Info: the left column
            {pair(panel, 11) + 2, 180},        // materials: under the list's last row...
            {pair(panel, 12) + 2, 76},         // ...down to the list's bottom frame
            {pair(panel, 13), kOffScreen},     // materials: no item icon...
            {pair(panel, 14), kOffScreen},     // ...nor name
            {pair(panel, 15) + 2, 6},          // the first material row at the top
            {pair(panel, 17), 0},              // the list is not darkened under the materials
            {pair(panel, 17) + 2, 0},
            {pair(side, 0), kOffScreen},       // the weapon model's box
            {pair(side, 2), kOffScreen},       // the text in it (the Japanese release shows the model on SELECT)
            {pair(side, 3), kOffScreen},       // the help bar (zoom, turn the model)
            {question, kOffScreen},            // the question box...
            {question + 0xCu, kOffScreen},     // ...and its text
            {hint, 460},                       // the Skill Info hint ends under the list's right edge
            {hint + 2, 257},
            {model, 1},                        // the weapon model is drawn into an empty rectangle
            {model + 2, 1},
            {model + 4, 0},
            {model + 6, 0},
        };
    }
}

struct SmithyLayoutState {
    bool applied = false;
    std::vector<std::uint16_t> saved;
    bool stick_armed = true;
};
SmithyLayoutState g_smithy_layout_state;

void update_smithy_layout(Runtime &rt, bool info_open) {
    static const std::vector<SmithyLayoutWrite> writes = smithy_layout_writes();
    psprecomp::GuestMemory &memory = rt.memory();
    SmithyLayoutState &state = g_smithy_layout_state;
    if (info_open && !state.applied) {
        state.saved.clear();
        for (const auto &w : writes) {
            if (!memory.contains(w.address, 2)) return;
            state.saved.push_back(memory.load16(w.address));
        }
        for (const auto &w : writes) memory.store16(w.address, w.value);
        state.applied = true;
    } else if (!info_open && state.applied) {
        // Put the game's values back, unless the overlay was loaded again meanwhile (then they are fresh already).
        const bool ours = std::ranges::all_of(writes, [&](const SmithyLayoutWrite &w) {
            return memory.load16(w.address) == w.value;
        });
        if (ours) {
            for (std::size_t i = 0; i < writes.size(); ++i) memory.store16(writes[i].address, state.saved[i]);
        }
        state.applied = false;
    }
}

// The left stick turns Info's pages, one per push (the d-pad's left/right pages the list).
void page_smithy_info_with_stick(Runtime &rt, std::uint32_t list) {
    const int x = static_cast<int>(mhf::psp::controller_state(rt).lx) - 128;
    SmithyLayoutState &state = g_smithy_layout_state;
    if (std::abs(x) < 40) {
        state.stick_armed = true;
        return;
    }
    if (!state.stick_armed || std::abs(x) < 80) return;
    state.stick_armed = false;
    psprecomp::GuestMemory &memory = rt.memory();
    const unsigned pages = memory.load8(list + kSmithyListInfoPages);
    if (pages < 2) return;
    const unsigned page = memory.load16(list + kSmithyListInfoPage) % pages;
    memory.store16(list + kSmithyListInfoPage, static_cast<std::uint16_t>(x > 0 ? (page + 1) % pages : (page + pages - 1) % pages));
}

// On entry to a smithy list's per-frame function (List* in a0).
void on_smithy_list_update(Runtime &rt, Context &ctx, std::uint32_t setup, SmithyInfoState &seen) {
    if (!village_overlay_at(rt, setup)) return;
    const std::uint32_t list = ctx.gpr[4];
    if (!rt.memory().contains(list, kSmithyListFlags + 4)) return;
    refresh_smithy_info(rt, ctx, list, setup, seen);
    if (!g_smithy_layout) return;
    // Info only: its skill page (X again) keeps the game's own layout.
    const bool info_open = rt.memory().load8(list + kSmithyListInfoLevel) == 1;
    update_smithy_layout(rt, info_open);
    if (info_open) page_smithy_info_with_stick(rt, list);
}

void on_smithy_create_list_update(Runtime &rt, Context &ctx) {
    if constexpr (kSmithyBrowseMapped) on_smithy_list_update(rt, ctx, *region::mh_smithy_create_info_setup, g_smithy_create_info);
}

void on_smithy_improve_list_update(Runtime &rt, Context &ctx) {
    if constexpr (kSmithyBrowseMapped) on_smithy_list_update(rt, ctx, *region::mh_smithy_improve_info_setup, g_smithy_improve_info);
}

// Hook on mh_smithy_model_update(Model*): the left stick turns Info's pages while the layout is on, so the hidden weapon
// model must not turn with it (it would come back turned): the stick reads as centred for the model.
void on_smithy_model_update(Runtime &rt, Context &) {
    if constexpr (kSmithyLayoutMapped) {
        if (!g_smithy_layout_state.applied || !village_overlay_at(rt, *region::mh_smithy_panel_layout)) return;
        psprecomp::GuestMemory &memory = rt.memory();
        const std::uint32_t pad = memory.load32(*region::mh_pad_input);
        if (!memory.contains(pad, 5)) return;
        memory.store8(pad + 2, std::uint8_t{0});
        memory.store8(pad + 4, std::uint8_t{0});
    } else {
        (void)rt;
    }
}

// Hook on mh_smithy_panel_draw(List*): the game draws the materials panel or Info, never both. With the layout on and
// Info open, draw the materials first (the same function with the materials flag set for the call), then let it draw
// Info as usual.
void on_smithy_panel_draw(Runtime &rt, Context &ctx) {
    static bool drawing_materials = false;
    if constexpr (kSmithyLayoutMapped) {
        if (drawing_materials || !g_smithy_layout_state.applied) return;
        if (!village_overlay_at(rt, *region::mh_smithy_panel_layout)) return;
        const std::uint32_t list = ctx.gpr[4];
        psprecomp::GuestMemory &memory = rt.memory();
        if (!memory.contains(list, kSmithyListFlags + 4) || memory.load8(list + kSmithyListInfoLevel) != 1) return;
        const std::uint32_t flags = memory.load32(list + kSmithyListFlags);
        if ((flags & kSmithyMaterialsOpen) != 0) return;
        memory.store32(list + kSmithyListFlags, flags | kSmithyMaterialsOpen);
        drawing_materials = true;
        Context call = ctx;
        rt.call(call, *region::mh_smithy_panel_draw_entry);
        drawing_materials = false;
        memory.store32(list + kSmithyListFlags, flags);
    } else {
        (void)rt;
        (void)ctx;
    }
}

// --analog-camera. The game turns its camera with the d-pad by a fixed amount per frame and tilts it in five steps (a
// level 0-4 that picks one of five presets: where the eye sits and what it looks at). The region map's call patches
// run inside that d-pad code, so the right stick turns and tilts the camera by how far it is pushed exactly where the
// d-pad works. The offsets are the camera's (s4) and its tilt state's (s0) in that code. With --mouse-camera the mouse
// turns and tilts it the same way, its motion in a frame standing for a push (kMousePixelsPerPush).
constexpr int kRegV1 = 3, kRegA0 = 4, kRegA1 = 5, kRegS0 = 16, kRegS4 = 20;
constexpr std::uint32_t kCameraFov = 0x64;          // f32 in the camera: the field of view, set from the tilt level
constexpr std::uint32_t kCameraPresetTable = 0x6C;  // u32 in the camera: the presets (the area's own, or the default)
constexpr std::uint32_t kCameraPreset = 0x70;       // u32 in the camera: the preset the camera moves to
constexpr std::uint32_t kCameraButtons = 0x84;      // u16 in the camera: the buttons held, copied from the pad each frame
constexpr std::uint32_t kTiltLevel = 0x14;          // u8 in the tilt state: 0 (from above) to 4 (from below)
constexpr std::uint32_t kGameSysCameraSetting = 0x6ADE1; // u8 in GameSys: the camera setting, not 0 reverses the tilt
constexpr std::uint32_t kPresetSize = 0x20;         // 8 floats: the eye's offset (y, back) and the target's (y)
constexpr std::size_t kEyeY = 1, kEyeBack = 2, kTargetY = 5; // floats of a preset
constexpr float kFovLevel0 = std::bit_cast<float>(0x3F75BE0Bu); // the field of view the game sets at level 0 (55 degrees)
constexpr float kFovOther = std::bit_cast<float>(0x3F5F66F3u);  // and at levels 1-4 (50 degrees)
constexpr int kTiltLevels = 5;
// The stick tilts along a curve through the views of levels 0, 2, 3 and 4. Level 1 is a close-up: tilting through it
// would zoom in and out again, so the curve leaves it out (the d-pad still steps to it). Above the default view (level
// 2) the camera keeps that view's distance and field of view, so it only turns to look down: level 0's angle at the top.
constexpr std::array<int, 4> kTiltCurveLevels{0, 2, 3, 4};
constexpr float kStickDeadZone = 0.15f;
constexpr float kTiltPerFrame = 0.0384f; // radians at a full push (2.2 degrees): the whole range (about 62) in 28 frames
// The mouse's motion in one frame that counts as a full push of the stick, at 100% (pointer units), and the most a frame
// may count for (a fling past it turns no faster).
constexpr float kMousePixelsPerPush = 24.0f;
constexpr float kMouseMostPush = 8.0f;

// How far a stick axis is pushed past the dead zone, 0 to 1.
float stick_push(float axis) {
    const float push = (std::abs(axis) - kStickDeadZone) / (1.0f - kStickDeadZone);
    return std::clamp(push, 0.0f, 1.0f);
}

// The preset a tilt level picks: level 0 the table's sixth entry, levels 1-4 its second to fifth.
std::uint32_t tilt_preset(std::uint32_t table, int level) {
    return level == 0 ? table + 5u * kPresetSize : table + static_cast<std::uint32_t>(level) * kPresetSize;
}

// The eye's offset from what it looks at, and the angle it looks down at (negative: up).
struct CameraView {
    std::array<float, kPresetSize / 4> preset{};
    float fov{};
    [[nodiscard]] float rise() const { return preset[kEyeY] - preset[kTargetY]; }
    [[nodiscard]] float pitch() const { return std::atan2(rise(), preset[kEyeBack]); }
};

std::atomic<bool> g_analog_camera{false}; // --analog-camera, or the in-game menu while playing
std::atomic<float> g_turn_speed{1.0f};  // --analog-camera-turn-speed: a full push turns this many times as fast as the d-pad
std::atomic<float> g_tilt_speed{1.0f};  // --analog-camera-tilt-speed: scales kTiltPerFrame
std::atomic<bool> g_mouse_camera{false}; // --mouse-camera: the mouse turns and tilts the camera too (the analog camera's hooks)
std::atomic<float> g_mouse_speed{1.0f};  // --mouse-camera-speed: scales kMousePixelsPerPush's push
bool g_mouse_known = false;              // the mouse's motion has been read once
double g_mouse_last_x = 0.0, g_mouse_last_y = 0.0; // where its added-up motion stood at the last read
float g_mouse_dx = 0.0f, g_mouse_dy = 0.0f; // its motion this frame, 0 when the camera does not have the pad
float g_turn_rest = 0.0f;                // the part of a mouse turn too small for this frame, carried to the next
bool g_camera_has_pad = false; // the camera got the whole pad this frame (no menu or scene has it)
float g_turn_push = 0.0f;      // the stick's push for this frame's turn, 0 when the stick is not turning
bool g_tilt_known = false;
int g_tilt_level = 0;          // the level the tilt last saw or set: when the game's differs, the d-pad stepped
bool g_stick_tilted = false;   // the stick has tilted since that d-pad step: the curve holds the camera, not a level
float g_tilt_pitch = 0.0f;     // where on the curve, as the angle the camera looks down at
std::optional<std::uint32_t> g_tilt_preset_block; // where the curve's preset is written
float g_fov_level0 = kFovLevel0; // the field of view the game last set at level 0, and at levels 1-4
float g_fov_other = kFovOther;

// The camera has copied this frame's buttons from the pad (into s0, its button copy): a0 is 1 when it took them all.
// Otherwise a menu or a scene has the pad (the camera keeps only L, or nothing), and the stick leaves the camera alone
// too. The right stick presses the d-pad as well (bowgun aiming reads it), but the camera takes only the d-pad's own
// presses: a quick push would step its tilt level.
// Mouse aiming (--mouse-camera, while aiming a bowgun or a bow). Aiming does not move the camera: the d-pad turns the
// hunter's aim (the camera follows it) by 576 a frame and raises or lowers it by 5 a frame, from -100 to 100 (measured
// 2026-11-11, EU). While the hunter aims, the camera does not take the whole pad (a0 is 0 in the camera's hook) and
// the hunter's aim state is 5 (as it starts) or 10; then the mouse turns and raises the aim itself, a frame's
// motion of kMousePixelsPerPush counting as a frame of the d-pad.
constexpr std::uint32_t kGameSysPlayerSlot = 0x28;      // u8 in GameSys: the player slot this machine plays
constexpr std::uint32_t kPlayerManagerPlayers = 0x0C;   // Player*[6] in the PlayerManager, by player slot
constexpr std::uint32_t kPlayerAimYaw = 0x1F4;          // u16 in the Player: where the hunter faces and aims
constexpr std::uint32_t kPlayerAimYawCopy = 0x320;      // u16: its copy, kept equal while aiming
constexpr std::uint32_t kPlayerAimState = 0x11B0;       // u8: 5 as the aim starts, 10 while it holds
constexpr std::uint32_t kPlayerAimHeight = 0x67E;       // s8: the aim's height, -100 (down) to 100 (up)
constexpr float kAimTurnPerPush = 576.0f, kAimRaisePerPush = 5.0f;
constexpr int kAimHeightMost = 100;
float g_aim_turn_rest = 0.0f, g_aim_raise_rest = 0.0f;

// The Player of the hunter on this machine, 0 when there is none (horn_songs.cpp local_player).
std::uint32_t local_player(const psprecomp::GuestMemory &memory) {
    if constexpr (region::mh_game_sys.has_value() && region::mh_player_manager.has_value()) {
        const std::uint32_t sys = memory.load32(*region::mh_game_sys), manager = memory.load32(*region::mh_player_manager);
        if (!memory.contains(sys + kGameSysPlayerSlot) || !memory.contains(manager + kPlayerManagerPlayers, 24)) return 0;
        const std::uint32_t slot = memory.load8(sys + kGameSysPlayerSlot);
        if (slot >= 6) return 0;
        const std::uint32_t player = memory.load32(manager + kPlayerManagerPlayers + slot * 4);
        return memory.contains(player, kPlayerAimState + 1) ? player : 0;
    } else {
        (void)memory;
        return 0;
    }
}

void mouse_aim(Runtime &rt, float dx, float dy) {
    auto &memory = rt.memory();
    const std::uint32_t player = local_player(memory);
    const std::uint32_t state = player != 0 ? memory.load8(player + kPlayerAimState) : 0u;
    if (state != 5u && state != 10u) { // 5 as the aim starts, 10 while it holds
        g_aim_turn_rest = g_aim_raise_rest = 0.0f;
        return;
    }
    const float speed = g_mouse_speed.load() / kMousePixelsPerPush;
    // Left turns the aim up the angle, as the d-pad's Left; a turn and a raise too small for a whole step carry over.
    const float turn = std::clamp(-dx * speed, -kMouseMostPush, kMouseMostPush) * kAimTurnPerPush + g_aim_turn_rest;
    // Keep a stationary axis still: rounding its carried half-step again would reverse the last step.
    const long whole_turn = dx == 0.0f ? 0L : std::lround(turn);
    g_aim_turn_rest = turn - static_cast<float>(whole_turn);
    if (whole_turn != 0) {
        const auto yaw = static_cast<std::uint16_t>(memory.load16(player + kPlayerAimYaw) + static_cast<std::uint16_t>(whole_turn));
        memory.store16(player + kPlayerAimYaw, yaw);
        memory.store16(player + kPlayerAimYawCopy, yaw);
    }
    const float raise = std::clamp(-dy * speed, -kMouseMostPush, kMouseMostPush) * kAimRaisePerPush + g_aim_raise_rest;
    const long whole_raise = dy == 0.0f ? 0L : std::lround(raise);
    g_aim_raise_rest = raise - static_cast<float>(whole_raise);
    if (whole_raise != 0) {
        const int height = std::clamp(static_cast<int>(static_cast<std::int8_t>(memory.load8(player + kPlayerAimHeight))) +
                                          static_cast<int>(whole_raise), -kAimHeightMost, kAimHeightMost);
        memory.store8(player + kPlayerAimHeight, static_cast<std::uint8_t>(static_cast<std::int8_t>(height)));
    }
}

// --widescreen. The game's 3D camera keeps its aspect ratio (width over height) at camera + 8, which the projection reads
// for every picture. The two functions that set a camera up store the PSP's 480:272 there (built with lui/ori in v0);
// their call patches (the region map's mh_camera_aspect_made and mh_camera_aspect_reset) put the window's shape in v0
// instead. The main camera (EU 0x09998D30, JP 0x09994A70) is set up again whenever a screen or a zone loads; the game
// can set up others in between. Every camera set up is remembered, and at every host poll each one that still holds
// 480:272 or a shape put there before gets the wanted shape, so a change of window or setting applies at once, also to
// a camera the game reset itself. The camera's update builds its projection again only when camera + 12 differs from
// the copy it keeps at camera + 16 (the copy is taken as it builds it), so a shape written from outside also changes
// that copy: the next update builds the projection with the new shape. The GL backend stretches the picture to the
// same shape (gl_backend.cpp).
constexpr std::uint32_t kCameraAspect = 8;             // float
constexpr std::uint32_t kCameraBuilt = 12;             // float, read by the projection
constexpr std::uint32_t kCameraBuiltCopy = 16;         // float, kCameraBuilt as the projection was last built
constexpr std::uint32_t kPspAspectBits = 0x3FE1E1E2u;  // 480 / 272, as the game builds it
std::atomic<std::uint32_t> g_wanted_aspect{kPspAspectBits}; // from the frontend at every poll
std::vector<std::uint32_t> g_cameras;                   // the cameras set up so far (the latest last)
std::vector<std::uint32_t> g_aspects_put;               // the shapes put into them so far (wider than 480:272)

void set_camera_aspect(Context &ctx, std::uint32_t camera) {
    const std::uint32_t wanted = g_wanted_aspect.load();
    ctx.gpr[2] = wanted; // v0: what the next instruction stores at camera + 8
    std::erase(g_cameras, camera);
    g_cameras.push_back(camera);
    if (g_cameras.size() > 16) g_cameras.erase(g_cameras.begin()); // the oldest: long gone
    if (wanted != kPspAspectBits && std::find(g_aspects_put.begin(), g_aspects_put.end(), wanted) == g_aspects_put.end()) {
        if (g_aspects_put.empty()) {
            std::fprintf(stderr, "[mhfu] widescreen: the camera at %08X draws at %.3f:1\n", camera, std::bit_cast<float>(wanted));
        }
        g_aspects_put.push_back(wanted);
    }
}
void on_camera_aspect_made(Runtime &, Context &ctx) { set_camera_aspect(ctx, ctx.gpr[16]); }  // s0 is the camera
void on_camera_aspect_reset(Runtime &, Context &ctx) { set_camera_aspect(ctx, ctx.gpr[4]); }  // a0 is the camera

// The camera's culling planes (view space, through the eye, the game draws characters and props only inside them),
// made at every update (call patch mh_camera_aspect_culling, right after). The game makes the side planes from the
// field of view alone, a little wider than the PSP's picture, and the top and bottom ones from those divided by the
// aspect ratio: with a wider shape the sides stay where they were (what the picture shows past them, an NPC, a post,
// is left out) and the top and bottom close in. With a wider shape than 480:272 the planes are made again as the PSP
// has them, the sides then widened by as much as the picture: everything keeps the margin it has on the PSP.
constexpr std::uint32_t kCameraCullLeft = 3408, kCameraCullRight = 3424, kCameraCullTop = 3440, kCameraCullBottom = 3456;
void on_camera_aspect_culling(Runtime &rt, Context &ctx) {
    auto &memory = rt.memory();
    const std::uint32_t camera = ctx.gpr[16]; // s0
    if (!memory.contains(camera + kCameraAspect, 4) ||
        !memory.contains(camera + kCameraCullLeft, kCameraCullBottom + 16 - kCameraCullLeft)) {
        return;
    }
    const float aspect = std::bit_cast<float>(memory.load32(camera + kCameraAspect));
    const float psp = std::bit_cast<float>(kPspAspectBits);
    if (!(aspect > psp * 1.001f) || aspect > 16.0f) return;
    // The right plane's normal is (cos a, 0, sin a) for a side half-angle a (the view looks down -z): tan a = z / x.
    const float x = std::bit_cast<float>(memory.load32(camera + kCameraCullRight));
    const float z = std::bit_cast<float>(memory.load32(camera + kCameraCullRight + 8));
    if (!(x > 1e-4f) || !(z > 0.0f)) return;
    const float side = z / x * (aspect / psp); // tan of the side half-angle, widened with the picture
    const float up = z / x / psp;              // tan of the top half-angle, as on the PSP
    const auto put = [&](std::uint32_t plane, float nx, float ny, float nz) {
        memory.store32(camera + plane, std::bit_cast<std::uint32_t>(nx));
        memory.store32(camera + plane + 4, std::bit_cast<std::uint32_t>(ny));
        memory.store32(camera + plane + 8, std::bit_cast<std::uint32_t>(nz));
    };
    const float side_len = std::sqrt(1.0f + side * side), up_len = std::sqrt(1.0f + up * up);
    put(kCameraCullLeft, -1.0f / side_len, 0.0f, side / side_len);
    put(kCameraCullRight, 1.0f / side_len, 0.0f, side / side_len);
    put(kCameraCullTop, 0.0f, 1.0f / up_len, up / up_len);
    put(kCameraCullBottom, 0.0f, -1.0f / up_len, up / up_len);
}

// At every host poll: the shape the frontend wants, into every remembered camera that holds 480:272 or a shape put there
// before. A camera holding anything else is left alone (the game set it itself, or that memory is something else now).
void keep_camera_aspect(Runtime &rt, float aspect) {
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

void on_camera_buttons_copied(Runtime &rt, Context &ctx) {
    g_camera_has_pad = g_analog_camera.load() && ctx.gpr[kRegA0] == 1u; // off: the stick is the d-pad, as on the PSP
    // The mouse's motion since the last frame. It is read every frame, so motion while a menu or a scene had the pad is
    // dropped rather than turning the camera all at once afterwards.
    const auto &pad = mhf::psp::controller_state(rt);
    const double dx = g_mouse_known ? pad.mouse_x - g_mouse_last_x : 0.0, dy = g_mouse_known ? pad.mouse_y - g_mouse_last_y : 0.0;
    g_mouse_known = true;
    g_mouse_last_x = pad.mouse_x;
    g_mouse_last_y = pad.mouse_y;
    const bool mouse = g_camera_has_pad && g_mouse_camera.load();
    g_mouse_dx = mouse ? static_cast<float>(dx) : 0.0f;
    g_mouse_dy = mouse ? static_cast<float>(dy) : 0.0f;
    if (!mouse) g_turn_rest = 0.0f;
    // The camera does not have the pad: the hunter may be aiming, and then the mouse moves the aim.
    if (g_analog_camera.load() && g_mouse_camera.load() && ctx.gpr[kRegA0] != 1u) mouse_aim(rt, static_cast<float>(dx), static_cast<float>(dy));
    if (!g_camera_has_pad) return;
    constexpr std::uint32_t kDpad =
        mhf::psp::buttons::kUp | mhf::psp::buttons::kDown | mhf::psp::buttons::kLeft | mhf::psp::buttons::kRight;
    const std::uint32_t from_stick = kDpad & ~mhf::psp::controller_state(rt).dpad_buttons;
    const std::uint32_t copy = ctx.gpr[kRegS0] + kCameraButtons;
    if (!rt.memory().contains(copy, 4)) return;
    rt.memory().store16(copy, static_cast<std::uint16_t>(rt.memory().load16(copy) & ~from_stick));         // held
    rt.memory().store16(copy + 2, static_cast<std::uint16_t>(rt.memory().load16(copy + 2) & ~from_stick)); // pressed
}

// Before the camera tests the turn buttons (its button copy is in a1 as well): the stick, or else the mouse, holds Left
// or Right down.
void on_camera_turn_buttons_test(Runtime &rt, Context &ctx) {
    float x = mhf::psp::controller_state(rt).right_stick_x;
    g_turn_push = g_camera_has_pad ? stick_push(x) * g_turn_speed : 0.0f;
    if (g_turn_push == 0.0f && g_mouse_dx != 0.0f) {
        x = g_mouse_dx;
        g_turn_push = std::min(std::abs(g_mouse_dx) / kMousePixelsPerPush * g_mouse_speed, kMouseMostPush);
    } else {
        g_turn_rest = 0.0f;
    }
    if (g_turn_push == 0.0f) return;
    const std::uint32_t buttons = ctx.gpr[kRegS4] + kCameraButtons;
    if (!rt.memory().contains(buttons, 2)) return;
    constexpr std::uint32_t kTurn = mhf::psp::buttons::kLeft | mhf::psp::buttons::kRight;
    const std::uint32_t held = (rt.memory().load16(buttons) & ~kTurn) |
                               (x < 0.0f ? mhf::psp::buttons::kLeft : mhf::psp::buttons::kRight);
    rt.memory().store16(buttons, static_cast<std::uint16_t>(held));
    ctx.gpr[kRegA1] = held;
}

// The game has chosen this frame's turn (v1, its sign set by the camera setting): the push scales it. A mouse turn too
// small for a whole step carries its rest to the next frame, so slow motion still turns.
void on_camera_turn_amount_chosen(Runtime &, Context &ctx) {
    if (g_turn_push == 0.0f) return;
    const auto amount = static_cast<float>(static_cast<std::int32_t>(ctx.gpr[kRegV1]));
    float turn = amount * g_turn_push;
    if (g_mouse_dx != 0.0f) {
        if ((g_turn_rest < 0.0f) != (turn < 0.0f)) g_turn_rest = 0.0f; // the other way: start afresh
        turn += g_turn_rest;
        g_turn_rest = turn - static_cast<float>(std::lround(turn));
    }
    ctx.gpr[kRegV1] = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(turn)));
    g_turn_push = 0.0f;
}

using TiltCurve = std::array<CameraView, kTiltCurveLevels.size()>;

// The view on the tilt curve at `pitch` (between the first and last views' pitches): on the segment between two of
// the views, the point the camera looks down from at exactly that angle; above the default view, moved out to its
// distance.
CameraView tilt_curve_view(const TiltCurve &curve, float pitch) {
    std::size_t segment = 0;
    while (segment + 2 < curve.size() && pitch < curve[segment + 1].pitch()) ++segment;
    const CameraView &a = curve[segment], &b = curve[segment + 1];
    // rise(s) / back(s) = tan(pitch), both linear in s.
    const float slope = std::tan(pitch);
    const float back_a = a.preset[kEyeBack], back_b = b.preset[kEyeBack];
    const float denominator = (b.rise() - a.rise()) - slope * (back_b - back_a);
    const float s = denominator != 0.0f ? std::clamp((slope * back_a - a.rise()) / denominator, 0.0f, 1.0f) : 0.0f;
    CameraView view;
    for (std::size_t i = 0; i < view.preset.size(); ++i) view.preset[i] = a.preset[i] + (b.preset[i] - a.preset[i]) * s;
    view.fov = a.fov + (b.fov - a.fov) * s;
    if (pitch > curve[1].pitch()) { // above the default view: its distance and field of view
        const CameraView &level2 = curve[1];
        const float scale = std::hypot(level2.rise(), level2.preset[kEyeBack]) /
                            std::hypot(view.rise(), view.preset[kEyeBack]);
        const float rise = view.rise() * scale;
        view.preset[kEyeBack] *= scale;
        view.preset[kEyeY] = view.preset[kTargetY] + rise;
        view.fov = level2.fov;
    }
    return view;
}

// The camera has picked its preset and field of view from the tilt level. The stick moves the camera along the tilt
// curve, and the level follows to the nearest one. The d-pad still steps the level, and the camera goes to that
// level's own view until the stick tilts again.
void on_camera_tilt_preset_chosen(Runtime &rt, Context &ctx) {
    if (!g_analog_camera.load()) { // off (the in-game menu): the game's own views; on again, the tilt starts afresh
        g_tilt_known = false;
        return;
    }
    auto &memory = rt.memory();
    const std::uint32_t camera = ctx.gpr[kRegS4];
    const std::uint32_t level_at = ctx.gpr[kRegS0] + kTiltLevel;
    if (!memory.contains(camera + kCameraFov, kCameraPreset + 4u - kCameraFov) || !memory.contains(level_at)) return;
    const std::uint32_t table = memory.load32(camera + kCameraPresetTable);
    const int level = memory.load8(level_at);
    // A camera with a fixed preset of its own is not tilted.
    if (level >= kTiltLevels || memory.load32(camera + kCameraPreset) != tilt_preset(table, level)) return;

    // The field of view the game has just set for its level (it sets it every time, right before this): FUComplete's
    // field of view option rewrites the one of levels 1-4 (issue #105), so the curve takes the game's, not ours.
    const float game_fov = std::bit_cast<float>(memory.load32(camera + kCameraFov));
    if (std::isfinite(game_fov) && game_fov > 0.0f) (level == 0 ? g_fov_level0 : g_fov_other) = game_fov;
    std::array<CameraView, kTiltLevels> levels;
    for (int l = 0; l < kTiltLevels; ++l) {
        const std::uint32_t at = tilt_preset(table, l);
        if (!memory.contains(at, kPresetSize)) return;
        for (std::size_t i = 0; i < levels[l].preset.size(); ++i)
            levels[l].preset[i] = std::bit_cast<float>(memory.load32(at + static_cast<std::uint32_t>(i) * 4u));
        levels[l].fov = l == 0 ? g_fov_level0 : g_fov_other;
    }
    TiltCurve curve;
    for (std::size_t i = 0; i < curve.size(); ++i) {
        curve[i] = levels[kTiltCurveLevels[i]];
        // The curve needs each view to look down less than the one before (the game's do); otherwise leave the levels.
        if (curve[i].preset[kEyeBack] <= 0.0f || (i > 0 && curve[i].pitch() >= curve[i - 1].pitch())) return;
    }

    if (!g_tilt_known || level != g_tilt_level) { // the first frame, or the d-pad stepped
        g_tilt_known = true;
        g_tilt_level = level;
        g_stick_tilted = false;
        g_tilt_pitch = levels[level].pitch();
    }
    float y = mhf::psp::controller_state(rt).right_stick_y;
    float push = g_camera_has_pad ? stick_push(y) * g_tilt_speed : 0.0f;
    if (push == 0.0f && g_mouse_dy != 0.0f) { // the mouse, when the stick is not tilting: up looks up, as the stick
        y = g_mouse_dy;
        push = std::min(std::abs(g_mouse_dy) / kMousePixelsPerPush * g_mouse_speed, kMouseMostPush);
    }
    if (push > 0.0f) {
        // Up raises the level (the camera looks from lower down), as the d-pad does, unless the setting reverses it.
        bool reversed = false;
        if constexpr (region::mh_game_sys.has_value()) {
            const std::uint32_t setting = memory.load32(*region::mh_game_sys) + kGameSysCameraSetting;
            reversed = memory.contains(setting) && memory.load8(setting) != 0;
        }
        const float raise = (y < 0.0f) != reversed ? push : -push;
        g_tilt_pitch = std::clamp(g_tilt_pitch - raise * kTiltPerFrame, curve.back().pitch(), curve.front().pitch());
        g_stick_tilted = true;
        int nearest = 0;
        for (int l = 1; l < kTiltLevels; ++l) {
            if (std::abs(levels[l].pitch() - g_tilt_pitch) < std::abs(levels[nearest].pitch() - g_tilt_pitch)) nearest = l;
        }
        g_tilt_level = nearest;
        memory.store8(level_at, static_cast<std::uint8_t>(nearest));
    }
    if (!g_stick_tilted) return; // the game's own view of the level

    if (!g_tilt_preset_block) g_tilt_preset_block = rt.allocate_kernel_block("analog camera preset", kPresetSize);
    if (!g_tilt_preset_block) return;
    const float pitch = std::clamp(g_tilt_pitch, curve.back().pitch(), curve.front().pitch()); // areas differ
    const CameraView view = tilt_curve_view(curve, pitch);
    for (std::size_t i = 0; i < view.preset.size(); ++i) {
        memory.store32(*g_tilt_preset_block + static_cast<std::uint32_t>(i) * 4u,
                       std::bit_cast<std::uint32_t>(view.preset[i]));
    }
    memory.store32(camera + kCameraPreset, *g_tilt_preset_block);
    memory.store32(camera + kCameraFov, std::bit_cast<std::uint32_t>(view.fov)); // the game's wider one, if set, follows
}

// The disc's product code ("ULES01213") from its PARAM.SFO, which ad hoc servers use to group the players of one game.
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

// "MHForever - <the disc's own title>": the window names the game that is running. The title comes from the disc image's
// PARAM.SFO (upper-case titles are shown in title case); without a readable image the window is just "MHForever".
std::string window_title(const std::filesystem::path &disc_image) {
    std::string title;
    try {
        if (!disc_image.empty()) {
            mhf::psp::IsoImage image(disc_image);
            if (const auto entry = image.find("/PSP_GAME/PARAM.SFO")) {
                if (const auto sfo = mhf::psp::ParamSfo::parse(image.read_file(*entry, 0, entry->size))) {
                    title = sfo->string("TITLE");
                }
            }
        }
    } catch (const std::exception &) {
    }
    // The disc's title carries a trademark sign (UTF-8 "\xE2\x84\xA2" or "\xC2\xAE"): not wanted in a window title.
    for (const char *mark : {"\xE2\x84\xA2", "\xC2\xAE"}) {
        for (std::size_t at = title.find(mark); at != std::string::npos; at = title.find(mark)) title.erase(at, std::strlen(mark));
    }
    while (!title.empty() && (title.back() == ' ' || title.back() == '\n')) title.pop_back();
    // A patched disc may end its title with its own version ("... COMPLETE v1.4.0"): dropped.
    if (const auto space = title.rfind(' '); space != std::string::npos && space + 2 < title.size() &&
        (title[space + 1] == 'v' || title[space + 1] == 'V') && title[space + 2] >= '0' && title[space + 2] <= '9') {
        title.erase(space);
    }
    // The taskbar cuts long window titles: a title longer than the retail "MONSTER HUNTER FREEDOM UNITE" (FUComplete's
    // "MONSTER HUNTER FREEDOM UNITE COMPLETE") drops its "MONSTER HUNTER " prefix, as the window already says MHForever.
    constexpr std::string_view kPrefix = "MONSTER HUNTER ";
    if (title.size() > 30 && title.size() > kPrefix.size()) {
        bool prefix = true;
        for (std::size_t i = 0; i < kPrefix.size(); ++i) {
            const char c = title[i] >= 'a' && title[i] <= 'z' ? static_cast<char>(title[i] - 'a' + 'A') : title[i];
            prefix = prefix && c == kPrefix[i];
        }
        if (prefix) title.erase(0, kPrefix.size());
    }
    if (title.empty()) return "MHForever";
    bool all_upper = true;
    for (const char c : title) all_upper = all_upper && !(c >= 'a' && c <= 'z');
    if (all_upper) {
        bool word_start = true;
        for (char &c : title) {
            const bool letter = c >= 'A' && c <= 'Z';
            if (letter && !word_start) c = static_cast<char>(c - 'A' + 'a');
            word_start = c == ' ' || c == '-';
        }
    }
    return "MHForever - " + title;
}

// --extract-wiki: the game wiki's data from the player's own copy (games/mhfu/wiki, docs/17-wiki.md), written to `out`
// for the launcher. Runs before anything else starts and exits: no window, no game.
// The game's menu text in the language its menus use (the PSP's, in the European release): the tables of names the
// item and equipment sets show. Empty when it cannot be read.
std::vector<std::vector<std::string>> read_menu_text(const std::filesystem::path &iso_path, const std::string &exe_path, int language) {
    std::optional<std::uint32_t> file = region::mh_wiki_text_en;
    if (language == 2 && region::mh_wiki_text_fr) file = region::mh_wiki_text_fr;
    else if (language == 3 && region::mh_wiki_text_es) file = region::mh_wiki_text_es;
    else if (language == 4 && region::mh_wiki_text_de) file = region::mh_wiki_text_de;
    else if (language == 5 && region::mh_wiki_text_it) file = region::mh_wiki_text_it;
    if (!file) return {};
    try {
        std::ifstream in(exe_path, std::ios::binary | std::ios::ate);
        if (!in || in.tellg() <= 0 || in.tellg() > 64 * 1024 * 1024) return {};
        std::vector<std::uint8_t> exe(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char *>(exe.data()), static_cast<std::streamsize>(exe.size()))) return {};
        mhf::psp::IsoImage iso(iso_path);
        const auto entry = iso.find("/PSP_GAME/USRDIR/DATA.BIN");
        if (!entry) return {};
        const auto data = mhf::mhfu::DataBin::open(
            [&](std::uint64_t offset, std::size_t size) { return iso.read_file(*entry, offset, size); }, entry->size,
            mhf::mhfu::find_substitution_table_candidates(exe));
        if (!data || *file >= data->files().size() || data->files()[*file].size > 4u * 1024 * 1024) return {};
        auto tables = mhf::mhfu::wiki::parse_text(data->read(*file));
        std::fprintf(stderr, "[loadouts] the menu text: %zu tables\n", tables.size());
        return tables;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[loadouts] the menu text could not be read: %s\n", e.what());
        return {};
    }
}

int extract_wiki(const std::filesystem::path &iso_path, const std::string &exe_path, const std::filesystem::path &out) {
    namespace wiki = mhf::mhfu::wiki;
    wiki::Layout layout;
    layout.items = region::mh_wiki_items;
    layout.blade_weapons = region::mh_wiki_blade_weapons;
    layout.gun_weapons = region::mh_wiki_gun_weapons;
    layout.weapon_model_classes = region::mh_wiki_weapon_model_classes;
    layout.attack_multipliers = region::mh_wiki_attack_multipliers;
    layout.sharpness_bars = region::mh_wiki_sharpness_bars;
    layout.blade_descriptions = region::mh_wiki_blade_descriptions;
    layout.gun_descriptions = region::mh_wiki_gun_descriptions;
    layout.armor = region::mh_wiki_armor;
    layout.armor_descriptions = region::mh_wiki_armor_descriptions;
    layout.decorations = region::mh_wiki_decorations;
    layout.skill_activations = region::mh_wiki_skill_activations;
    layout.create_recipes = {region::mh_wiki_recipes_head,  region::mh_wiki_recipes_chest, region::mh_wiki_recipes_arms,
                             region::mh_wiki_recipes_waist, region::mh_wiki_recipes_legs,  region::mh_wiki_recipes_blade,
                             region::mh_wiki_recipes_gun};
    layout.decoration_recipes = region::mh_wiki_decoration_recipes;
    layout.weapon_upgrades = region::mh_wiki_weapon_upgrades;
    layout.combo_list = region::mh_wiki_combo_list;
    layout.combo_index = region::mh_wiki_combo_index;
    layout.combo_records = region::mh_wiki_combo_records;
    layout.combo_rates = region::mh_wiki_combo_rates;
    layout.item_icon_colors = region::mh_wiki_item_icon_colors;
    layout.sprites = region::mh_wiki_sprites;
    layout.weapon_class_sprites = region::mh_wiki_weapon_class_sprites;
    layout.item_icon_sprites = region::mh_wiki_item_icon_sprites;
    layout.rarity_colors = region::mh_wiki_rarity_colors;
    layout.rarity_palette = region::mh_wiki_rarity_palette;
    if (region::mh_wiki_lobby_overlay_file && region::mh_wiki_lobby_overlay_address)
        layout.lobby_overlay = wiki::Layout::Overlay{*region::mh_wiki_lobby_overlay_file, *region::mh_wiki_lobby_overlay_address};
    if (region::mh_wiki_farm_overlay_file && region::mh_wiki_farm_overlay_address)
        layout.farm_overlay = wiki::Layout::Overlay{*region::mh_wiki_farm_overlay_file, *region::mh_wiki_farm_overlay_address};
    // Each shop's stages: the village store and the Pokke Points shop have 8, the guild store 9, Granny's 5 stocks.
    for (const auto &[id, lists, count] : {std::tuple{"village", region::mh_wiki_shop_village, 8u},
                                           {"guild", region::mh_wiki_shop_guild, 9u},
                                           {"granny", region::mh_wiki_shop_granny, 5u},
                                           {"pokke_points", region::mh_wiki_shop_pokke_points, 8u}})
        if (lists) layout.shops.push_back({id, *lists, count});
    for (const auto table : {region::mh_wiki_farm_mining_1, region::mh_wiki_farm_mining_2, region::mh_wiki_farm_mining_3,
                             region::mh_wiki_farm_mining_4, region::mh_wiki_farm_mining_5, region::mh_wiki_farm_mining_6})
        if (table) layout.farm_mining.push_back(*table);
    for (const auto table : {region::mh_wiki_farm_bugs_1, region::mh_wiki_farm_bugs_2, region::mh_wiki_farm_bugs_3,
                             region::mh_wiki_farm_bugs_4, region::mh_wiki_farm_bugs_5})
        if (table) layout.farm_bugs.push_back(*table);
    layout.farm_fishing = region::mh_wiki_farm_fishing;
    layout.farm_field = region::mh_wiki_farm_field;
    // The seeds' item ids: Red, Green and Yellow Seed.
    for (const auto &[seed, table] : {std::pair{std::uint16_t{194}, region::mh_wiki_farm_seed_red},
                                      {std::uint16_t{195}, region::mh_wiki_farm_seed_green},
                                      {std::uint16_t{196}, region::mh_wiki_farm_seed_yellow}})
        if (table) layout.farm_seeds.push_back({seed, *table});
    layout.farm_trenya = region::mh_wiki_farm_trenya;
    layout.drop_rows = region::mh_wiki_drop_rows;
    layout.carve_lists = region::mh_wiki_carve_lists;
    layout.carve_list_count = region::mh_wiki_carve_list_count.value_or(0);
    layout.reward_lists = region::mh_wiki_reward_lists;
    layout.reward_list_count = region::mh_wiki_reward_list_count.value_or(0);
    layout.reward_descriptors = region::mh_wiki_reward_descriptors;
    layout.capture_draws = region::mh_wiki_capture_draws;
    layout.break_draws = region::mh_wiki_break_draws;
    for (const auto &[language, file] : {std::pair{"en", region::mh_wiki_text_en}, {"fr", region::mh_wiki_text_fr},
                                         {"de", region::mh_wiki_text_de}, {"it", region::mh_wiki_text_it},
                                         {"es", region::mh_wiki_text_es}, {"ja", region::mh_wiki_text_ja}})
        if (file) layout.texts.push_back({language, *file});
    layout.quest_files_first = region::mh_wiki_quest_files_first;
    layout.quest_files_last = region::mh_wiki_quest_files_last;
    layout.quest_data_first = region::mh_wiki_quest_data_first;
    layout.quest_data_last = region::mh_wiki_quest_data_last;
    layout.quest_key = region::mh_wiki_quest_key;
    layout.item_icon_file = region::mh_wiki_item_icon_file;
    // A quest's text blocks: a Japanese slot (unused in the Western releases), then English, German, French, Spanish
    // and Italian. The Japanese release (and FUComplete, which translates it) has the first one alone, in the menu
    // text's language.
    layout.quest_languages = {"", "en", "de", "fr", "es", "it"};
    if (region::mh_wiki_quest_one_language && !layout.texts.empty()) layout.quest_languages = {layout.texts.front().language};
    if (layout.texts.empty()) {
        std::fprintf(stderr, "[mhfu] --extract-wiki: the wiki is not mapped for this release\n");
        return 3;
    }
    try {
        std::ifstream file(exe_path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() <= 0 || file.tellg() > 64 * 1024 * 1024) throw std::runtime_error("cannot read the executable");
        std::vector<std::uint8_t> exe(static_cast<std::size_t>(file.tellg()));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char *>(exe.data()), static_cast<std::streamsize>(exe.size())))
            throw std::runtime_error("cannot read the executable");
        const auto tables = mhf::mhfu::find_substitution_table_candidates(exe);
        const wiki::ElfImage image(std::move(exe));
        mhf::psp::IsoImage iso(iso_path);
        const auto entry = iso.find("/PSP_GAME/USRDIR/DATA.BIN");
        if (!entry) throw std::runtime_error("DATA.BIN is not on the disc");
        const auto data = mhf::mhfu::DataBin::open(
            [&](std::uint64_t offset, std::size_t size) { return iso.read_file(*entry, offset, size); }, entry->size,
            tables);
        if (!data) throw std::runtime_error("DATA.BIN could not be opened");
        wiki::Input input;
        input.disc_id = disc_product_code(iso_path);
        input.encode_png = [](std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
            return mhf::psp::textures::encode_png(width, height, rgba.data());
        };
        input.read = [&](std::uint32_t address, std::span<std::uint8_t> bytes) { return image.read(address, bytes); };
        input.file = [&](std::uint32_t id) {
            if (id >= data->files().size() || data->files()[id].size > 16u * 1024 * 1024) return std::vector<std::uint8_t>{};
            return data->read(id);
        };
        const auto result = wiki::extract(input, layout);
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        auto partial = out;
        partial += ".part";
        {
            std::ofstream o(partial, std::ios::binary | std::ios::trunc);
            o.write(result.json.data(), static_cast<std::streamsize>(result.json.size()));
            if (!o) throw std::runtime_error("cannot write " + partial.string());
        }
        std::filesystem::rename(partial, out); // all or nothing: the launcher never reads a half-written file
        std::fprintf(stderr, "[mhfu] wiki: %s -> %s\n", result.summary.c_str(), out.string().c_str());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[mhfu] --extract-wiki failed: %s\n", e.what());
        return 1;
    }
}

} // namespace

int main(int argc, char **argv) {
    mhf::psp::RuntimeOptions options;
    std::string exe;
    std::filesystem::path dump_folder;
    unsigned dump_every = 30;
    double dump_from = 0.0; // seconds of run time before frames are dumped
    double seconds = 0;
    bool window = false;
    bool auto_dialogs = false;
    bool software = false; // --software: draw with the CPU renderer even in a window
    std::string renderer = "gl"; // --renderer gl|vulkan: the GPU renderer (Vulkan is experimental, issue #216)
    int render_scale = 4;  // --scale N: internal resolution = N x 480x272 (GPU renderer)
    bool fullscreen = false;
    std::string texture_filter = "auto"; // --texture-filter auto|linear|nearest (enhancement, auto by default)
    bool smaa = false; // --smaa: SMAA 1x anti-aliasing on 3D scenes (enhancement, off by default)
    bool fps_counter = false; // --fps-counter: frames shown per second, in the top right corner
    int target_fps = 30; // --fps N: 30 (the game's own rate) or a multiple of it up to 180
    int hud_size = 100; // --hud-size N: the quest HUD's size in percent (enhancement)
    bool widescreen = false; // --widescreen: the 3D fills a window wider than the PSP's screen (enhancement)
    // The projected shadows (enhancement): --projected-shadows turns them on, --no-whole-map-shadows leaves only the hunter and
    // monsters casting, --shadow-quality 0..2 (low by default), --shadow-darkness 0..100 (50: as each zone was tuned).
    bool projected_shadows = false, whole_map_shadows = true;
    int shadow_quality = 0, shadow_darkness = 50;
    bool true_weapon_values = false; // --true-weapon-values: menus show attack and element without display multipliers
    bool quest_return = false; // --quest-return: "Return from Quest" in the Start menu once a solo quest is done
    bool key_quests = false; // --key-quests: a label on the key quests at the quest counters
    bool fast_transitions = false; // --fast-transitions: no waiting between frames on the black and loading screens
    bool hall_chat = false; // --hall-chat: the players of a hall write to each other (T key), over the ad hoc server
    bool loadouts = false; // --loadouts: item sets and equipment set pages from an item box's menu (loadouts.hpp)
    // --weapon-tree, --weapon-tree-all: the smithy's Create and Improve Weapon open a weapon tree (weapon_tree.hpp)
    auto weapon_tree = mhf::mhfu::WeaponTreeMode::off;
    bool fast_supply_box = false; // --fast-supply-box: the supply box takes the next button soon after a take-out
    bool hall_felyne_meal = false;       // --hall-felyne-meal: Triangle at a hall table opens the Felyne Kitchen's meals
    bool hall_change_equipment = false; // --hall-change-equipment: the hall's Small Item Box offers Change Equipment
    bool smithy_browse = false; // --smithy-browse: the smithy's lists scroll with the R or Info panel open
    bool smithy_layout = false; // --smithy-layout: with Info open, Info on the left and the list with materials on the right
    bool analog_camera = false; // --analog-camera: the right stick turns and tilts the camera by how far it is pushed
    bool horn_songs = false; // --horn-songs: the hunting horn's songs over the quest HUD (enhancement)
    bool sharpness_gauge = false; // --sharpness-gauge: how much of the sharpness colour is left, on the blade (enhancement)
    std::string horn_songs_place = "next-to-sheet"; // --horn-songs-place: where (overlay/song_panel.hpp, parse_song_spot)
    mhf::host::KeyBindings keyboard; // --keymap: the launcher's keyboard bindings
    mhf::host::PadBindings controller; // --padmap: the launcher's controller bindings
    std::vector<mhf::host::ActionBindings> actions; // --actions: the advanced controls' bindings, by action
    std::string controls_file;         // --controls-file: where the in-game menu writes the bindings the player changes
    std::string texture_pack;          // --texture-pack: a texture pack's folder (MHF_TEXTURE_PACK too; the argument wins)
    bool pack_mipmaps = false;         // --pack-mipmaps: mip levels made for the pack's images that ship none
    int anisotropy = 16;               // --anisotropy N: the pack's anisotropic filtering, 1 (off) to 16
    std::string friends_file, friend_actions_file; // --friends-file, --friend-actions-file: friends in the Online tab
    std::string adhoc_nick;            // --adhoc-nick: the name other players see online (default: --name)
    std::vector<ScriptedPress> script;
    std::string wiki_out;       // --extract-wiki <file>
    bool language_pick = false; // --language was given: the game screen that confirms it is answered by one press
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--iso" && i + 1 < argc) options.disc_image = argv[++i];
        else if (a == "--exe" && i + 1 < argc) exe = argv[++i];
        else if (a == "--memstick" && i + 1 < argc) options.memstick_root = argv[++i];
        else if (a == "--trace") options.trace_imports = true;
        else if (a == "--quiet-overlays") g_log_overlays = false;
        else if (a == "--dump-frames" && i + 1 < argc) dump_folder = argv[++i];
        else if (a == "--dump-every" && i + 1 < argc) dump_every = static_cast<unsigned>(std::stoul(argv[++i]));
        else if (a == "--dump-from" && i + 1 < argc) dump_from = std::stod(argv[++i]);
        else if (a == "--seconds" && i + 1 < argc) seconds = std::stod(argv[++i]);
        else if (a == "--window") window = true;
#if defined(MHF_HAS_FRONTEND)
        else if (a == "--damage-numbers") g_damage.enabled = true;
        else if (a == "--damage-only-mine") g_damage.tuning.only_mine = 1;
        else if (a == "--damage-style" && i + 1 < argc) g_damage.tuning.style = std::clamp(std::stoi(argv[++i]), 0, 1);
        else if (a == "--damage-size" && i + 1 < argc) g_damage.tuning.size = std::clamp(std::stoi(argv[++i]), 30, 300);
        else if (a == "--damage-duration" && i + 1 < argc) g_damage.tuning.duration_ms = std::clamp(std::stoi(argv[++i]), 400, 2000);
        else if (a == "--damage-spread" && i + 1 < argc) g_damage.tuning.spread = std::clamp(std::stoi(argv[++i]), 0, 200);
#endif
        else if (a == "--software") software = true;
        else if (a == "--renderer" && i + 1 < argc) renderer = argv[++i];
        else if (a == "--scale" && i + 1 < argc) render_scale = std::clamp(std::stoi(argv[++i]), 1, 10);
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--smooth-textures") texture_filter = "linear"; // deprecated alias for --texture-filter linear
        else if (a == "--texture-filter" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "auto" || mode == "linear" || mode == "nearest") texture_filter = mode;
            else std::fprintf(stderr, "[mhfu] --texture-filter: unknown mode '%s' (auto, linear, nearest), ignored\n", mode.c_str());
        }
        else if (a == "--smaa") smaa = true; // enhancement, off by default
        else if (a == "--fps-counter") fps_counter = true; // off by default
        else if (a == "--fps" && i + 1 < argc) target_fps = std::clamp(std::stoi(argv[++i]), 30, 180); // enhancement
        else if (a == "--hud-size" && i + 1 < argc) hud_size = std::clamp(std::stoi(argv[++i]), 50, 100); // enhancement
        else if (a == "--widescreen") widescreen = true; // enhancement, off by default
        else if (a == "--projected-shadows") projected_shadows = true; // enhancement, off by default
        else if (a == "--no-whole-map-shadows") whole_map_shadows = false;
        else if (a == "--shadow-quality" && i + 1 < argc) shadow_quality = std::clamp(std::stoi(argv[++i]), 0, 2);
        else if (a == "--shadow-darkness" && i + 1 < argc) shadow_darkness = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--true-weapon-values") true_weapon_values = true; // enhancement, off by default
        else if (a == "--quest-return") quest_return = true; // enhancement, off by default
        else if (a == "--key-quests") key_quests = true; // enhancement, off by default
        else if (a == "--fast-transitions") fast_transitions = true; // enhancement, off by default
        else if (a == "--hall-chat") hall_chat = true;               // enhancement, off by default
        else if (a == "--loadouts") loadouts = true;                 // enhancement, off by default
        else if (a == "--weapon-tree") weapon_tree = mhf::mhfu::WeaponTreeMode::discovered; // enhancement, off by default
        else if (a == "--weapon-tree-all") weapon_tree = mhf::mhfu::WeaponTreeMode::all;    // the same, with every weapon
        else if (a == "--fast-supply-box") fast_supply_box = true; // enhancement, off by default
        else if (a == "--hall-change-equipment") hall_change_equipment = true; // research, off by default
        else if (a == "--hall-felyne-meal") hall_felyne_meal = true;           // research, off by default
        else if (a == "--smithy-browse") smithy_browse = true; // enhancement, off by default
        else if (a == "--smithy-layout") smithy_layout = true; // enhancement, off by default; needs --smithy-browse
        else if (a == "--analog-camera") analog_camera = true; // enhancement, off by default
        else if (a == "--analog-camera-turn-speed" && i + 1 < argc)
            g_turn_speed = static_cast<float>(std::clamp(std::stoi(argv[++i]), 50, 200)) / 100.0f; // in percent
        else if (a == "--analog-camera-tilt-speed" && i + 1 < argc)
            g_tilt_speed = static_cast<float>(std::clamp(std::stoi(argv[++i]), 50, 200)) / 100.0f; // in percent
        else if (a == "--mouse-camera") g_mouse_camera = true; // enhancement, off by default; works with --analog-camera
        else if (a == "--mouse-camera-speed" && i + 1 < argc)
            g_mouse_speed = static_cast<float>(std::clamp(std::stoi(argv[++i]), 25, 300)) / 100.0f; // in percent
        else if (a == "--skip-intro") g_skip_intro = true; // enhancement, off by default
        else if (a == "--gathering-indicators") g_gathering.indicators = true;
        else if (a == "--auto-gathering-tools") g_gathering.automatic_tools = true;
        else if (a == "--hold-to-gather") g_gathering.hold_to_gather = true; // enhancement, off by default
        else if (a == "--horn-songs") horn_songs = true; // enhancement
        else if (a == "--sharpness-gauge") sharpness_gauge = true; // enhancement, off by default
        else if (a == "--horn-songs-place" && i + 1 < argc) horn_songs_place = argv[++i];
        else if (a == "--music-volume" && i + 1 < argc) options.music_volume = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--sfx-volume" && i + 1 < argc) options.sfx_volume = std::clamp(std::stoi(argv[++i]), 0, 100);
        else if (a == "--language" && i + 1 < argc) {
            // The PSP's system language, which the game reads with sceUtilityGetSystemParamInt(8). English by default.
            const std::string_view code = argv[++i];
            const auto found = std::find_if(std::begin(kLanguages), std::end(kLanguages),
                                            [code](const auto &entry) { return entry.first == code; });
            if (found == std::end(kLanguages)) {
                std::fprintf(stderr, "error: unknown --language '%.*s' (en, fr, de, es, it, jp)\n",
                             static_cast<int>(code.size()), code.data());
                return 2;
            }
            options.system_language = found->second;
            language_pick = true; // the screen that answers after the highlight is satisfied by the game itself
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
        else if (a == "--adhoc-nick" && i + 1 < argc) adhoc_nick = argv[++i];
        else if (a == "--adhoc-room" && i + 1 < argc) options.adhoc_room = argv[++i]; // a private room's code
        else if (a == "--adhoc-mac" && i + 1 < argc) {
            if (!mhf::psp::parse_adhoc_mac(argv[++i], options.adhoc_mac)) std::fprintf(stderr, "[mhfu] --adhoc-mac: not a MAC address, ignored\n");
        }
        else if (a == "--input" && i + 1 < argc) script = parse_input_script(argv[++i]);
        else if (a == "--name" && i + 1 < argc) options.osk_default_text = argv[++i]; // text typed into keyboards
        else if (a == "--font" && i + 1 < argc) options.custom_font = argv[++i]; // a font file of the player's
        else if (a == "--auto-dialogs") auto_dialogs = true; // system dialogs answer at once even in a window
        else if (a == "--extract-wiki" && i + 1 < argc) wiki_out = argv[++i]; // the wiki's data, then exit
        else {
            std::fprintf(stderr, "usage: %s --iso <image.iso> --exe <decrypted executable> [--trace] [--memstick <dir>]\n",
                         argv[0]);
            return 2;
        }
    }
    if (options.disc_image.empty() || exe.empty()) {
        std::fprintf(stderr, "error: --iso and --exe are required\n");
        return 2;
    }
    if (!wiki_out.empty()) return extract_wiki(options.disc_image, exe, mhf::psp::textures::from_utf8(wiki_out));
    if constexpr (!kTrueWeaponValuesMapped) {
        if (true_weapon_values) {
            std::fprintf(stderr, "[mhfu] --true-weapon-values: not mapped for this release, ignored\n");
            true_weapon_values = false;
        }
    }
    // In a window the player answers the system dialogs (messages, keyboard, save/load) on screen.
    options.interactive_dialogs = window && !auto_dialogs;
    if (texture_pack.empty()) {
        if (const char *pack = std::getenv("MHF_TEXTURE_PACK")) texture_pack = pack;
    }
    if (options.adhoc_server.empty()) {
        if (const char *server = std::getenv("MHF_ADHOC_SERVER")) options.adhoc_server = server; // until the launcher sets it
    }
    options.adhoc_nickname = adhoc_nick.empty() ? options.osk_default_text : adhoc_nick;
    if (!options.adhoc_server.empty()) options.adhoc_product_code = disc_product_code(options.disc_image);
    // The halls' names start with these (docs/14-rooms-and-friends.md section 1): Freedom Unite's two modes, and the
    // Japanese release's "集会所" in Shift-JIS. Any other prefix the game uses is learnt when it joins a hall.
    options.adhoc_hall_prefixes = {"MHP2Q0", "MHP2A0", "\x8F\x57\x89\xEF\x8F\x8A"};
    try {
        Runtime runtime{options};
        runtime.load_elf(exe);
        mhf::mhfu::attach_key_quests(runtime);
        mhf::mhfu::set_key_quests(key_quests);
        mhf::mhfu::attach_quest_return(runtime);
        mhf::mhfu::set_quest_return(quest_return);
        read_display_multipliers(runtime);
        g_true_weapon_values = true_weapon_values;
        const auto programs = mhf::psp::generated::mhfu_programs();
        for (std::size_t i = 1; i < programs.size(); ++i) {
            runtime.add_overlay(*programs[i]);
        }
        // Nobody chose a nickname: the others see the hunter's name, in the chat and in the hall's list.
        if (hall_chat && options.adhoc_nickname == mhf::psp::RuntimeOptions{}.osk_default_text) runtime.set_adhoc_name_source(&hunter_name);
        runtime.register_hook("mh_overlay_prepare", &on_overlay_prepare);
#if defined(MHF_HAS_FRONTEND)
        if (window && g_damage.mapped()) {
            g_damage.local_hunter = &local_player;
            mhf::mhfu::damage::register_hooks<g_damage>(runtime);
        }
#endif
        // Hooks that read a switch every time, so the in-game menu can turn their enhancement on and off.
        g_fast_transitions = fast_transitions;
        if (kFastTransitionsMapped) runtime.kernel_idle_poll([rt = &runtime] { return hurry_transition(*rt); });
        g_fast_supply_box = fast_supply_box;
        runtime.register_hook("mh_supply_box_update", &on_supply_box_update);
        if (hall_change_equipment && kHallEquipmentMapped) {
            for (const char *patch : kHallEquipmentPatches) runtime.enable_patch(patch);
            reserve_staging_block(runtime);
            runtime.register_hook("mh_lobby_model_memory_set", &on_lobby_model_memory_set);
            runtime.register_hook("mh_model_slots_copy", &on_model_slots_copy);
            runtime.register_hook("mh_player_fix_vram_end", &on_player_fix_vram_end);
            if constexpr (kHallAppearanceMapped) {
                runtime.set_adhoc_message_handler(&on_adhoc_message);
                runtime.register_hook("mh_lobby_peers_update", &on_lobby_peers_update);
            }
        } else if (hall_change_equipment) {
            std::fprintf(stderr, "[mhfu] --hall-change-equipment: not mapped for this release, ignored\n");
        }
        if (hall_felyne_meal && kHallMealMapped) {
            runtime.register_hook("mh_hall_seat_update", &on_hall_seat_update);
            runtime.register_hook("mh_hall_seat_buttons", &on_hall_seat_buttons);
            if constexpr (kHallMealGuideMapped) {
                runtime.register_hook("mh_hall_guide_stand_up", &on_hall_guide_stand_up);
                runtime.register_hook("mh_hall_guide_done", &on_hall_guide_done);
            }
        } else if (hall_felyne_meal) {
            std::fprintf(stderr, "[mhfu] --hall-felyne-meal: not mapped for this release, ignored\n");
        }
        g_gathering.language = language_pick ? options.system_language
                               : kFucomplete ? 1 : disc_product_code(options.disc_image) == "ULJM05500" ? 0 : options.system_language;
        bool gathering_icons_loaded = false;
        const auto load_gathering_icons = [&] {
            if (gathering_icons_loaded) return;
            gathering_icons_loaded = true; // failed loads keep the text fallback; do not retry every frame
            const char *gathering_icons = "unavailable (text fallback)";
            unsigned gathering_pack_atlases = 0;
            if (region::mh_gathering_hud_file && region::mh_gathering_items_file) {
                std::unique_ptr<mhf::psp::textures::Pack> pack;
                if (!texture_pack.empty()) {
                    const auto game_id = disc_product_code(options.disc_image);
                    const auto folder = mhf::psp::textures::Pack::locate(texture_pack, game_id);
                    std::string error;
                    if (!folder.empty()) pack = mhf::psp::textures::Pack::open(folder, game_id, error);
                }
                if (auto art = mhf::mhfu::load_game_gathering_art(options.disc_image, exe,
                        *region::mh_gathering_hud_file, *region::mh_gathering_items_file, pack.get(), &gathering_pack_atlases)) {
                    g_gathering.set_icons(std::move(*art));
                    gathering_icons = gathering_pack_atlases ? "selected texture pack" : "original game textures";
                }
            }
            std::fprintf(stderr, "[gathering] icons: %s (%u/2 pack atlases, originals for the rest)\n",
                         gathering_icons, gathering_pack_atlases);
        };
        if (g_gathering.indicators || g_gathering.automatic_tools) load_gathering_icons();
        runtime.register_hook("mh_gathering_prompt_update", &on_gathering_update);
        runtime.register_hook("mh_pad_updated", &on_pad_updated); // --hold-to-gather gives the game its presses here
        runtime.register_hook("mh_draw_wait", &on_draw_wait); // sleeps through the game's wait for its drawing
        runtime.register_hook("mh_intro_title_screen", &on_intro_title_screen); // --skip-intro's sound banks
        if (smithy_layout) smithy_browse = true; // the layout scrolls the list with Info open
        if (smithy_browse && kSmithyBrowseMapped) {
            for (const char *patch : kSmithyBrowsePatches) runtime.enable_patch(patch);
            runtime.register_hook("mh_smithy_create_list_update", &on_smithy_create_list_update);
            runtime.register_hook("mh_smithy_improve_list_update", &on_smithy_improve_list_update);
            if (smithy_layout && kSmithyLayoutMapped) {
                for (const char *patch : kSmithyLayoutPatches) runtime.enable_patch(patch);
                runtime.register_hook("mh_smithy_panel_draw", &on_smithy_panel_draw);
                runtime.register_hook("mh_smithy_model_update", &on_smithy_model_update);
                g_smithy_layout = true;
            } else if (smithy_layout) {
                std::fprintf(stderr, "[mhfu] --smithy-layout: not mapped for this release, ignored\n");
            }
        } else if (smithy_browse) {
            std::fprintf(stderr, "[mhfu] --smithy-browse: not mapped for this release, ignored\n");
        }
        g_analog_camera = analog_camera;
        { // the region map's call patches (FUComplete's camera function runs in the interpreter, which runs them too)
            runtime.register_hook("mh_camera_aspect_made", &on_camera_aspect_made); // widescreen
            runtime.register_hook("mh_camera_aspect_reset", &on_camera_aspect_reset);
            runtime.register_hook("mh_camera_aspect_culling", &on_camera_aspect_culling);
            runtime.register_hook("mh_camera_buttons_copied", &on_camera_buttons_copied);
            runtime.register_hook("mh_camera_turn_buttons_test", &on_camera_turn_buttons_test);
            runtime.register_hook("mh_camera_turn_amount_chosen", &on_camera_turn_amount_chosen);
            runtime.register_hook("mh_camera_tilt_preset_chosen", &on_camera_tilt_preset_chosen);
        }
        std::function<void()> extra;
        if (!dump_folder.empty() || seconds > 0 || !script.empty() || language_pick) {
            if (!dump_folder.empty()) std::filesystem::create_directories(dump_folder);
            auto *rt = &runtime;
            std::uint64_t last_vblank = 0;
            unsigned frame = 0;
            // The boot's language screen is the first screen that waits for input. When the player picked a language
            // with --language (the launcher shortcut already selects it), the game highlights that language, so one
            // confirm press satisfies the screen and the boot goes on without a language step.
            //
            // Sending the press blind (a fixed time after the boot) races the player's first seconds: on a slow boot
            // it could land before the screen, on a fast one long after. Instead the press waits for the screen: the
            // boot's scene counter (a data symbol of the region, see kLanguageScreenStageAddress) steps through its
            // start-up screens and holds a known value while the language screen waits, verified against dumps of the
            // whole guest RAM paired with the dumped display.
            // The language is preselected by the runtime's answer either way; the press only happens where the
            // region's symbol map names that counter.
            // The marker fires while the screen is still fading in and ignoring input, so the cross is pulsed (press
            // and release, each ~150 ms) until the screen answers and the stage moves on. A fresh press is what the
            // screen reads; a cross merely held since the fade-in never counts. The sequence is capped and sent once.
            constexpr std::uint64_t kLanguagePressMaxUs = 6000000;
            constexpr std::uint64_t kLanguagePulseUs = 9 * mhf::psp::kVblankPeriodUs;
            bool language_screen_handled = false;
            std::uint64_t language_press_deadline = 0;
            extra = [=]() mutable {
                const std::uint64_t now = rt->now_us();
                if (seconds > 0 && static_cast<double>(now) > seconds * 1e6) {
                    std::fprintf(stderr, "[mhfu] time limit reached\n");
                    rt->dump_threads();
                    rt->exit_program_from_host(0);
                }
                const std::uint32_t stage =
                    kLanguageScreenStageAddress ? rt->memory().load32(*kLanguageScreenStageAddress) : 0u;
                const bool language_screen_up =
                    kLanguageScreenStageAddress.has_value() && stage == kLanguageScreenStageValue;
                if (language_pick && !language_screen_handled && language_screen_up) {
                    language_screen_handled = true; // one press sequence: the screen answers and the boot continues
                    language_press_deadline = now + kLanguagePressMaxUs;
                }
                const bool answering_language_screen =
                    language_pick && language_screen_handled && language_screen_up && now < language_press_deadline;
                const bool press_language = answering_language_screen && (now / kLanguagePulseUs) % 2 == 0;
                // The pad state is refreshed on every poll while answering, including the released half: leaving it
                // untouched would keep the cross latched and the screen would never see a fresh press. Only while
                // answering, though: the frontend sets the player's own input on the same poll before this runs, so
                // writing here afterwards would throw it away and leave the controls dead.
                if (!script.empty() || answering_language_screen) {
                    mhf::psp::ControllerState pad;
                    for (const auto &p : script) {
                        const double t = static_cast<double>(now) / 1e6;
                        if (t < p.at_seconds || t >= p.at_seconds + p.duration) continue;
                        pad.buttons |= p.buttons;
                        if (p.stick_x != 0) pad.lx = static_cast<std::uint8_t>(128 + p.stick_x);
                        if (p.stick_y != 0) pad.ly = static_cast<std::uint8_t>(128 + p.stick_y);
                    }
                    if (press_language) pad.buttons |= mhf::psp::buttons::kCross;
                    pad.dpad_buttons = pad.buttons & (mhf::psp::buttons::kUp | mhf::psp::buttons::kDown |
                                                      mhf::psp::buttons::kLeft | mhf::psp::buttons::kRight);
                    mhf::psp::set_controller_state(*rt, pad);
                }
                // One dump per `dump_every` vblanks, even when the host is not polled on that exact vblank.
                const std::uint64_t slot = now / mhf::psp::kVblankPeriodUs / dump_every;
                if (dump_folder.empty() || slot == last_vblank || static_cast<double>(now) < dump_from * 1e6) return;
                last_vblank = slot;
                char name[32];
                std::snprintf(name, sizeof name, "frame_%06u.png", ++frame);
                mhf::psp::dump_display(*rt, dump_folder / name);
            };
        }
        // In a window the in-game menu can turn true weapon values on later, so they are looked after on every poll.
        if (true_weapon_values || (window && kTrueWeaponValuesMapped && !kFucomplete)) {
            // Headless runs then always have a host poll, so the kernel no longer reports a deadlock (kernel.cpp).
            extra = [rt = &runtime, previous = std::move(extra)]() {
                show_true_weapon_values(*rt);
                if (previous) previous();
            };
        }
        // RetroAchievements' notices (casual mode, when the launcher signed the player in): over the game in a window, in
        // the log otherwise.
        std::function<void(mhf::achievements::Notice)> achievement_notice = mhf::psp::achievement_log_notices();
#if defined(MHF_HAS_FRONTEND)
        mhf::psp::Frontend frontend;
        if (!frontend.set_renderer(renderer)) {
            std::fprintf(stderr, "[mhfu] --renderer %s: not a renderer (gl, vulkan)\n", renderer.c_str());
            return 2;
        }
        const mhf::psp::TextureFilter filter_mode =
            mhf::psp::parse_texture_filter(texture_filter).value_or(mhf::psp::TextureFilter::Auto);
        if (window && frontend.open(window_title(options.disc_image).c_str(), false, 2, !software, render_scale, fullscreen, filter_mode, target_fps, keyboard, controller)) {
            frontend.set_controls_file(controls_file);
            frontend.set_friends_files(friends_file, friend_actions_file);
            achievement_notice = mhf::psp::achievement_window_notices(frontend);
            if (!texture_pack.empty()) frontend.set_texture_pack(texture_pack, disc_product_code(options.disc_image), pack_mipmaps, anisotropy);
            frontend.set_shadow_textures({std::begin(kShadowAirTextures), std::end(kShadowAirTextures)},
                                         {std::begin(kShadowSolidTextures), std::end(kShadowSolidTextures)},
                                         {}); // caves go by the zones below
            frontend.set_shadow_cave_zones({std::begin(kShadowCaveZones), std::end(kShadowCaveZones)});
            frontend.set_shadow_haze_textures({std::begin(kShadowHazeTextures), std::end(kShadowHazeTextures)});
            frontend.set_shadow_zone_suns(shadow_zone_suns());
            frontend.set_shadow_zones({std::begin(kShadowZoneNames), std::end(kShadowZoneNames)}, shadow_zone_textures());
            frontend.set_hud(hud_size);
            frontend.set_widescreen(widescreen);
            frontend.set_smaa(smaa);
            frontend.set_fps_counter(fps_counter);
            const char *shadow_env = std::getenv("MHF_SHADOW"); // MHF_SHADOW=1 turns them on as --projected-shadows does
            frontend.set_shadows(projected_shadows || (shadow_env != nullptr && shadow_env[0] != '0'), whole_map_shadows, shadow_quality,
                                 shadow_darkness);
            // The horn's songs over the quest HUD, read from the game a few times a second (horn_songs.hpp). The
            // in-game menu turns them on and off, so they are read even while off.
            g_gathering.input_blocked = [&frontend] { return frontend.game_input_blocked(); };
            frontend.offer_songs(horn_songs, mhf::overlay::parse_song_spot(horn_songs_place).value_or(mhf::overlay::SongSpot{}));
            // The sharpness gauge (sharpness.hpp), read with them; the Game tab turns it on and off.
            g_sharpness_gauge = sharpness_gauge;
            if (g_damage.mapped()) {
                for (auto &option : g_damage.options()) {
                    option.opengl_only = true; // shown over the quest HUD, which only the OpenGL renderer finds
                    frontend.add_game_option(std::move(option));
                }
            }
            extra = [&frontend, rt = &runtime, songs = mhf::mhfu::HornSongs{}, read_at = std::uint64_t{0},
                     previous = std::move(extra)]() mutable {
                const std::uint64_t now = rt->now_us();
                const bool refresh = now < read_at || now - read_at >= 50'000;
                if (refresh) {
                    read_at = now;
                    frontend.set_song_panel(songs.read(*rt));
                    frontend.set_sharpness(g_sharpness_gauge ? mhf::mhfu::SharpnessGaugeReader{}.read(*rt) : std::nullopt);
                    auto sprites = g_gathering.sprites(*rt);
                    auto text = sprites.empty() ? g_gathering.hint(*rt) : std::string{};
                    g_damage.set_hints(std::move(text), std::move(sprites));
                }
                if (refresh || g_damage.due(now)) g_damage.refresh(frontend, *rt, now);
                if (previous) previous();
            };
            if (region::mh_gathering_probe && region::mh_gathering_interact) {
                frontend.add_game_option({"gatheringAssistance", "Gathering assistance",
                    "Shows nearby targets; Circle selects a usable pickaxe or bug net.",
                    false, g_gathering.indicators && g_gathering.automatic_tools ? 1 : 0, 0, 1, 1, "",
                    [&load_gathering_icons](int v) {
                        if (v != 0) load_gathering_icons();
                        g_gathering.indicators = g_gathering.automatic_tools = v != 0;
                    }, {}, true}); // its signs are shown over the quest HUD, which only the OpenGL renderer finds
            }
            if (region::mh_gathering_probe && region::mh_gathering_interact && region::mh_pad_pressed) {
                frontend.add_game_option({"holdToGather", "Hold to gather",
                    "Holding Circle keeps gathering, carving or mining until the spot is used up.", false,
                    g_gathering.hold_to_gather ? 1 : 0, 0, 1, 1, "",
                    [](int v) { g_gathering.hold_to_gather = v != 0; }});
            }
            // The enhancements the in-game menu changes while playing; the launcher keeps what is chosen there.
            const auto percent = [](float speed) { return static_cast<int>(std::lround(speed * 100.0f)); };
            if (kTrueWeaponValuesMapped && !kFucomplete) {
                frontend.add_game_option({"trueWeaponValues", "Show true weapon values",
                                          "Displays attack and element without the game's display multipliers.", false,
                                          g_true_weapon_values ? 1 : 0, 0, 1, 1, "",
                                          [](int v) { g_true_weapon_values = v != 0; }});
            }
            if (mhf::mhfu::SharpnessGaugeReader::mapped()) {
                frontend.add_game_option({"sharpnessGauge", "Sharpness gauge",
                                          "Shows how much of the sharpness colour is left, on the blade, in steps of 5%.", false,
                                          g_sharpness_gauge ? 1 : 0, 0, 1, 1, "", [](int v) { g_sharpness_gauge = v != 0; },
                                          {}, true}); // drawn by the OpenGL renderer (LiveSettings::sharpness_left)
            }
            if (mhf::mhfu::weapon_tree_mapped()) {
                mhf::mhfu::attach_weapon_tree(runtime, options.memstick_root / "MHForever" / "weapon-tree",
                                              [] { return g_true_weapon_values.load(); }, weapon_tree);
                frontend.add_game_option({"weaponTree", "Smithy: weapon tree",
                                          "Create Weapon shows a class's weapons as a tree; Improve Weapon, what one weapon comes from and improves into.",
                                          false, static_cast<int>(weapon_tree), 0, 2, 1, "",
                                          [](int v) { mhf::mhfu::set_weapon_tree(static_cast<mhf::mhfu::WeaponTreeMode>(v)); },
                                          {{0, "Off"}, {1, "Discovered only"}, {2, "Show all"}}});
            }
            if (mhf::mhfu::loadouts_mapped()) {
                // The names the sets show come from the game's menu text in DATA.BIN, read when first needed.
                const std::filesystem::path iso_path = options.disc_image;
                const std::string exe_path = exe;
                const int language = options.system_language;
                mhf::mhfu::attach_loadouts(runtime, options.memstick_root / "MHForever" / "loadouts",
                    [iso_path, exe_path, language]() { return read_menu_text(iso_path, exe_path, language); }, loadouts);
                frontend.add_game_option({"loadouts", "Item and equipment sets",
                                          "SELECT in an item box's menu: item sets for the pouch, names and five pages for the equipment sets.",
                                          false, loadouts ? 1 : 0, 0, 1, 1, "",
                                          [](int v) { mhf::mhfu::set_loadouts(v != 0); }});
            }
            if (kFastTransitionsMapped) {
                frontend.add_game_option({"fastTransitions", "Fast transitions",
                                          "Shortens the black and loading screens in the village, the farm, the offline hall and solo quests.",
                                          false, g_fast_transitions ? 1 : 0, 0, 1, 1, "",
                                          [](int v) { g_fast_transitions = v != 0; }});
            }
            if (mhf::mhfu::kQuestReturnMapped) {
                frontend.add_game_option({"questReturn", "Return from Quest",
                                          "Once a solo quest is done, the Start menu's last entry goes to the rewards without the wait.",
                                          false, quest_return ? 1 : 0, 0, 1, 1, "",
                                          [](int v) { mhf::mhfu::set_quest_return(v != 0); }});
            }
            if (mhf::mhfu::kKeyQuestsMapped) {
                frontend.add_game_option({"keyQuests", "Key quest labels",
                                          "The quest counters mark the key quests on their cards.",
                                          false, key_quests ? 1 : 0, 0, 1, 1, "",
                                          [](int v) { mhf::mhfu::set_key_quests(v != 0); }});
            }
            if (!options.adhoc_server.empty()) {
                frontend.offer_hall_chat(hall_chat);
                frontend.add_game_option({"hallChat", "Hall chat",
                                          "Write to the hunters of your online hall with the T key, or from the Online tab. Their messages show in the corner.",
                                          false, hall_chat ? 1 : 0, 0, 1, 1, "",
                                          [&frontend](int v) { frontend.offer_hall_chat(v != 0); }});
            }
            frontend.add_game_option({"fastSupplyBox", "Fast supply box",
                                      "Shortens the delay between items taken from the supply box.",
                                      false, g_fast_supply_box ? 1 : 0, 0, 1, 1, "",
                                      [](int v) { g_fast_supply_box = v != 0; }});
            {
                frontend.add_game_option({"analogCamera", "Analog camera",
                                          "The right stick turns and tilts the camera in proportion to how far it is pushed.",
                                          false, g_analog_camera ? 1 : 0, 0, 1, 1, "",
                                          [](int v) { g_analog_camera = v != 0; }});
                frontend.add_game_option({"analogCameraTurnSpeed", "Camera turn speed", "100% matches the D-pad.", true,
                                          percent(g_turn_speed), 50, 200, 10, "analogCamera",
                                          [](int v) { g_turn_speed = static_cast<float>(v) / 100.0f; }});
                frontend.add_game_option({"analogCameraTiltSpeed", "Camera tilt speed",
                                          "Tilt speed at full stick deflection.",
                                          true, percent(g_tilt_speed), 50, 200, 10, "analogCamera",
                                          [](int v) { g_tilt_speed = static_cast<float>(v) / 100.0f; }});
#if defined(__ANDROID__) // a finger's drag arrives as the mouse's motion (platforms/android/touch_pad.cpp)
                constexpr const char *kDragCamera = "Touch camera", *kDragSpeed = "Touch sensitivity";
                constexpr const char *kDragCameraDetail = "Dragging on the right side controls the camera and bow and bowgun aiming.";
                constexpr const char *kDragSpeedDetail = "Camera sensitivity to dragging.";
#else
                constexpr const char *kDragCamera = "Mouse camera", *kDragSpeed = "Mouse sensitivity";
                constexpr const char *kDragCameraDetail = "The mouse controls the camera and bow and bowgun aiming. Press Esc to release the mouse.";
                constexpr const char *kDragSpeedDetail = "Camera sensitivity to mouse movement.";
#endif
                frontend.add_game_option({"mouseCamera", kDragCamera, kDragCameraDetail, false,
                                          g_mouse_camera ? 1 : 0, 0, 1, 1, "analogCamera",
                                          [](int v) { g_mouse_camera = v != 0; }});
                frontend.add_game_option({"mouseCameraSpeed", kDragSpeed, kDragSpeedDetail,
                                          true, percent(g_mouse_speed), 25, 300, 25, "mouseCamera",
                                          [](int v) { g_mouse_speed = static_cast<float>(v) / 100.0f; }});
                // The mouse is held in the window while it moves the camera: both switches on.
                frontend.set_mouse_look([] { return g_analog_camera.load() && g_mouse_camera.load(); });
            }
            if (!actions.empty()) {
                frontend.set_actions(mhf::host::game_actions("mhfu"), actions, [rt = &runtime] { return mhf::mhfu::action_state(*rt); });
            }
            // Widescreen: the shape the frontend works out from the window reaches the game's camera at every poll.
            extra = [rt = &runtime, fe = &frontend, previous = std::move(extra)]() {
                keep_camera_aspect(*rt, fe->game_aspect());
                if (previous) previous();
            };
            frontend.attach(runtime, extra);
        } else if (window) {
            // A player asked for a window: never keep running invisibly.
            std::fprintf(stderr, "error: the game window could not be opened (see the messages above)\n");
            return 3;
        } else if (extra) {
            runtime.kernel_host_poll(extra);
        }
#else
        (void)texture_filter;
        (void)smaa;
        (void)fps_counter;
        (void)keyboard; // only the windowed frontend maps the keyboard and the controller
        (void)controller;
        (void)actions;
        (void)controls_file;
        (void)friends_file;
        (void)friend_actions_file;
        (void)horn_songs;
        (void)horn_songs_place;
        (void)sharpness_gauge;
        if (window) std::fprintf(stderr, "[mhfu] built without the SDL frontend; running headless\n");
        if (extra) runtime.kernel_host_poll(extra);
#endif
        const auto achievements = mhf::psp::start_achievements(runtime, options.disc_image, achievement_notice);
        return runtime.run(*programs[0], "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN");
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
