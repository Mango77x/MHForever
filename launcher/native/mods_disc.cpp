// Mods for the PS2 games (docs/23-mods.md, section 10): files that take the place of the disc's, named by their path on it
// and, inside its archives, by their number, which is how the tools that take a disc apart name them.

#include "modded_disc.hpp"
#include "mods.hpp"
#include "mods_import.hpp"
#include "utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>

namespace mhf::launcher::mods {

namespace fs = std::filesystem;

namespace {

// "123", "00123.tm2": a file of an archive, as extracted. Empty when it is not.
std::string numbered(const fs::path &file) {
    const std::string stem = path_to_utf8(file.stem()), extension = lower(path_to_utf8(file.extension()));
    const bool digits = !stem.empty() && stem.size() <= 8 && std::all_of(stem.begin(), stem.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
    const bool other = extension == ".png" || extension == ".jpg" || extension == ".txt" || extension == ".ini" || extension == ".pnach" || extension == ".zip";
    return digits && !other ? stem : std::string();
}

} // namespace

std::string main_archive(std::string_view game) { return game == "mhdos" ? "DATA.BIN/0" : ""; }

Import import_disc_mods(const fs::path &from, const fs::path &library, std::string_view game, const std::function<bool(const std::string &)> &on_disc) {
    Incoming in(from, library);
    struct Found {
        fs::path folder;
        bool own = false;                    // it has a mod.ini: copied as it is
        fs::path disc;                       // laid out as the disc
        std::map<std::string, fs::path> put; // or files to lay out so
    };
    std::vector<Found> found;
    bool image = false, patch = false, textures = false, cheats = false, other = false; // what is no mod for us, to say so
    std::size_t seen = 0;
    const auto look = [&](const auto &self, const fs::path &folder, int depth) -> void {
        std::error_code ec;
        std::vector<fs::path> entries;
        for (const auto &e : fs::directory_iterator(folder, ec)) {
            if (++seen > 20000) return;
            entries.push_back(e.path());
        }
        std::sort(entries.begin(), entries.end());
        Found f{folder, false, {}, {}};
        std::map<std::string, fs::path> numbers;
        for (const fs::path &e : entries) {
            const std::string name = path_to_utf8(e.filename()), small = lower(name);
            const bool directory = fs::is_directory(e, ec);
            if (!directory && small == "mod.ini") f.own = true;
            else if (directory && small == "disc") f.disc = e;
            else if (on_disc(ps2::disc_file_name(name))) f.put[name] = e;
            else if (const std::string number = directory ? std::string() : numbered(e); !number.empty()) numbers[number] = e;
            else if (small.ends_with(".iso") || small.ends_with(".chd")) image = true;
            else if (small.ends_with(".xdelta") || small.ends_with(".ppf")) patch = true;
            else if (small.ends_with(".pnach")) cheats = true;
            else if (directory && small == "replacements") textures = true;
        }
        if (f.put.empty() && !main_archive(game).empty()) {
            for (const auto &[number, file] : numbers) {
                const std::string path = main_archive(game) + "/" + number;
                if (on_disc(ps2::disc_file_name(path))) f.put[path] = file;
                else other = true;
            }
        }
        if (f.own || !f.disc.empty() || !f.put.empty()) {
            found.push_back(std::move(f));
            return;
        }
        if (depth >= 8) return;
        for (const fs::path &e : entries) {
            if (fs::is_directory(e, ec)) self(self, e, depth + 1);
        }
    };
    if (in.result.error.empty()) look(look, in.source, 0);

    for (const Found &f : found) {
        if (!in.result.error.empty()) break;
        const std::string name = f.folder == in.source ? in.called : path_to_utf8(f.folder.filename());
        in.put(in.unused(name), [&](const fs::path &to, std::error_code &ec) {
            constexpr auto kAll = fs::copy_options::recursive | fs::copy_options::overwrite_existing;
            if (f.own) {
                fs::copy(f.folder, to, kAll, ec);
                return;
            }
            if (!f.disc.empty()) fs::copy(f.disc, to / "disc", kAll, ec);
            for (const auto &[path, file] : f.put) {
                if (ec) return;
                const fs::path at = to / "disc" / path_from_utf8(path);
                fs::create_directories(at.parent_path(), ec);
                if (!ec) fs::copy(file, at, kAll, ec);
            }
            if (const fs::path picture = file_in(f.folder, "preview.png"); !ec && !picture.empty()) fs::copy_file(picture, to / "preview.png", ec);
            if (!ec) std::ofstream(to / "mod.ini", std::ios::binary) << "[MOD INFO]\nName=\"" << name << "\"\n";
        });
    }
    if (in.result.added.empty() && in.result.error.empty()) {
        in.result.error = other      ? "It changes files this copy of the game does not have."
                          : cheats   ? "It is a patch for the game's code (.pnach), which is not supported."
                          : textures ? "It is a texture pack, which this game does not take."
                          : image    ? "It is a whole disc, not a mod."
                          : patch    ? "It is a patch for the whole disc, not a mod."
                                     : "No mod for this game in there. Its files go by their path on the disc and their number, as in DATA.BIN/0/123.";
    }
    return in.finish();
}

} // namespace mhf::launcher::mods
