// Mods for the 3DS games (docs/23-mods.md, section 9): what their authors publish for the console and the emulators, a
// folder for a title with the files it replaces and its changes to the executable. platforms/3ds/tools/title_mods.hpp
// says what is in one, and what of it a copy can use.

#include "mods.hpp"
#include "mods_import.hpp"
#include "utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <optional>
#include <system_error>

namespace mhf::launcher::mods {

namespace fs = std::filesystem;

namespace {

// The title a folder is named after ("0004000000126100"), as the game's own id also for its update.
std::optional<std::uint64_t> title_of(const std::string &name) {
    std::uint64_t id = 0;
    const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), id, 16);
    if (name.size() != 16 || error != std::errc() || end != name.data() + name.size()) return std::nullopt;
    return (id >> 32) == 0x0004000E ? id & ~ctr::CtrImage::kUpdateBits : id;
}

// A folder the console or an emulator asks for, which says nothing about the mod in it.
bool says_nothing(const std::string &name) {
    const std::string l = lower(name);
    return title_of(name) || l == "titles" || l == "luma" || l == "load" || l == "mods" || l == "romfs" || l == "sd" || l == "sdmc" || l == "layeredfs";
}

} // namespace

void read_title_parts(Mod &mod) {
    mod.title = ctr::find_title_mod(mod.folder);
    std::error_code ec;
    if (!mod.title.romfs.empty()) {
        for (auto it = fs::recursive_directory_iterator(mod.title.romfs, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::u8string path = it->path().lexically_relative(mod.title.romfs).generic_u8string();
            mod.replaced.emplace_back(path.begin(), path.end());
        }
    }
    const bool code = !mod.title.code.empty() || !mod.title.patch.empty();
    // Two whole executables cannot both be used. Patches of a few bytes (.ips) add up.
    if (!mod.title.code.empty() || lower(path_to_utf8(mod.title.patch.extension())) == ".bps") mod.replaced.push_back("*code");
    mod.kind = !code ? "Files" : mod.title.romfs.empty() ? "Code" : "Files and code";
    if (mod.title.empty()) mod.problem = "Nothing in it can be used.";
}

Import import_title_mods(const fs::path &from, const fs::path &library, std::uint64_t title) {
    Incoming in(from, library);
    struct Found {
        fs::path folder;
        ctr::TitleMod parts;
    };
    std::vector<Found> found;
    bool plugin = false, game = false, textures = false; // what is no mod for us, to say so
    std::size_t seen = 0;
    const auto look = [&](const auto &self, const fs::path &folder, std::optional<std::uint64_t> of, int depth) -> void {
        const std::string name = path_to_utf8(folder.filename());
        if (const auto id = title_of(folder == in.source ? in.called : name)) of = id;
        ctr::TitleMod parts = ctr::find_title_mod(folder);
        if (lower(name) == "romfs") parts = {folder, {}, {}, {}}; // chosen by itself
        if (!parts.empty()) {
            if (!of && !parts.exheader.empty()) {
                if (const std::uint64_t id = ctr::exheader_title(parts.exheader); id != 0) of = id;
            }
            if (of && *of != title) in.other_release = true;
            else found.push_back({folder, std::move(parts)});
            return;
        }
        std::error_code ec;
        std::vector<fs::path> inside;
        for (const auto &e : fs::directory_iterator(folder, ec)) {
            if (++seen > 20000) return;
            const std::string file = lower(path_to_utf8(e.path().filename()));
            if (e.is_directory(ec)) inside.push_back(e.path());
            else if (file.ends_with(".3gx")) plugin = true;
            else if (file.ends_with(".cia") || file.ends_with(".cci") || file.ends_with(".3ds")) game = true;
            else if (file == "pack.json") textures = true;
        }
        std::sort(inside.begin(), inside.end());
        if (depth < 8) {
            for (const fs::path &next : inside) self(self, next, of, depth + 1);
        }
    };
    if (in.result.error.empty()) look(look, in.source, std::nullopt, 0);

    for (const Found &f : found) {
        if (!in.result.error.empty()) break;
        // Its name: the nearest folder that says something, or the archive's.
        std::string name = in.called;
        for (fs::path at = f.folder; at != in.source && at.has_relative_path(); at = at.parent_path()) {
            if (const std::string n = path_to_utf8(at.filename()); !says_nothing(n)) {
                name = n;
                break;
            }
        }
        if (says_nothing(name) && f.folder == in.source) {
            for (fs::path at = from; at.has_relative_path(); at = at.parent_path()) {
                if (const std::string n = path_to_utf8(at.filename()); !n.empty() && !says_nothing(n)) {
                    name = n;
                    break;
                }
            }
        }
        in.put(in.unused(name), [&](const fs::path &to, std::error_code &ec) {
            const auto one = [&](const fs::path &file, const std::string &as) {
                if (!ec && !file.empty()) fs::copy_file(file, to / as, ec);
            };
            if (!f.parts.romfs.empty()) fs::copy(f.parts.romfs, to / "romfs", fs::copy_options::recursive, ec);
            one(f.parts.code, "code.bin");
            one(f.parts.exheader, "exheader.bin");
            one(f.parts.patch, "code" + lower(path_to_utf8(f.parts.patch.extension())));
            one(file_in(f.folder, "preview.png"), "preview.png");
            if (ec) return;
            if (const fs::path own = file_in(f.folder, "mod.ini"); !own.empty()) {
                one(own, "mod.ini");
            } else {
                std::ofstream(to / "mod.ini", std::ios::binary) << "[MOD INFO]\nName=\"" << name << "\"\n";
            }
        });
    }
    if (in.result.added.empty() && in.result.error.empty()) {
        in.result.error = in.other_release ? "It is made for another game, or for its release in another region."
                          : textures       ? "It is a texture pack: Texture pack says where it goes."
                          : plugin         ? "It is a plugin for the console (.3gx), which is not supported."
                          : game           ? "It is a whole game or an update, not a mod."
                                           : "No mod for this game in there. A 3DS mod has a romfs folder or a code file (code.ips, code.bps, code.bin).";
    }
    return in.finish();
}

} // namespace mhf::launcher::mods
