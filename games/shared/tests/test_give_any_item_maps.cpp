// --give-any-item (games/shared/give_any_item.hpp): every release of the PSP games names both rarity comparisons, the
// giver's in the executable and the receiver's in the quest overlay's code; the option makes every rarity the lowest there.

#include "emitter.hpp"
#include "../give_any_item.hpp"
#include "check.hpp"
#include "mini_toml.hpp"

#include <filesystem>
#include <map>
#include <string>

namespace {

namespace fs = std::filesystem;
using mhf::psp::recomp::InstructionPatch;
using mhf::psp::recomp::RegionPatch;
namespace toml = mhf::psp::recomp::toml;

std::map<std::string, RegionPatch> give_patches(const fs::path &map) {
    std::map<std::string, RegionPatch> found;
    for (const auto &p : mhf::psp::recomp::region_patches(map))
        if (p.patch.name.starts_with("mh_give_rarity_")) found.emplace(p.patch.name, p);
    return found;
}

bool is_hook(const RegionPatch &p) {
    return p.address % 4 == 0 && p.patch.kind == InstructionPatch::Kind::Call;
}

// Only Freedom Unite's maps list their overlays; for the others mhf_recomp checks the address when it makes the code.
bool in_quest_code(const fs::path &region, std::uint32_t address) {
    if (!fs::is_regular_file(region / "overlays.toml")) return true;
    const auto overlays = toml::parse_file(region / "overlays.toml");
    for (const auto &row : overlays.table_arrays.at("overlay")) {
        if (row.at("name") != "game_task.ovl") continue;
        const auto start = toml::to_integer(row.at("load_address"));
        return start <= address && address < start + toml::to_integer(row.at("text_size"));
    }
    return false;
}

void check_release(const fs::path &region) {
    const auto patches = give_patches(region / "symbols.toml");
    const bool both = patches.size() == 2 && patches.contains("mh_give_rarity_giver") && patches.contains("mh_give_rarity_receiver");
    if (!both) std::fprintf(stderr, "%s does not name both comparisons\n", region.string().c_str());
    MHF_CHECK(both);
    if (!both) return;
    const RegionPatch &giver = patches.at("mh_give_rarity_giver"), &receiver = patches.at("mh_give_rarity_receiver");
    MHF_CHECK(is_hook(giver) && giver.module == "executable");
    MHF_CHECK(is_hook(receiver) && receiver.module == "game_task.ovl" && in_quest_code(region, receiver.address));
}

// The option can be turned on and off while the game runs, and touches only the register with the rarity.
void check_switch() {
    constexpr std::uint32_t kRarity7 = 6, kOther = 1234;
    mhf::psp::Runtime rt{mhf::psp::RuntimeOptions{}};
    for (const bool on : {false, true, false}) {
        mhf::psp::Context ctx{};
        ctx.set_gpr(2, kRarity7);
        ctx.set_gpr(3, kOther);
        mhf::shared::g_give_any_item = on;
        mhf::shared::on_give_rarity_compared<mhf::shared::kFreedomRarityRegister>(rt, ctx);
        MHF_CHECK(ctx.gpr[2] == (on ? 0u : kRarity7) && ctx.gpr[3] == kOther);
    }
}

} // namespace

int main() {
    check_switch();
    for (const char *game : {"mhfu", "mhf1", "mhf2", "mhp3"}) {
        int releases = 0;
        for (const auto &region : fs::directory_iterator(fs::path(MHF_GAMES_DIR) / game / "regions")) {
            if (!fs::is_regular_file(region.path() / "symbols.toml")) continue; // an edition that runs on another's program
            check_release(region.path());
            ++releases;
        }
        MHF_CHECK(releases > 0);
    }
    return mhf::test::finish("give_any_item_maps");
}
