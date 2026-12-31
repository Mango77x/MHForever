#include "mods.hpp"

#include "archive.hpp"
#include "code_mod.hpp"
#include "modded_disc.hpp"
#include "mods_import.hpp"
#include "utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <system_error>

// assets/mods/equipment.txt (launcher/embed.cmake).
extern const unsigned char kEquipmentList[];
extern const std::size_t kEquipmentListSize;

namespace mhf::launcher::mods {

namespace fs = std::filesystem;

namespace {

struct Kind {
    std::string_view type, name;
};
constexpr Kind kEquipment[] = {
    {"GS", "Great Sword"},       {"LS", "Long Sword"},     {"SNS", "Sword and Shield"}, {"DB", "Dual Blades"},
    {"LNC", "Lance"},            {"GL", "Gunlance"},       {"HMR", "Hammer"},           {"HH", "Hunting Horn"},
    {"LBG", "Light Bowgun"},     {"HBG", "Heavy Bowgun"},  {"BOW", "Bow"},              {"SAXE", "Switch Axe"},
    {"HEAD", "Head armor"},      {"ARMS", "Arm armor"},    {"BODY", "Chest armor"},     {"WAIST", "Waist armor"},
    {"LEGS", "Leg armor"},       {"SET", "Armor set"},     {"CATHELM", "Felyne helmet"}, {"CATPLATE", "Felyne armor"},
    {"CATWPN", "Felyne weapon"}, {"CATSET", "Felyne set"},
};

std::string trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n\"");
    if (first == std::string_view::npos) return {};
    return std::string(text.substr(first, text.find_last_not_of(" \t\r\n\"") - first + 1));
}

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> out;
    for (std::size_t start = 0; start <= text.size();) {
        const std::size_t end = std::min(text.find(separator, start), text.size());
        out.push_back(trimmed(text.substr(start, end - start)));
        start = end + 1;
    }
    while (!out.empty() && out.back().empty()) out.pop_back(); // a list may end with its separator
    return out;
}

std::optional<std::uint32_t> number(std::string_view text, int base) {
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (text.empty() || error != std::errc() || end != text.data() + text.size()) return std::nullopt;
    return value;
}

