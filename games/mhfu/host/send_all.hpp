#pragma once

// --send-all-to-box: on the screen that shows what was won (a quest's rewards, the Felynes', the Pokke Farm's harvest),
// SELECT sends everything to the Item Box at once (docs/06-mhfu-module.md section 9).

#include "game_ui.hpp"

namespace mhf::mhfu {

inline constexpr bool kSendAllMapped = [] {
    namespace region = psp::generated::mhfu_region_data;
    return kGameUiMapped && region::mh_game_sys && region::mh_box_add && region::mh_result_item_taken && region::mh_ui_sound &&
           region::mh_sound_manager && region::mh_menu_sprite_draw;
}();

void attach_send_all(psp::Runtime &runtime, bool on);
void set_send_all(bool on); // the in-game menu changes it while playing

} // namespace mhf::mhfu
