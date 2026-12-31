// Tests reading and importing mods, over made-up ones (no game data).

#include "archive.hpp"
#include "mods.hpp"

#include "check.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <set>

using namespace mhf::launcher;
using namespace mhf::launcher::mods;
namespace fs = std::filesystem;

namespace {

void write(const fs::path &file, const std::string &text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void le(std::string &out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>(value >> (8 * i)));
}

struct ZipFile {
    std::string name, stored, plain;
    std::uint32_t crc;
    bool deflated;
};

std::string zip(const std::vector<ZipFile> &files) {
    std::string out, directory;
    for (const ZipFile &f : files) {
        const auto at = static_cast<std::uint32_t>(out.size());
        const auto common = [&](std::string &to) {
            le(to, 20, 2), le(to, 0, 2), le(to, f.deflated ? 8 : 0, 2), le(to, 0, 4), le(to, f.crc, 4);
            le(to, static_cast<std::uint32_t>(f.stored.size()), 4), le(to, static_cast<std::uint32_t>(f.plain.size()), 4);
            le(to, static_cast<std::uint32_t>(f.name.size()), 2), le(to, 0, 2);
        };
        le(out, 0x04034B50, 4), common(out);
        out += f.name + f.stored;
        le(directory, 0x02014B50, 4), le(directory, 20, 2), common(directory);
        le(directory, 0, 2), le(directory, 0, 2), le(directory, 0, 2), le(directory, 0, 4), le(directory, at, 4);
        directory += f.name;
    }
    const auto start = static_cast<std::uint32_t>(out.size()), count = static_cast<std::uint32_t>(files.size());
    out += directory;
    le(out, 0x06054B50, 4), le(out, 0, 4), le(out, count, 2), le(out, count, 2);
    le(out, static_cast<std::uint32_t>(directory.size()), 4), le(out, start, 4), le(out, 0, 2);
    return out;
}

std::uint32_t crc32(const std::string &s) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (const unsigned char ch : s) {
        c ^= ch;
        for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

// A number as RAR 5 writes it: seven bits a byte.
std::string vint(std::size_t value) {
    std::string out;
    for (; value >= 0x80; value >>= 7) out.push_back(static_cast<char>(0x80 | (value & 0x7F)));
    out.push_back(static_cast<char>(value));
    return out;
}

std::string rar_block(const std::string &header) {
    const std::string sized = vint(header.size()) + header;
    std::string out;
    le(out, crc32(sized), 4);
    return out + sized;
}

const std::string kRar("Rar!\x1A\x07\x01\x00", 8);

// A RAR 5 archive of files stored as they are.
std::string rar(const std::vector<std::pair<std::string, std::string>> &files, std::uint32_t wrong = 0) {
    std::string out = kRar + rar_block(vint(1) + vint(0) + vint(0));
    for (const auto &[name, data] : files) {
        std::string header = vint(2) + vint(2) + vint(data.size()) + vint(4) + vint(data.size()) + vint(0x20);
        le(header, crc32(data) ^ wrong, 4);
        out += rar_block(header + vint(0) + vint(0) + vint(name.size()) + name) + data;
    }
    return out + rar_block(vint(5) + vint(0) + vint(0));
}

const Choice *find(const std::vector<Choice> &list, const std::string &name) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const Choice &c) { return c.name == name; });
    return it != list.end() ? &*it : nullptr;
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mhf_test_mods";
    fs::remove_all(root);
    const fs::path library = root / "library";

    { // The lists, numbered as each release numbers its files.
        const auto swords = choices(Numbering::portable3, "GS");
        const Choice *blade = find(swords, "Jawblade");
        MHF_CHECK(blade != nullptr && blade->files == std::vector<std::uint32_t>{0x5BB} && blade->sound.size() == 2);
        const auto hd = choices(Numbering::portable3_hd, "GS");
        MHF_CHECK(hd.size() == swords.size() && find(hd, "Jawblade")->files[0] == 0x5BB + 23);
        MHF_CHECK(choices(Numbering::portable3_hd, "CATWPN")[0].files[0] == choices(Numbering::portable3, "CATWPN")[0].files[0] + 88);
        const auto sets = choices(Numbering::portable3, "SET");
        MHF_CHECK(!sets.empty() && sets[0].files.size() == 5);
        MHF_CHECK(find(choices(Numbering::unite_japan, "GS"), "Halberd")->files[0] == 3389);
        MHF_CHECK(find(choices(Numbering::unite_west, "GS"), "Halberd")->files[0] == 3409);
        MHF_CHECK(choices(Numbering::unite_japan, "SAXE").empty() && choices(Numbering::plain, "GS").empty());
    }

    { // An equipment mod: the player chooses what it replaces.
        write(root / "a/sword/mod.ini", "\xEF\xBB\xBF[MOD INFO]\r\nName=\"Big sword\"\r\nAuthor=\"Someone\"\r\nType=\"EquipGS\"\r\n"
                                        "Files=\"SWORD.PAC\"\r\nAudio=\"h.bin;b.bin\"\r\nAnimation=\"x.json\"\r\n");
        write(root / "a/sword/sword.pac", "model");
        write(root / "a/sword/h.bin", "h");
        write(root / "a/sword/b.bin", "b");
        const Import in = import_mods(root / "a", library, Numbering::portable3, "ULJM05800");
        MHF_CHECK(in.error.empty() && in.added == std::vector<std::string>{"sword"});
        const Mod mod = read_mod(library / "sword", Numbering::portable3);
        MHF_CHECK(mod.name == "Big sword" && mod.author == "Someone" && mod.kind == "Great Sword");
        MHF_CHECK(mod.problem.empty() && !mod.note.empty() && mod.pieces.size() == 1);
        MHF_CHECK(replaced_files(mod, Numbering::portable3, "").empty());
        const auto files = replaced_files(mod, Numbering::portable3, "1467");
        MHF_CHECK(files.size() == 3 && files.contains(1467) && read(files.at(1467)) == "model");
        MHF_CHECK(!read_mod(library / "sword", Numbering::plain).problem.empty()); // Freedom has no such lists
    }

    { // A set, with a piece it does not have.
        write(root / "b/set/mod.ini", "[MOD INFO]\nType=EquipSET\nFiles=a;null;c;d;e\n");
        for (const char *piece : {"a", "c", "d", "e"}) write(root / "b/set" / piece, piece);
        const Mod mod = read_mod(root / "b/set", Numbering::portable3);
        MHF_CHECK(mod.problem.empty() && mod.pieces.size() == 5 && mod.pieces[1].empty());
        const Choice first = choices(Numbering::portable3, "SET")[0];
        MHF_CHECK(replaced_files(mod, Numbering::portable3, first.key).size() == 4);
    }

    { // Files by their number, and by release.
        write(root / "c/mod.ini", "[MOD INFO]\nName=T\nType=File\nVersion=BOTH\nFiles=x;y\nTarget=0010;14F3\nFilesHD=x\nTargetHD=0020\n");
        write(root / "c/x", "x");
        write(root / "c/y", "y");
        MHF_CHECK(read_mod(root / "c", Numbering::portable3).files.size() == 2);
        MHF_CHECK(read_mod(root / "c", Numbering::portable3).files.contains(0x14F3));
        MHF_CHECK(read_mod(root / "c", Numbering::portable3_hd).files.contains(0x20));
        write(root / "d/mod.ini", "[MOD INFO]\nName=T\nType=File\nFiles=x\nTarget=100\n");
        write(root / "d/x", "x");
        MHF_CHECK(!read_mod(root / "d", Numbering::portable3_hd).problem.empty()); // without a version: not for HD Ver.
        MHF_CHECK(read_mod(root / "d", Numbering::unite_japan).files.contains(100));
        MHF_CHECK(read_mod(root / "d", Numbering::unite_west).files.contains(120));
    }

    { // Changes to the code: for the release they were written for, and the files that come with them for any.
        const std::string code_file("0.01" "\0\0\0\0" "\0\x40\x80\x08" "\4\0\0\0" "\0\0\0\0" "\xFF\xFF\xFF\xFF", 24);
        write(root / "e/mod.ini", "[MOD INFO]\nName=T\nType=Code\nFiles=x\nFilesHD=hd\nVersion=BOTH\nPriority=1\nDepends=one;two\n");
        write(root / "e/x", code_file);
        write(root / "e/hd", code_file);
        const Mod code = read_mod(root / "e", Numbering::portable3);
        MHF_CHECK(code.problem.empty() && code.kind == "Code" && code.files.empty() && code.code.size() == 1 && code.priority == 1);
        MHF_CHECK(code.note == "It needs another mod: one, two");
        MHF_CHECK(read_mod(root / "e", Numbering::portable3_hd).code == std::vector{root / "e/hd"});
        MHF_CHECK(!read_mod(root / "e", Numbering::unite_west).problem.empty() && !read_mod(root / "e", Numbering::plain).problem.empty());
        // What the player can change, which the code must be able to read.
        const std::string marked("0.01" "\1\0\0\0" "\x10\0\0\0" "\1\0\0\0" "MHFOPT01" "\0\0\0\0" "\0\0\0\0" "\xFF\xFF\xFF\xFF", 36);
        const std::string options = "[MOD INFO]\nName=T\nType=Code\nFiles=x\n[Settings]\nItems=\"on\"\n[Setting on]\nType=\"Switch\"\nLabel=\"Turn\"\n";
        write(root / "o/mod.ini", options);
        write(root / "o/x", marked);
        const Mod with = read_mod(root / "o", Numbering::portable3);
        MHF_CHECK(with.problem.empty() && with.note.empty() && with.options.size() == 1 && with.options[0].label == "Turn");
        write(root / "o/x", code_file);
        const Mod without = read_mod(root / "o", Numbering::portable3);
        MHF_CHECK(without.problem.empty() && !without.note.empty() && without.options.empty());
        write(root / "o/x", marked);
        write(root / "o/mod.ini", options + "Default=\"7\"\n");
        const Mod wrong = read_mod(root / "o", Numbering::portable3);
        MHF_CHECK(wrong.problem.empty() && wrong.note.find("on: ") != std::string::npos && wrong.options.empty());

        write(root / "e/x", "not code");
        MHF_CHECK(!read_mod(root / "e", Numbering::portable3).problem.empty());
        write(root / "h/mod.ini", "[MOD INFO]\nName=T\nType=Patch\nFiles=x\nTarget=0064\n");
        write(root / "h/x", code_file);
        const Mod patch = read_mod(root / "h", Numbering::portable3);
        MHF_CHECK(patch.problem.empty() && patch.code_of_file.size() == 1 && patch.code_of_file[0].first == 0x64);
        write(root / "f/mod.ini", "[MOD INFO]\nName=T\nType=PseudoPack\nSubModList=one;two\n[one]\nType=Patch\nFiles=x\nTarget=0001\n"
                                  "[two]\nType=File\nFiles=x\nTarget=0002\n");
        write(root / "f/x", code_file);
        const Mod both = read_mod(root / "f", Numbering::portable3);
        MHF_CHECK(both.problem.empty() && both.note.empty() && both.files.size() == 1 && both.files.contains(2) && both.code_of_file.size() == 1);
        const Mod only_files = read_mod(root / "f", Numbering::unite_west);
        MHF_CHECK(only_files.problem.empty() && !only_files.note.empty() && only_files.files.size() == 1 && only_files.code_of_file.empty());

        // A mod for a release says which: its code is used there and nowhere else.
        using mods::made_for;
        MHF_CHECK(made_for("US", "ULUS10391") == true && made_for("EU", "ULUS10391") == false && !made_for("", "ULUS10391"));
        MHF_CHECK(!made_for("BOTH", "ULUS10391") && !made_for("1.2", "ULUS10391") && made_for("EU;US", "ULUS10391") == true);
        MHF_CHECK(made_for("ULES00851", "ULES00851") == true && made_for("ULES00851", "ULES01213") == false);
        MHF_CHECK(made_for("EU", "ULES00318-FDX") == false && made_for("ULES00318-FDX", "ULES00318-FDX") == true);
        MHF_CHECK(made_for("JP", "ULJM05500-FUC") == true && !made_for("US", "").value_or(false));
        write(root / "us/mod.ini", "[MOD INFO]\nName=T\nType=PseudoPack\nVersion=\"US\"\nSubModList=one;two;three\n[one]\nType=Patch\nFiles=x\n"
                                   "Target=51\n[two]\nType=File\nFiles=x\nTarget=100\n[three]\nType=Code\nFiles=x\n");
        write(root / "us/x", code_file);
        const Mod us = read_mod(root / "us", Numbering::unite_west, "ULUS10391");
        MHF_CHECK(us.problem.empty() && us.note.empty() && us.code.size() == 1 && us.code_of_file.size() == 1 && us.files.size() == 1);
        MHF_CHECK(us.code_of_file[0].first == 71); // Portable 2nd G's number for the overlay, in the west's
        for (const auto &[numbering, disc] : {std::pair{Numbering::unite_west, "ULES01213"}, {Numbering::unite_japan, "ULJM05500"}}) {
            const Mod other = read_mod(root / "us", numbering, disc);
            MHF_CHECK(other.problem.empty() && !other.note.empty() && other.code.empty() && other.code_of_file.empty() && other.files.size() == 1);
        }
        write(root / "f2/mod.ini", "[MOD INFO]\nName=T\nType=Code\nVersion=ULES00851\nFiles=x\n");
        write(root / "f2/x", code_file);
        MHF_CHECK(read_mod(root / "f2", Numbering::plain, "ULES00851").code.size() == 1);
        MHF_CHECK(!read_mod(root / "f2", Numbering::plain, "ULUS10266").problem.empty() && !read_mod(root / "f2", Numbering::plain).problem.empty());

        // Files named by their number, some of them changes to code: "144CP" goes over file 144C.
        write(root / "monster/144CP", code_file);
        write(root / "monster/14F3", "x");
        const Import monster = import_mods(root / "monster", root / "library_code", Numbering::portable3, "ULJM05800");
        MHF_CHECK(monster.added == std::vector<std::string>{"monster"});
        const Mod named = read_mod(root / "library_code/monster", Numbering::portable3);
        MHF_CHECK(named.problem.empty() && named.files.contains(0x14F3) && named.code_of_file.size() == 1 && named.code_of_file[0].first == 0x144C);
    }

    { // A mod cannot reach outside its folder.
        write(root / "secret", "s");
        write(root / "g/mod.ini", "[MOD INFO]\nName=T\nType=File\nFiles=../secret\nTarget=0002\n");
        MHF_CHECK(!read_mod(root / "g", Numbering::portable3).problem.empty());
    }

    { // Archives: a stored file, a compressed one, two mods in one, and what is refused.
        const std::string text(26, 'a');
        const std::string packed("\x4B\x4C\xC4\x05\x00", 5); // "a" * 26, compressed
        const std::string ini = "[MOD INFO]\nName=Z\nType=File\nFiles=f\nTarget=0002\n";
        const auto crc = [](const std::string &s) {
            std::uint32_t c = 0xFFFFFFFFu;
            for (const char ch : s) {
                c ^= static_cast<unsigned char>(ch);
                for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            return ~c;
        };
        const std::vector<ZipFile> good{{"one/mod.ini", ini, ini, crc(ini), false},   {"one/f", packed, text, crc(text), true},
                                        {"two\\mod.ini", ini, ini, crc(ini), false}, {"two\\f", text, text, crc(text), false}};
        write(root / "pack.zip", zip(good));
        const Import in = import_mods(root / "pack.zip", library, Numbering::portable3, "ULJM05800");
        MHF_CHECK(in.error.empty() && in.added == (std::vector<std::string>{"one", "two"}));
        MHF_CHECK(read(library / "one/f") == text && read(library / "two/f") == text);
        MHF_CHECK(!fs::exists(library / ".incoming"));

        auto bad = good;
        bad[1].crc ^= 1;
        write(root / "bad.zip", zip(bad));
        MHF_CHECK(!import_mods(root / "bad.zip", library, Numbering::portable3, "ULJM05800").error.empty());
        bad = good;
        bad[3].name = "../../out";
        write(root / "out.zip", zip(bad));
        MHF_CHECK(!import_mods(root / "out.zip", library, Numbering::portable3, "ULJM05800").error.empty());
        MHF_CHECK(!fs::exists(root / "out") && !fs::exists(library / "out"));
        write(root / "half.zip", zip(good).substr(0, 150));
        MHF_CHECK(!import_mods(root / "half.zip", library, Numbering::portable3, "ULJM05800").error.empty());
        MHF_CHECK(read(library / "one/f") == text); // what was there stays

        // The same from a .rar.
        const auto add = [&](const std::string &archive) {
            write(root / "pack.rar", archive);
            return import_mods(root / "pack.rar", library, Numbering::portable3, "ULJM05800");
        };
        const Import from_rar = add(rar({{"three/mod.ini", ini}, {"three/f", text}, {"three/empty", ""}}));
        MHF_CHECK(from_rar.error.empty() && from_rar.added == std::vector<std::string>{"three"});
        MHF_CHECK(read(library / "three/f") == text && fs::exists(library / "three/empty"));
        MHF_CHECK(!add(rar({{"four/mod.ini", ini}, {"four/f", text}}, 1)).error.empty());
        MHF_CHECK(!add(rar({{"four/mod.ini", ini}, {"../../out/f", text}})).error.empty());
        MHF_CHECK(!add(rar({{"four/mod.ini", ini}, {"four/f", text}}).substr(0, 90)).error.empty());
        MHF_CHECK(!fs::exists(library / "four") && !fs::exists(root / "out") && !fs::exists(library / "out"));
        const std::string locked = kRar + rar_block(vint(4) + vint(0) + vint(0) + vint(0) + vint(15) + std::string(16, 's'));
        MHF_CHECK(add(locked).error.find("password") != std::string::npos);
    }

    { // Files named by their number, without a mod.ini.
        write(root / "h/My mod/14F3.pac", "p");
        write(root / "h/My mod/readme.txt", "r");
        const Import in = import_mods(root / "h/My mod", library, Numbering::portable3, "ULJM05800");
        MHF_CHECK(in.added == std::vector<std::string>{"My_mod"});
        const Mod mod = read_mod(library / "My_mod", Numbering::portable3);
        MHF_CHECK(mod.name == "My mod" && mod.files.size() == 1 && mod.files.contains(0x14F3));
        MHF_CHECK(!import_mods(root / "h/My mod", library, Numbering::portable3_hd, "NPJB40001").error.empty());
        // Freedom's say which release each folder is for.
        write(root / "i/FDXDAT/NATIVEPSP/ULES00318/4411", "eu");
        write(root / "i/FDXDAT/NATIVEPSP/ULUS10084/4400", "us");
        const Import freedom = import_mods(root / "i", library, Numbering::plain, "ULES00318-FDX");
        MHF_CHECK(freedom.added.size() == 1);
        const Mod eu = read_mod(library / freedom.added.at(0), Numbering::plain);
        MHF_CHECK(eu.files.size() == 1 && eu.files.contains(4411));
        MHF_CHECK(!import_mods(root / "i", library, Numbering::plain, "ULJM05066").error.empty()); // not for this release
    }

    { // What is not a mod says what it is.
        write(root / "k/PSP/TEXTURES/ULUS10084/0000000012c44ad5f43f10a2.png", "t");
        MHF_CHECK(import_mods(root / "k", library, Numbering::plain, "ULUS10084").error.find("texture pack") != std::string::npos);
        write(root / "l/Plugin/plugin.prx", "p");
        MHF_CHECK(import_mods(root / "l", library, Numbering::unite_west, "ULES01213").error.find("plugin") != std::string::npos);
    }

    write(root / "j/readme.txt", "nothing");
    MHF_CHECK(!import_mods(root / "j", library, Numbering::portable3, "ULJM05800").error.empty());
    { // A 3DS game's, laid out for the console and for the emulators.
        const std::uint64_t title = 0x0004000000126100ull;
        const fs::path in = root / "title", titles = root / "library_title";
        write(in / "luma/titles/0004000000126100/romfs/arc/a.arc", "new");
        write(in / "luma/titles/0004000000126100/code.ips", "PATCHEOF");
        write(in / "luma/titles/0004000000126300/romfs/arc/a.arc", "another region's");
        write(in / "readme.txt", "read me");
        const Import both = import_title_mods(in, titles, title);
        MHF_CHECK(both.error.empty() && both.added == std::vector<std::string>{"title"});
        const Mod mod = read_mod(titles / "title", Numbering::title);
        MHF_CHECK(mod.problem.empty() && mod.name == "title" && mod.kind == "Files and code");
        MHF_CHECK(mod.replaced == std::vector<std::string>{"arc/a.arc"} && read(mod.title.romfs / "arc/a.arc") == "new");
        MHF_CHECK(!mod.title.patch.empty() && mod.title.code.empty());

        // An emulator's folder with two mods, an update's title id, and a name of the author's own.
        write(root / "two/Better roars/romfs/sound/b.bin", "b");
        write(root / "two/Hud/0004000E00126100/exefs/code.bin", "executable");
        write(root / "two/Hud/mod.ini", "[MOD INFO]\nName=ignored: not beside the parts\n");
        const Import two = import_title_mods(root / "two", titles, title);
        MHF_CHECK(two.error.empty() && two.added.size() == 2);
        const Mod roars = read_mod(titles / "Better_roars", Numbering::title), hud = read_mod(titles / "Hud", Numbering::title);
        MHF_CHECK(roars.name == "Better roars" && roars.kind == "Files");
        MHF_CHECK(hud.kind == "Code" && hud.replaced == std::vector<std::string>{"*code"});

        // The title's own folder, or its romfs, chosen by itself; an archive.
        MHF_CHECK(import_title_mods(in / "luma/titles/0004000000126100", titles, title).added == std::vector<std::string>{"title"});
        MHF_CHECK(import_title_mods(root / "two/Better roars/romfs", titles, title).added == std::vector<std::string>{"Better_roars"});
        write(root / "Pack.zip", zip({{"romfs/c.bin", "c", "c", crc32("c"), false}}));
        MHF_CHECK(import_title_mods(root / "Pack.zip", titles, title).added == std::vector<std::string>{"Pack"});

        // What cannot be used says why.
        const Import other = import_title_mods(in, titles, 0x0004000000126200ull);
        MHF_CHECK(other.added.empty() && other.error.find("region") != std::string::npos);
        write(root / "plugin/luma/plugins/0004000000126100/a.3gx", "x");
        MHF_CHECK(import_title_mods(root / "plugin", titles, title).error.find(".3gx") != std::string::npos);
        write(root / "nothing/readme.txt", "x");
        MHF_CHECK(!import_title_mods(root / "nothing", titles, title).error.empty());
    }
    { // a PS2 game's
        const fs::path discs = root / "library_disc";
        const std::set<std::string> there{"data.bin", "movie.afs", "readme.txt", "data.bin/0/5", "data.bin/0/77", "data.bin/0/9/3"};
        const auto on_disc = [&](const std::string &path) { return there.contains(path); };
        const auto add = [&](const fs::path &from) { return import_disc_mods(from, discs, "mhdos", on_disc); };
        const auto names = [](const Mod &mod) { return mod.replaced; };

        // Laid out as the disc, inside a folder that says nothing.
        write(root / "ps2/New sword/files/DATA.BIN/0/005.tm2", "five");
        write(root / "ps2/New sword/files/README.TXT", "new");
        const Import laid = add(root / "ps2/New sword");
        MHF_CHECK(laid.error.empty() && laid.added == std::vector<std::string>{"files"});
        const Mod files = read_mod(discs / "files", Numbering::disc);
        MHF_CHECK((files.problem.empty() && files.kind == "Files" && names(files) == std::vector<std::string>{"data.bin/0/5", "readme.txt"}));
        MHF_CHECK(read(files.disc_files.at("data.bin/0/5")) == "five");

        // Files with only their number are the main archive's; an archive of the player's; a picture is no file of the game.
        write(root / "loose/00000077.bin", "seventy-seven");
        write(root / "loose/1.png", "picture");
        MHF_CHECK(add(root / "loose").added == std::vector<std::string>{"loose"});
        MHF_CHECK((names(read_mod(discs / "loose", Numbering::disc)) == std::vector<std::string>{"data.bin/0/77"}));
        write(root / "Hud.zip", zip({{"disc/DATA.BIN/0/9/3", "x", "x", crc32("x"), false}}));
        MHF_CHECK(add(root / "Hud.zip").added == std::vector<std::string>{"Hud"});
        MHF_CHECK((names(read_mod(discs / "Hud", Numbering::disc)) == std::vector<std::string>{"data.bin/0/9/3"}));

        // With a mod.ini that says where its files go.
        write(root / "ini/mod.ini", "[MOD INFO]\nName=Named\nAuthor=Someone\nType=File\nFiles=a.bin;b.bin\nTarget=DATA.BIN/0/5;MOVIE.AFS\n");
        write(root / "ini/a.bin", "a");
        write(root / "ini/b.bin", "b");
        MHF_CHECK(add(root / "ini").added == std::vector<std::string>{"ini"});
        const Mod named = read_mod(discs / "ini", Numbering::disc);
        MHF_CHECK(named.problem.empty() && named.name == "Named" && named.author == "Someone" && read(named.disc_files.at("movie.afs")) == "b");
        fs::remove(discs / "ini/b.bin");
        MHF_CHECK(!read_mod(discs / "ini", Numbering::disc).problem.empty());

        // Patches of its code: a mod for each group of a file; with files, part of the mod.
        const std::string groups = "gametitle=Game\npatch=1,EE,00100000,word,1\n[Cheats\\Long \"day\"]\nauthor=Someone\ndescription=Longer\npatch=1,EE,00100004,word,2\n"
                                   "patch=1,EE,x,word,2\n[Empty]\nauthor=Nobody\n";
        write(root / "SLPM-66280_0123ABCD.pnach", groups);
        const auto patch = [&](std::uint32_t program) { return import_disc_mods(root / "SLPM-66280_0123ABCD.pnach", discs, "mhdos", on_disc, program); };
        MHF_CHECK(patch(1).error.find("another version") != std::string::npos);
        MHF_CHECK((patch(0x0123ABCD).added == std::vector<std::string>{"SLPM-66280_0123ABCD", "Long_day"}));
        const Mod day = read_mod(discs / "Long_day", Numbering::disc);
        MHF_CHECK(day.name == "Long day" && day.author == "Someone" && day.description == "Longer" && day.kind == "Code" && day.problem.empty());
        MHF_CHECK(day.patches.size() == 1 && read(day.patches.at(0)) == "patch=1,EE,00100004,word,2\n");
        write(root / "both/disc/README.TXT", "new");
        write(root / "both/patches/A.pnach", groups);
        MHF_CHECK(add(root / "both").added == std::vector<std::string>{"both"});
        const Mod both = read_mod(discs / "both", Numbering::disc);
        MHF_CHECK(both.kind == "Files and code" && both.patches.size() == 1 && both.disc_files.size() == 1);

        // What cannot be used says why.
        write(root / "absent/6.bin", "x");
        MHF_CHECK(add(root / "absent").error.find("does not have") != std::string::npos);
        write(root / "cheat/A.pnach", "patch=1");
        MHF_CHECK(add(root / "cheat").error.find("no changes") != std::string::npos);
        write(root / "whole/game.iso", "x");
        MHF_CHECK(add(root / "whole").error.find("whole disc") != std::string::npos);
    }
    fs::remove_all(root);
    return mhf::test::finish("test_mods");
}