// Text as UTF-8: a file written with an older encoding has its letters read as Latin.
std::string as_utf8(const std::string &text) {
    bool utf8 = true;
    for (std::size_t i = 0; i < text.size() && utf8;) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : text.size();
        utf8 = more < text.size() - i;
        for (std::size_t k = 1; utf8 && k <= more; ++k) utf8 = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
        i += more + 1;
    }
    if (utf8) return text;
    std::string out;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x80) {
            out.push_back(ch);
        } else {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

// mod.ini: sections of keys, case ignored.
class Ini {
public:
    explicit Ini(const fs::path &file) {
        std::ifstream in(file, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
        text = as_utf8(text);
        std::string section;
        for (std::size_t start = 0; start < text.size();) {
            const std::size_t end = std::min(text.find('\n', start), text.size());
            const std::string line = trimmed(std::string_view(text).substr(start, end - start));
            start = end + 1;
            if (line.empty() || line.front() == ';' || line.front() == '#') continue;
            if (line.front() == '[' && line.find(']') != std::string::npos) {
                section = lower(line.substr(1, line.find(']') - 1));
            } else if (const auto equals = line.find('='); equals != std::string::npos) {
                values_[section + "\n" + lower(trimmed(line.substr(0, equals)))] = trimmed(line.substr(equals + 1));
            }
        }
    }
    [[nodiscard]] std::string get(std::string_view section, std::string_view key) const {
        const auto it = values_.find(lower(section) + "\n" + lower(key));
        return it == values_.end() || it->second == "null" ? std::string() : it->second;
    }

private:
    std::map<std::string, std::string> values_;
};

// Freedom Unite's western releases have files the Japanese one does not, so the ones both have are further on. Found by
// comparing the contents of the discs; the files between the ranges are text and pictures each release has its own of.
std::optional<std::uint32_t> in_the_west(std::uint32_t japan) {
    struct Range {
        std::uint32_t first, last, moved;
    };
    constexpr Range kRanges[] = {{0, 13, 0}, {16, 16, 8}, {19, 21, 16}, {24, 4755, 20}, {5324, 5368, 36}, {5373, 6601, 52}};
    for (const Range &r : kRanges) {
        if (japan >= r.first && japan <= r.last) return japan + r.moved;
    }
    return std::nullopt;
}

// A file of a mod's, by its number in this release.
std::optional<std::uint32_t> file_number(const std::string &text, Numbering numbering) {
    const bool hexadecimal = numbering == Numbering::portable3 || numbering == Numbering::portable3_hd;
    const auto value = number(text, hexadecimal ? 16 : 10);
    if (!value || numbering != Numbering::unite_west) return value;
    return in_the_west(*value);
}

// The lists' numbers are those of the original Portable 3rd and of Portable 2nd G.
std::uint32_t listed_file(std::uint32_t file, Numbering numbering, std::string_view equipment) {
    if (file == 0) return 0;
    if (numbering == Numbering::portable3_hd) return file + (equipment.starts_with("CAT") ? 88u : 23u);
    if (numbering == Numbering::unite_west) return in_the_west(file).value_or(0);
    return file;
}

std::string_view equipment_name(std::string_view type) {
    for (const Kind &k : kEquipment) {
        if (k.type == type) return k.name;
    }
    return {};
}

// Files named by their number ("14F3", "1537.bin"), as mods without a mod.ini have them.
std::optional<std::uint32_t> loose_file(const fs::path &file, Numbering numbering) {
    const std::string extension = lower(path_to_utf8(file.extension()));
    if (!extension.empty() && extension != ".bin" && extension != ".pac") return std::nullopt;
    const std::string stem = path_to_utf8(file.stem());
    const bool hexadecimal = numbering == Numbering::portable3 || numbering == Numbering::portable3_hd;
    if (hexadecimal ? stem.size() != 4 : (stem.empty() || stem.size() > 5)) return std::nullopt;
    return number(stem, hexadecimal ? 16 : 10);
}

// Changes to one of the game's code files, named by its number and a P ("144CP"): only Portable 3rd's have them.
std::optional<std::uint32_t> loose_code(const fs::path &file, Numbering numbering) {
    const std::string stem = path_to_utf8(file.stem());
    if (numbering != Numbering::portable3 || file.has_extension() || stem.size() != 5 || (stem[4] != 'P' && stem[4] != 'p')) return std::nullopt;
    return number(std::string_view(stem).substr(0, 4), 16);
}

// A folder's name for the library: letters, digits and a few signs every file system takes.
std::string folder_name(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const bool plain = std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_' || c == '(' || c == ')';
        if (plain) out.push_back(c);
        else if (!out.empty() && out.back() != '_') out.push_back('_');
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.size() > 80) out.resize(80);
    return out.empty() ? "mod" : out;
}

} // namespace

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

fs::path file_in(const fs::path &folder, const std::string &name) {
    std::string clean = name;
    std::replace(clean.begin(), clean.end(), '\\', '/');
    const fs::path relative = path_from_utf8(clean);
    if (clean.empty() || relative.is_absolute() || relative.has_root_name()) return {};
    fs::path at = folder;
    std::error_code ec;
    for (const fs::path &part : relative) {
        if (part == ".") continue;
        if (part == "..") return {};
        if (fs::exists(at / part, ec)) {
            at /= part;
            continue;
        }
        fs::path found;
        for (const auto &e : fs::directory_iterator(at, ec)) {
            if (lower(path_to_utf8(e.path().filename())) == lower(path_to_utf8(part))) found = e.path();
        }
        if (found.empty()) return {};
        at = found;
    }
    return fs::is_regular_file(at, ec) ? at : fs::path();
}

