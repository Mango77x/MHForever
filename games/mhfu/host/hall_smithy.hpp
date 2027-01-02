#pragma once

// --hall-smithy: the Felyne of the Gathering Hall opens the village's smithy (docs/06-mhfu-module.md section 9).

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

#include <cstdint>
#include <filesystem>

namespace psprecomp {
class GuestMemory;
struct AllegrexContext;
} // namespace psprecomp

namespace mhf::psp {
class Runtime;
}

namespace mhf::mhfu {

inline constexpr bool kHallSmithyMapped =
    psp::generated::mhfu_region_data::mh_text_manager_ptr.has_value() &&
    psp::generated::mhfu_region_data::mh_hall_smithy_model_free.has_value() &&
    psp::generated::mhfu_region_data::mh_hall_smithy_window.has_value() &&
    psp::generated::mhfu_region_data::mh_hall_smithy_face.has_value() &&
    psp::generated::mhfu_region_data::mh_hall_smithy_focus_ptr.has_value() &&
    psp::generated::mhfu_region_data::mh_hall_smithy_focus_end.has_value();

using LocalPlayer = std::uint32_t (*)(const psprecomp::GuestMemory &);

// `folder` keeps which hunters have heard the Felyne's own words, one empty file each.
void set_hall_smithy(std::filesystem::path folder, LocalPlayer local_player);
// Each frame in the village and the hall (mh_lobby_peers_update).
void hall_smithy_update(psp::Runtime &rt, const psprecomp::AllegrexContext &ctx);

} // namespace mhf::mhfu
