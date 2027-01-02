// Tests the region maps in games/mhfu/regions (identification data in the repository, no game data): every map parses,
// every release maps the data entries of --true-weapon-values for each of its languages, a map's per-language format
// entries never share an address (the game program writes only where the loaded language's format is), and every map
// declares every language's names, so the game program builds for every release. Every map also lists the functions
// games/mhfu/tools/prepare.py hooks (mhf_recomp stops when a hooked name is missing) and every instruction patch the
// game program switches on, each one readable, and the wiki's tables.

#include "emitter.hpp"
#include "mini_toml.hpp"

#include "check.hpp"

#include <filesystem>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using mhf::psp::recomp::RegionData;
using mhf::psp::recomp::region_data_entries;

std::vector<std::string> element_value_zero_entries(std::initializer_list<const char *> languages) {
    std::vector<std::string> names;
    for (const char *language : languages) {
        names.push_back(std::string("mh_element_value_format_zero_") + language);
        names.push_back(std::string("mh_dual_element_value_zero_") + language);
    }
    return names;
}

RegionData entries_for(const std::string &disc_id) {
    return region_data_entries(fs::path(MHF_MHFU_REGIONS_DIR) / disc_id / "symbols.toml");
}

// The release maps the multipliers and both formats of each of its languages, at different addresses, and declares
// every language's names.
void check_release(const std::string &disc_id, const std::vector<std::string> &own,
                   const std::vector<std::string> &all, bool camera_mapped = true) {
    const RegionData entries = entries_for(disc_id);
    MHF_CHECK(entries.contains("mh_attack_display_multipliers") &&
              entries.at("mh_attack_display_multipliers").has_value());
    std::set<std::uint32_t> addresses;
    for (const auto &name : own) {
        MHF_CHECK(entries.contains(name) && entries.at(name).has_value());
        if (entries.contains(name) && entries.at(name)) addresses.insert(*entries.at(name));
    }
    MHF_CHECK(addresses.size() == own.size());
    for (const auto &name : all) MHF_CHECK(entries.contains(name));
    MHF_CHECK(entries.contains("mh_overlay_region_bases") && entries.at("mh_overlay_region_bases").has_value());

    // Gathering shares host logic across the stock releases and FUComplete.
    for (const char *name : {"mh_gathering_probe", "mh_gathering_interact", "mh_inventory_slot",
                             "mh_gathering_dynamic_nodes", "mh_stage_manager", "mh_stage_gathering_nodes",
                             "mh_gathering_hud_file", "mh_gathering_items_file"}) {
        MHF_CHECK(entries.contains(name));
        if (entries.contains(name)) MHF_CHECK(entries.at(name).has_value());
    }

    // Every release has a wiki (docs/17-wiki.md): a menu text, the tables, the quests, and the item icons in the
    // gathering's atlas.
    std::size_t texts = 0;
    for (const char *language : {"en", "fr", "de", "it", "es", "ja"}) {
        const auto name = std::string("mh_wiki_text_") + language;
        if (entries.contains(name) && entries.at(name)) ++texts;
    }
    MHF_CHECK(texts > 0);
    for (const char *name : {"mh_wiki_items", "mh_wiki_blade_weapons", "mh_wiki_armor", "mh_wiki_skill_activations",
                             "mh_wiki_lobby_overlay_file", "mh_wiki_farm_overlay_file", "mh_wiki_game_overlay_file", "mh_wiki_monster_parts", "mh_wiki_drop_rows",
                             "mh_wiki_carve_lists", "mh_wiki_quest_files_first", "mh_wiki_quest_data_first",
                             "mh_wiki_quest_key", "mh_wiki_item_icon_file"}) {
        MHF_CHECK(entries.contains(name));
        if (entries.contains(name)) MHF_CHECK(entries.at(name).has_value());
    }
    if (entries.contains("mh_wiki_item_icon_file") && entries.at("mh_wiki_item_icon_file"))
        MHF_CHECK(entries.at("mh_wiki_item_icon_file") == entries.at("mh_gathering_items_file"));

    const fs::path map_path = fs::path(MHF_MHFU_REGIONS_DIR) / disc_id / "symbols.toml";
    const auto map = mhf::psp::recomp::toml::parse_file(map_path);
    const auto functions = map.tables.find("functions");
    MHF_CHECK(functions != map.tables.end());
    if (functions != map.tables.end()) {
        for (const char *hooked :
             {"mh_overlay_prepare", "mh_supply_box_update", "mh_smithy_create_list_update",
              "mh_smithy_improve_list_update", "mh_smithy_panel_draw", "mh_smithy_model_update", "mh_draw_wait"}) {
            MHF_CHECK(mhf::psp::recomp::toml::get(functions->second, hooked).has_value());
        }
    }
    // --smithy-browse and --smithy-layout: their nine patches, all in the village overlay, the two Info functions and
    // the layout tables. --analog-camera: its four call patches, in the camera's d-pad code in the executable (not
    // mapped for every release: then none). Widescreen: its three call patches where a camera is set up and where it
    // makes its culling planes, in every release.
    // Hold to gather: the call patch after the game reads the pad, and the word it then changes, come together (not
    // mapped for every release: then neither).
    // Patches must be inside the named overlay's code. Several unrelated
    // overlays can occupy these addresses, and the two regions load separately.
    const auto overlays = mhf::psp::recomp::toml::parse_file(map_path.parent_path() / "overlays.toml");
    const auto in_overlay = [&](const char *name, std::uint32_t address) {
        for (const auto &row : overlays.table_arrays.at("overlay")) {
            if (row.at("name") != name) continue;
            const auto base = mhf::psp::recomp::toml::to_integer(row.at("load_address")) + 64u; // MWo3 header
            const auto size = mhf::psp::recomp::toml::to_integer(row.at("text_size"));
            return address % 4 == 0 && base <= address && address < base + size;
        }
        return false;
    };
    std::set<std::string> damage_patches;
    std::set<std::uint32_t> damage_addresses;
    bool pad_updated = false, key_quest_title = false;
    std::set<std::string> smithy_patches, camera_patches, aspect_patches, gathering_patches, hall_patches, box_patches, tree_patches, return_patches, helmet_patches, result_patches;
    for (const auto &p : mhf::psp::recomp::region_patches(map_path)) {
        if (p.patch.name.starts_with("mh_smithy_")) {
            MHF_CHECK(p.module == "lobby_task.ovl");
            smithy_patches.insert(p.patch.name);
        } else if (p.patch.name.starts_with("mh_damage_")) {
            MHF_CHECK(p.module == "game_task.ovl" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            MHF_CHECK(in_overlay("game_task.ovl", p.address));
            MHF_CHECK(damage_addresses.insert(p.address).second);
            damage_patches.insert(p.patch.name);
        } else if (p.patch.name == "mh_pad_updated") {
            MHF_CHECK(p.module == "executable" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            pad_updated = true;
        } else if (p.patch.name.starts_with("mh_hall_") || p.patch.name.starts_with("mh_equip_swap_") ||
                   p.patch.name.starts_with("mh_lobby_") || p.patch.name == "mh_model_slots_copy" ||
                   p.patch.name == "mh_player_fix_vram_end") {
            // --hall-change-equipment and --hall-felyne-meal.
            MHF_CHECK(p.module == "lobby_task.ovl" || p.module == "executable");
            hall_patches.insert(p.patch.name);
        } else if (p.patch.name.starts_with("mh_box_")) {
            // --loadouts: the item box's top menu and its guide.
            MHF_CHECK(p.module == "lobby_task.ovl" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            box_patches.insert(p.patch.name);
        } else if (p.patch.name.starts_with("mh_weapon_tree_")) {
            // --weapon-tree: the smithy's task and its drawing.
            MHF_CHECK(p.module == "lobby_task.ovl" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            tree_patches.insert(p.patch.name);
        } else if (p.patch.name == "mh_key_quest_title") {
            MHF_CHECK(p.module == "lobby_task.ovl" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            key_quest_title = true;
        } else if (p.patch.name.starts_with("mh_quest_return_")) {
            // --quest-return: the countdown and the quest's Start menu.
            MHF_CHECK(p.module == "executable" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            return_patches.insert(p.patch.name);
        } else if (p.patch.name.starts_with("mh_head_")) {
            // --hide-helmet: where the game takes the model of the hunter's head.
            MHF_CHECK(p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            MHF_CHECK(p.module == "executable" || (p.module == "lobby_task.ovl" && in_overlay("lobby_task.ovl", p.address)));
            helmet_patches.insert(p.patch.name);
        } else if (p.patch.name.starts_with("mh_result_")) {
            // --send-all-to-box: the results screen, in the program itself (quests and the village show the same one).
            MHF_CHECK(p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call && p.module == "executable");
            result_patches.insert(p.patch.name);
        } else if (p.patch.name.starts_with("mh_give_rarity_")) {
            // --give-any-item: every game's maps are checked by games/shared/tests/test_give_any_item_maps.cpp.
        } else if (p.patch.name.starts_with("mh_gathering_")) {
            MHF_CHECK(p.module == "executable" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            gathering_patches.insert(p.patch.name);
        } else {
            MHF_CHECK(p.module == "executable" && p.patch.kind == mhf::psp::recomp::InstructionPatch::Kind::Call);
            (p.patch.name.starts_with("mh_camera_aspect_") ? aspect_patches : camera_patches).insert(p.patch.name);
        }
    }
    MHF_CHECK(key_quest_title && entries.contains("mh_key_quest_print") && entries.at("mh_key_quest_print").has_value());
    MHF_CHECK(entries.at("mh_key_quest_language_sys").has_value() == entries.at("mh_key_quest_language_offset").has_value());
    MHF_CHECK(return_patches ==
              std::set<std::string>({"mh_quest_return_countdown", "mh_quest_return_menu_draw", "mh_quest_return_menu_input"}));
    MHF_CHECK(entries.contains("mh_quest_return_timer_offset") && entries.at("mh_quest_return_timer_offset").has_value());
    MHF_CHECK(helmet_patches ==
              std::set<std::string>({"mh_head_model_of_slot", "mh_head_model_of_player", "mh_head_model_of_piece", "mh_head_flag_load",
                                     "mh_head_flag_parts", "mh_head_flag_effects", "mh_head_flag_swap_a", "mh_head_flag_swap_b",
                                     "mh_head_flag_swap_c", "mh_head_flag_swap_d"}));
    MHF_CHECK(result_patches == std::set<std::string>({"mh_result_buttons", "mh_result_drawn"}));
    MHF_CHECK(gathering_patches == std::set<std::string>{"mh_gathering_prompt_update"});
    MHF_CHECK(box_patches.empty() ||
              box_patches == std::set<std::string>({"mh_box_buttons", "mh_box_draw", "mh_box_menu_buttons", "mh_box_guide_frame", "mh_box_guide_lines", "mh_box_menu_drawn"}));
    MHF_CHECK(tree_patches.empty() ||
              tree_patches == std::set<std::string>({"mh_weapon_tree_smithy", "mh_weapon_tree_draw", "mh_weapon_tree_draw_over"}));
    // Its patches come with its addresses.
    std::size_t tree_entries = 0;
    for (const auto &[name, value] : entries)
        if (name.starts_with("mh_weapon_tree_") && value.has_value()) ++tree_entries;
    MHF_CHECK(tree_entries == (tree_patches.empty() ? 0 : 36));
    MHF_CHECK(damage_patches == std::set<std::string>({"mh_damage_contact", "mh_damage_write"}));
    for (const char *name : {"mh_damage_camera", "mh_damage_hit_return", "mh_damage_monsters"})
        MHF_CHECK(entries.contains(name) && entries.at(name).value_or(0) != 0);
    MHF_CHECK(entries.contains("mh_damage_poison_reg") && entries.at("mh_damage_poison_reg") == 0u);
    if (entries.contains("mh_damage_hit_return"))
        MHF_CHECK(in_overlay("game_sub.ovl", entries.at("mh_damage_hit_return").value_or(0) - 8u));
    MHF_CHECK(entries.contains("mh_pad_pressed"));
    MHF_CHECK(pad_updated == (entries.contains("mh_pad_pressed") && entries.at("mh_pad_pressed").has_value()));
    MHF_CHECK(smithy_patches.size() == 9);
    MHF_CHECK(hall_patches.empty() || hall_patches.size() == 39); // all of them, or none for a release not mapped yet
    MHF_CHECK(camera_patches == (camera_mapped ? std::set<std::string>({"mh_camera_buttons_copied",
                                                                        "mh_camera_tilt_preset_chosen",
                                                                        "mh_camera_turn_buttons_test",
                                                                        "mh_camera_turn_amount_chosen"})
                                               : std::set<std::string>{}));
    MHF_CHECK(aspect_patches ==
              std::set<std::string>({"mh_camera_aspect_made", "mh_camera_aspect_reset", "mh_camera_aspect_culling"}));
    for (const char *table : {"mh_smithy_panel_layout", "mh_smithy_side_layout", "mh_smithy_question_box",
                              "mh_smithy_skill_info_hint", "mh_smithy_model_scissor", "mh_smithy_panel_draw_entry",
                              "mh_pad_input", "mh_draw_done"}) {
        MHF_CHECK(entries.contains(table) && entries.at(table).has_value());
    }
    // --fast-transitions: its four addresses come together.
    std::size_t transition_entries = 0;
    for (const char *name : {"mh_frame_started", "mh_frame_vblanks", "mh_fade_task", "mh_file_system"}) {
        if (entries.contains(name) && entries.at(name).has_value()) ++transition_entries;
    }
    MHF_CHECK(transition_entries == 0 || transition_entries == 4);
    // --loadouts: its addresses come together too.
    std::size_t loadout_entries = 0;
    for (const char *name : {"mh_item_box_size", "mh_menu_sprite_draw", "mh_box_guide_frames", "mh_box_guide_format", "mh_ui_sound",
                             "mh_sound_manager"}) {
        if (entries.contains(name) && entries.at(name).has_value()) ++loadout_entries;
    }
    MHF_CHECK(loadout_entries == 0 || loadout_entries == 6);
    MHF_CHECK(entries.contains("mh_smithy_create_info_setup") && entries.at("mh_smithy_create_info_setup").has_value());
    MHF_CHECK(entries.contains("mh_smithy_improve_info_setup") && entries.at("mh_smithy_improve_info_setup").has_value());
}

} // namespace

int main() {
    const auto european = element_value_zero_entries({"en", "fr", "de", "es", "it"});
    const auto japanese = element_value_zero_entries({"ja"});
    const auto all = element_value_zero_entries({"en", "fr", "de", "es", "it", "ja"});

    check_release("ULES01213", european, all);
    check_release("ULUS10391", european, all);
    check_release("ULJM05500", japanese, all);
    // FUComplete keeps the Japanese layout: the same map, plus the words it rewrites at run time ([guards]). The analog
    // camera too: FUComplete rewrites a word of the camera function the call patches are in, which then runs in the
    // interpreter, and the interpreter runs call patches as recompiled code does.
    check_release("ULJM05500-FUC", japanese, all);
    {
        const fs::path fuc = fs::path(MHF_MHFU_REGIONS_DIR) / "ULJM05500-FUC" / "symbols.toml";
        std::set<std::string> modules;
        for (const auto &g : mhf::psp::recomp::region_guards(fuc)) modules.insert(g.module);
        MHF_CHECK(modules == std::set<std::string>({"executable", "arcade_task.ovl", "game_task.ovl", "lobby_task.ovl",
                                                    "option_task.ovl"}));
        MHF_CHECK(mhf::psp::recomp::region_guards(fs::path(MHF_MHFU_REGIONS_DIR) / "ULJM05500" / "symbols.toml").empty());
    }

    return mhf::test::finish("mhfu_region_maps");
}