std::vector<fs::path> patches_of(const fs::path &folder) {
    std::vector<fs::path> out;
    for (const char *in : {"", "patches", "cheats"}) {
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(folder / in, ec)) {
            if (lower(path_to_utf8(e.path().extension())) == ".pnach") out.push_back(e.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

Incoming::Incoming(const fs::path &from, const fs::path &library) : library_(library), work_(library / ".incoming") {
    std::error_code ec;
    fs::create_directories(library, ec);
    fs::remove_all(work_, ec);
    source = from;
    const bool folder = fs::is_directory(from, ec);
    if (!folder) {
        fs::create_directories(work_ / "archive", ec);
        if (lower(path_to_utf8(from.extension())) == ".pnach") {
            if (!fs::copy_file(from, work_ / "archive" / from.filename(), ec)) result.error = "The file cannot be read.";
        } else {
            result.error = archive::extract(from, work_ / "archive");
        }
        source = work_ / "archive";
    }
    called = path_to_utf8(folder ? from.filename() : from.stem());
}

void Incoming::put(const std::string &id, const std::function<void(const fs::path &, std::error_code &)> &fill) {
    std::error_code ec;
    const fs::path staged = work_ / "mod" / id;
    fs::remove_all(work_ / "mod", ec);
    fs::create_directories(staged, ec);
    ec.clear();
    fill(staged, ec);
    if (!ec) fs::remove_all(library_ / id, ec);
    if (!ec) fs::rename(staged, library_ / id, ec);
    if (ec) result.error = "The mod could not be copied: " + ec.message();
    else result.added.push_back(id);
}

std::string Incoming::unused(const std::string &name) {
    std::string id = folder_name(name);
    for (int n = 2; !used_.insert(lower(id)).second; ++n) id = folder_name(name) + "_" + std::to_string(n);
    return id;
}

Import Incoming::finish() {
    std::error_code ec;
    if (!result.added.empty()) result.error.clear();
    fs::remove_all(work_, ec);
    return std::move(result);
}

Numbering numbering_of(std::string_view game, std::string_view disc_id) {
    if (game == "mhp3") return disc_id.starts_with("NPJB40001") ? Numbering::portable3_hd : Numbering::portable3;
    if (game == "mhfu") return disc_id.starts_with("ULJM") ? Numbering::unite_japan : Numbering::unite_west;
    if (game == "mhf1" || game == "mhf2") return Numbering::plain;
    return Numbering::none;
}

std::vector<Choice> choices(Numbering numbering, std::string_view equipment) {
    const bool unite = numbering == Numbering::unite_japan || numbering == Numbering::unite_west;
    if (!unite && numbering != Numbering::portable3 && numbering != Numbering::portable3_hd) return {};
    const std::string_view text(reinterpret_cast<const char *>(kEquipmentList), kEquipmentListSize);
    const std::string header = std::string(unite ? "[fu " : "[p3 ") + std::string(equipment) + "]\n";
    const std::size_t section = text.find(header);
    std::vector<Choice> out;
    if (section == std::string_view::npos) return out;
    for (std::size_t start = section + header.size(); start < text.size() && text[start] != '[';) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        const std::vector<std::string> fields = split(text.substr(start, end - start), '|');
        start = end + 1;
        if (fields.size() < 2) continue;
        Choice c;
        c.name = fields[0];
        for (const std::string &file : split(fields[1], ',')) {
            c.files.push_back(listed_file(number(file, 10).value_or(0), numbering, equipment));
            c.key += (c.key.empty() ? "" : ",") + std::to_string(c.files.back());
        }
        if (fields.size() > 2) {
            for (const std::string &file : split(fields[2], ',')) {
                c.sound.push_back(listed_file(number(file, 10).value_or(0), numbering, equipment));
            }
        }
        out.push_back(std::move(c));
    }
    return out;
}

namespace {
constexpr const char *kOtherCode = "Its code is for another release of the game.";

// The marks for options in a file of code (mod_options.hpp), or std::nullopt when it is not one.
std::optional<std::size_t> marks_of_code(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto blocks = mhf::mhfu::read_code_mod(bytes);
    if (!blocks) return std::nullopt;
    return mhf::mhfu::count_marks(*blocks);
}
} // namespace

std::optional<bool> made_for(std::string_view version, std::string_view disc_id) {
    const std::string_view maker = disc_id.substr(0, 4);
    const std::string_view region = maker == "ULES" ? "EU" : maker == "ULUS" ? "US" : maker == "ULJM" ? "JP" : "";
    const bool plain = disc_id.find('-') == std::string_view::npos || disc_id == "ULJM05500-FUC"; // the same code there
    bool named = false;
    for (const std::string &name : split(version, ';')) {
        const bool is_region = name == "EU" || name == "US" || name == "JP";
        const bool is_disc = name.starts_with("UL") && name.size() >= 9;
        if (name == disc_id || (is_region && plain && name == region)) return true;
        named = named || is_region || is_disc;
    }
    return named ? std::optional(false) : std::nullopt;
}

Mod read_mod(const fs::path &folder, Numbering numbering, std::string_view disc_id) {
    Mod mod;
    mod.folder = folder;
    mod.id = path_to_utf8(folder.filename());
    mod.name = mod.id;
    mod.preview = file_in(folder, "preview.png");
    const bool hd = numbering == Numbering::portable3_hd;
    const fs::path ini_file = file_in(folder, "mod.ini");
    const Ini ini(ini_file);
    constexpr std::string_view kInfo = "MOD INFO";
    if (ini_file.empty() && numbering != Numbering::title) {
        mod.problem = "It has no mod.ini.";
        return mod;
    }
    if (const std::string name = ini.get(kInfo, "Name"); !name.empty()) mod.name = name;
    mod.author = ini.get(kInfo, "Author");
    mod.description = ini.get(kInfo, "Description");
    for (std::size_t at; (at = mod.description.find("\\n")) != std::string::npos;) mod.description.replace(at, 2, " ");
    if (numbering == Numbering::title) {
        read_title_parts(mod);
        return mod;
    }
    if (numbering == Numbering::disc) mod.disc_files = ps2::files_for_disc(folder / "disc");

    // A file of the mod's for this release: HD Ver. may have its own.
    const auto files_of = [&](const std::string &section) {
        const std::string own = hd ? ini.get(section, "FilesHD") : std::string();
        return split(own.empty() ? ini.get(section, "Files") : own, ';');
    };
    const std::string type = ini.get(kInfo, "Type");
    if (type.starts_with("Equip")) {
        mod.equipment = type.substr(5);
        mod.kind = std::string(equipment_name(mod.equipment));
        if (mod.kind.empty() || choices(numbering, mod.equipment).empty()) {
            mod.kind = "Equipment";
            mod.problem = "This game has no such equipment.";
            return mod;
        }
        for (const std::string &name : files_of(std::string(kInfo))) {
            mod.pieces.push_back(name.empty() || name == "null" ? fs::path() : file_in(folder, name));
            if (!name.empty() && name != "null" && mod.pieces.back().empty()) mod.problem = "One of its files is missing: " + name;
        }
        if (mod.problem.empty() && std::all_of(mod.pieces.begin(), mod.pieces.end(), [](const fs::path &p) { return p.empty(); })) {
            mod.problem = "It has no files.";
        }
        for (const std::string &name : split(ini.get(kInfo, "Audio"), ';')) mod.sound.push_back(file_in(folder, name));
        if (mod.sound.size() != 2 || mod.sound[0].empty() || mod.sound[1].empty()) mod.sound.clear();
        if (!ini.get(kInfo, "Animation").empty()) mod.note = "Its custom animations are not used.";
        return mod;
    }

    std::vector<std::string> sections{std::string(kInfo)};
    if (type == "PseudoPack") sections = split(ini.get(kInfo, "SubModList"), ';');
    if (hd || numbering == Numbering::portable3) {
        const std::string version = ini.get(kInfo, "Version"); // none: the original release only
        if (version != "BOTH" && (version == "HD") != hd) {
            mod.kind = "Files";
            mod.problem = hd ? "It is made for the original release, not for HD Ver." : "It is made for HD Ver.";
            return mod;
        }
    }
    // Code is written for one release: Portable 3rd's two, which say which, the Japanese Portable 2nd G when it says none,
    // and any other one the mod names.
    const bool takes_code = hd || numbering == Numbering::portable3 ||
                            made_for(ini.get(kInfo, "Version"), disc_id).value_or(numbering == Numbering::unite_japan);
    bool code = false, marked = false, marked_twice = false;
    for (const std::string &section : sections) {
        const std::string part = ini.get(section, "Type");
        if (part == "Code" || part == "Patch") {
            code = true;
            if (!takes_code) continue;
            if (const auto priority = number(ini.get(section, "Priority"), 10)) mod.priority = static_cast<int>(std::min(*priority, 5u));
        } else if (part != "File") {
            continue;
        }
        const std::vector<std::string> names = files_of(section);
        const std::string own = hd ? ini.get(section, "TargetHD") : std::string();
        const std::vector<std::string> targets = split(own.empty() ? ini.get(section, "Target") : own, ';');
        for (std::size_t i = 0; i < names.size(); ++i) {
            const fs::path file = file_in(folder, names[i]);
            if (part != "File" && !file.empty()) {
                const auto marks = marks_of_code(file);
                if (!marks) {
                    mod.problem = "Its code cannot be read: " + names[i];
                    continue;
                }
                marked = marked || *marks > 0;
                marked_twice = marked_twice || *marks > 1;
            }
            if (part == "Code") {
                if (file.empty()) mod.problem = "One of its files is missing: " + names[i];
                else mod.code.push_back(file);
                continue;
            }
            if (numbering == Numbering::disc) {
                const std::string on_disc = i < targets.size() ? ps2::disc_file_name(targets[i]) : std::string();
                if (file.empty()) mod.problem = "One of its files is missing: " + names[i];
                else if (on_disc.empty()) mod.problem = "It does not say which file it replaces: " + names[i];
                else mod.disc_files[on_disc] = file;
                continue;
            }
            const auto target = i < targets.size() ? file_number(targets[i], numbering) : std::nullopt;
            if (file.empty()) mod.problem = "One of its files is missing: " + names[i];
            else if (!target) mod.problem = "It changes files this release of the game does not have.";
            else if (part == "Patch") mod.code_of_file.emplace_back(*target, file);
            else mod.files[*target] = file;
        }
    }
    if (numbering == Numbering::disc) {
        for (const auto &[name, file] : mod.disc_files) mod.replaced.push_back(name);
        mod.patches = patches_of(folder);
        mod.kind = mod.patches.empty() ? "Files" : mod.disc_files.empty() ? "Code" : "Files and code";
        if (mod.disc_files.empty() && mod.patches.empty() && mod.problem.empty()) mod.problem = "Nothing in it can be used.";
        return mod;
    }
    const bool changes_code = !mod.code.empty() || !mod.code_of_file.empty();
    if (mod.files.empty() && !changes_code && mod.problem.empty()) {
        // Only what it needs is said: the mods its author packed together are in the list by themselves.
        mod.problem = code              ? kOtherCode
                      : type == "Pack" ? "A list of other mods: turn on the ones you want."
                                        : "Nothing in it can be used.";
    } else if (code && !takes_code) {
        mod.note = "Only its files are used. Its code is for another release of the game.";
    } else if (const std::vector<std::string> needs = split(ini.get(kInfo, "Depends"), ';'); type != "Pack" && !needs.empty()) {
        for (const std::string &other : needs) mod.note += (mod.note.empty() ? "It needs another mod: " : ", ") + other;
    } else if (!file_in(folder, "settings.lua").empty() || !file_in(folder, "setting.lua").empty()) {
        mod.note = "Its own settings cannot be changed here.";
    }
    if (changes_code && mod.problem.empty()) {
        std::string wrong;
        mod.options = mhf::mhfu::read_mod_options([&](std::string_view section, std::string_view key) { return ini.get(section, key); }, wrong);
        if (!mod.options.empty() && !marked) wrong = "its code does not read them";
        if (!mod.options.empty() && marked_twice) wrong = "its code has two marks for them in one file";
        if (!wrong.empty()) {
            mod.options.clear();
            mod.note = "Its options cannot be used: " + wrong + ".";
        }
    }
    mod.kind = code && mod.files.empty() ? "Code" : type == "Pack" ? "Pack" : "Files";
    return mod;
}

std::map<std::uint32_t, fs::path> replaced_files(const Mod &mod, Numbering numbering, std::string_view choice) {
    if (!mod.problem.empty()) return {};
    if (mod.equipment.empty()) return mod.files;
    std::map<std::uint32_t, fs::path> out;
    for (const Choice &c : choices(numbering, mod.equipment)) {
        if (c.key != choice) continue;
        for (std::size_t i = 0; i < std::min(c.files.size(), mod.pieces.size()); ++i) {
            if (c.files[i] != 0 && !mod.pieces[i].empty()) out[c.files[i]] = mod.pieces[i];
        }
        for (std::size_t i = 0; i < std::min(c.sound.size(), mod.sound.size()); ++i) out[c.sound[i]] = mod.sound[i];
        break;
    }
    return out;
}

Import import_mods(const fs::path &from, const fs::path &library, Numbering numbering, std::string_view disc_id) {
    Incoming in(from, library);
    Import &result = in.result;
    const fs::path &source = in.source;
    const std::string &called = in.called;
    std::error_code ec;

    // The mods in it: folders with a mod.ini, and folders of files named by their number.
    std::vector<fs::path> found;
    struct Loose {
        std::map<std::uint32_t, fs::path> files, code;
    };
    std::map<fs::path, Loose> loose;
    bool textures = false, plugin = false; // what is no mod for us, to say so
    if (result.error.empty()) {
        std::size_t seen = 0;
        for (auto it = fs::recursive_directory_iterator(source, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (++seen > 20000) {
                result.error = "That folder holds too many files. Choose the mod's own folder.";
                break;
            }
            if (it.depth() > 8) it.disable_recursion_pending();
            if (!it->is_regular_file(ec)) continue;
            const std::string name = lower(path_to_utf8(it->path().filename()));
            if (name == "textures.ini" || it->path().parent_path().parent_path().filename() == "TEXTURES") textures = true;
            if (name.ends_with(".prx")) plugin = true;
            if (name == "mod.ini") found.push_back(it->path().parent_path());
            else if (const auto id = loose_file(it->path(), numbering)) loose[it->path().parent_path()].files[*id] = it->path();
            else if (const auto of = loose_code(it->path(), numbering)) loose[it->path().parent_path()].code[*of] = it->path();
        }
    }
    std::sort(found.begin(), found.end());
    for (const fs::path &folder : found) {
        if (!result.error.empty()) break;
        const bool whole = folder == source;
        in.put(in.unused(whole ? called : path_to_utf8(folder.filename())), [&](const fs::path &to, std::error_code &failed) {
            fs::copy(folder, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, failed);
        });
    }
    if (found.empty() && !loose.empty() && numbering == Numbering::portable3_hd && lower(called).find("hd") == std::string::npos) {
        // HD Ver. numbers its files its own way, and these say nothing about theirs.
        result.error = "It is made for the original release, not for HD Ver.";
    }
    if (found.empty() && result.error.empty()) {
        // Freedom's mods keep the files of each release in a folder named after it.
        if (numbering == Numbering::plain) {
            const auto release = [](const fs::path &p) { // the disc id a folder is named after, or nothing
                const std::string name = path_to_utf8(p.filename());
                const auto digit = [](unsigned char c) { return std::isdigit(c) != 0; };
                return name.size() == 9 && name.starts_with("UL") && std::all_of(name.begin() + 4, name.end(), digit) ? name : std::string();
            };
            const bool had = !loose.empty();
            std::erase_if(loose, [&](const auto &l) { return !release(l.first).empty() && release(l.first) != disc_id.substr(0, 9); });
            if (had && loose.empty()) result.error = "It is made for another release of the game.";
        }
        for (const auto &[folder, found_there] : loose) {
            if (!result.error.empty()) break;
            const std::string inner = path_to_utf8(folder.filename());
            const std::string name = loose.size() == 1 || folder == source ? called : inner;
            in.put(in.unused(name), [&](const fs::path &to, std::error_code &failed) {
                const auto section = [&](const char *type, const std::map<std::uint32_t, fs::path> &files) {
                    std::string names, targets;
                    for (const auto &[id, file] : files) {
                        names += (names.empty() ? "" : ";") + path_to_utf8(file.filename());
                        targets += (targets.empty() ? "" : ";") + path_to_utf8(file.stem()).substr(0, std::string_view(type) == "Patch" ? 4 : std::string::npos);
                        if (!failed) fs::copy_file(file, to / file.filename(), failed);
                    }
                    return "[" + std::string(type) + "]\nType=\"" + type + "\"\nFiles=\"" + names + "\"\nTarget=\"" + targets + "\"\n";
                };
                std::string list, sections;
                if (!found_there.files.empty()) {
                    list = "File";
                    sections = section("File", found_there.files);
                }
                if (!found_there.code.empty()) {
                    list += list.empty() ? "Patch" : ";Patch";
                    sections += section("Patch", found_there.code);
                }
                if (const fs::path picture = file_in(folder, "preview.png"); !failed && !picture.empty()) {
                    fs::copy_file(picture, to / "preview.png", failed);
                }
                std::ofstream ini(to / "mod.ini", std::ios::binary);
                ini << "[MOD INFO]\nName=\"" << name << "\"\nType=\"PseudoPack\"\nVersion=\"BOTH\"\nSubModList=\"" << list << "\"\n" << sections;
            });
        }
    }
    if (result.added.empty() && result.error.empty()) {
        result.error = textures ? "It is a texture pack: choose it in Texture pack."
                       : plugin ? "It is a PSP plugin, which is not supported."
                                : "No mod for this game in there.";
    }
    return in.finish();
}

} // namespace mhf::launcher::mods
