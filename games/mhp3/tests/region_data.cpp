// SPDX-License-Identifier: GPL-3.0-or-later
// Read only the public region metadata. No disc, extracted overlays or save needed.
#include "emitter.hpp"
#include <filesystem>
#include <string_view>
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    using namespace mhf::psp::recomp;
    auto entries = region_data_entries(argv[1]);
    // Stand in for the sites found only during local preparation.
    if (entries.at("mh_damage_online_return") != 0) return 5;
    entries["mh_damage_online_return"] = entries.at("mh_damage_return_pc").value() - 90u*4;
    if (entries.at("mh_damage_poison_tick") != 0) return 6;
    entries["mh_damage_poison_tick"] = entries.at("mh_damage_observe").value() + 4;
    const auto patches = region_patches(argv[1]);
    bool begin = false, finish = false;
    for (const auto &patch : patches) {
        if (!patch.patch.name.starts_with("mh_p3_")) continue;
        if (patch.patch.kind != InstructionPatch::Kind::Call || patch.address % 4 != 0) return 3;
        if (patch.patch.name == "mh_p3_begin") begin = patch.module == "game_task.ovl";
        if (patch.patch.name == "mh_p3_number")
            finish = patch.module == "game_task.ovl" && patch.address == entries.at("mh_damage_observe");
    }
    if (!(begin && finish)) return 4;
    std::filesystem::create_directories(argv[2]);
    emit_region_data("mhp3", entries, argv[2]);
}
