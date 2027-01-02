#include "action_state.hpp"

#include "../../shared/hunter_state.hpp"
#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

namespace mhf::mhfu {

host::ActionState action_state(psp::Runtime &rt) {
    namespace region = psp::generated::mhfu_region_data;
    if constexpr (region::mh_game_sys && region::mh_player_manager && region::mh_cockpit && region::mh_farm_control &&
                  region::mh_blademaster_weapons && region::mh_wiki_gun_weapons && region::mh_weapon_model_classes) {
        return shared::hunter_state(rt, {.game_sys = *region::mh_game_sys,
                                         .player_manager = *region::mh_player_manager,
                                         .cockpit = *region::mh_cockpit,
                                         .farm_control = *region::mh_farm_control,
                                         .blade_weapons = *region::mh_blademaster_weapons,
                                         .gun_weapons = *region::mh_wiki_gun_weapons,
                                         .model_classes = *region::mh_weapon_model_classes,
                                         .weapon_classes = 11,
                                         .cockpit_menu = 0x604,
                                         .box_flags = 0x614,
                                         .stage_manager = region::mh_stage_manager.value_or(0),
                                         .results_steps = 0x24,
                                         .kitchen = region::mh_kitchen_ptr.value_or(0)});
    } else {
        return {};
    }
}

} // namespace mhf::mhfu
