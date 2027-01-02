#include "wiki.hpp"

#include "data_bin.hpp"
#include "iso9660.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace mhf::mhf2::wiki {
namespace {

std::vector<std::uint8_t> read_whole(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() <= 0 || file.tellg() > 64 * 1024 * 1024) throw std::runtime_error("cannot read the executable");
    std::vector<std::uint8_t> out(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size())))
        throw std::runtime_error("cannot read the executable");
    return out;
}

} // namespace

mhfu::wiki::Format format() {
    mhfu::wiki::Format f;
    f.game = "mhf2", f.schema = kSchemaVersion;
    f.monster_size = 448;
    f.items = 960, f.blades = 601, f.guns = 171, f.gun_size = 24, f.gun_element = 0x10;
    f.armor = {327, 311, 305, 303, 312};
    f.armor_size = 32, f.armor_flags = 2, f.armor_price = 4, f.armor_skills = 22;
    f.decorations = 122, f.decoration_recipes = 121;
    f.recipes = {317, 315, 309, 307, 315, 203, 151};
    f.recipe_size = 24, f.upgrade_size = 24, f.upgrade_materials = 3;
    f.combos = 158, f.combo_record_size = 8;
    f.monsters = 78, f.sharpness_colours = 6, f.activation_size = 16;
    f.text_monsters = 93, f.text_monsters_full = 171, f.monsters_full = 73;
    f.text_skill_trees = 971, f.skill_trees = 77, f.text_skills = 742, f.skills = 188;
    f.text_notes = 632, f.notes = 54;
    f.text_weapon_classes = 314, f.text_elements = 429, f.text_status = 434;
    f.maps = {{1, 25, 699}};
    f.drop_monsters = 77, f.drop_row_size = 40, f.carve_columns = 5, f.reward_columns = 5;
    // Read by game_sub's 0x09A895A8: a trip's base tier (1, 3, 5 or 8), then one less to two more by chance.
    f.trenya_destinations = 6, f.trenya_tiers = 11, f.trenya_trips = {0, 2, 4, 7};
    f.bug_record_size = 6, f.bug_weight = 2, f.bug_weights = 3; // u16 item, u8 weights[3], u8 quantity
    f.quest_header = 4, f.quest_monsters = 0x18, f.quest_column = 0x34, f.quest_magic = "MHP2";
    return f;
}

int extract_file(const std::filesystem::path &iso_path, const std::filesystem::path &executable, const std::filesystem::path &out,
                 const Layout &layout, const std::string &disc_id, decltype(Input::encode_png) encode_png) {
    try {
        auto exe = read_whole(executable);
        const auto tables = mhfu::find_substitution_table_candidates(exe);
        const mhfu::wiki::ElfImage image(std::move(exe));
        psp::IsoImage iso(iso_path);
        const auto entry = iso.find("/PSP_GAME/USRDIR/DATA.BIN");
        if (!entry) throw std::runtime_error("DATA.BIN is not on the disc");
        const auto data = mhfu::DataBin::open([&](std::uint64_t offset, std::size_t size) { return iso.read_file(*entry, offset, size); },
                                              entry->size, tables);
        if (!data) throw std::runtime_error("DATA.BIN could not be opened");
        Input input;
        input.disc_id = disc_id;
        input.encode_png = std::move(encode_png);
        input.read = [&](std::uint32_t address, std::span<std::uint8_t> bytes) { return image.read(address, bytes); };
        input.file = [&](std::uint32_t id) {
            if (id >= data->files().size() || data->files()[id].size > 16u * 1024 * 1024) return std::vector<std::uint8_t>{};
            return data->read(id);
        };
        const auto result = mhfu::wiki::extract(input, layout);
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        auto partial = out;
        partial += ".part";
        {
            std::ofstream o(partial, std::ios::binary | std::ios::trunc);
            o.write(result.json.data(), static_cast<std::streamsize>(result.json.size()));
            o.close(); // the last of it may still be in the stream's buffer
            if (!o) throw std::runtime_error("cannot write the file");
        }
        std::filesystem::rename(partial, out); // all or nothing: the launcher never reads a half-written file
        std::fprintf(stderr, "[mhf2] wiki: %s\n", result.summary.c_str());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[mhf2] --extract-wiki failed: %s\n", e.what());
        return 1;
    }
}

} // namespace mhf::mhf2::wiki
