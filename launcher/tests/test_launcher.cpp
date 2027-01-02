// Launcher core tests (no game data needed). With MHF_TEST_ISO set to the player's ULES01213 image, also checks that
// a real copy is identified and verified (label requires_game_data; never run in CI).

#include "code_patch.hpp"
#include "fuc_config.hpp"
#include "graphics_cards.hpp"
#include "hash.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "install/data_dir.hpp"
#include "install/installer.hpp"
#include "json.hpp"
#include "launcher.hpp"
#include "param_sfo.hpp"
#include "platform.hpp"
#include "updater.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

#include "../../games/mh3u/wiki/wiki.hpp"
#include "../../games/mh4u/wiki/wiki.hpp"
#include "../../games/mhdos/wiki/wiki.hpp"
#include "host/wishlist.hpp"
#include "../../games/mhf1/wiki/wiki.hpp"
#include "../../games/mhf2/wiki/wiki.hpp"
#include "../../games/mhfu/wiki/wiki_extract.hpp"
#include "../../games/mhp3/wiki/wiki.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace mhf::launcher;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);                                     \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

static std::string sha1_of(const std::string &s) {
    Sha1 h;
    h.update(s.data(), s.size());
    const auto d = h.finish();
    return to_hex(d.data(), d.size());
}
static std::string sha256_of(const std::string &s) {
    Sha256 h;
    h.update(s.data(), s.size());
    const auto d = h.finish();
    return to_hex(d.data(), d.size());
}

// What Windows keeps for a program, and which card a log names.
void test_graphics_cards(const fs::path &folder) {
    namespace g = graphics;
    CHECK(g::with_choice("", "high") == "GpuPreference=2;" && g::with_choice("", "low") == "GpuPreference=1;");
    CHECK(g::with_choice("AutoHDREnable=1;GpuPreference=1;", "high") == "AutoHDREnable=1;GpuPreference=2;"); // the rest stays
    CHECK(g::with_choice("SpecificAdapter=4318&9861;GpuPreference=1073741824;", "low") == "GpuPreference=1;");
    CHECK(g::with_choice("AutoHDREnable=1;GpuPreference=2;", "auto") == "AutoHDREnable=1;" && g::with_choice("GpuPreference=2;", "auto").empty());
    CHECK(g::choice_in("AutoHDREnable=1;GpuPreference=2;") == "high" && g::choice_in("GpuPreference=1;") == "low");
    CHECK(g::choice_in("GpuPreference=0;") == "auto" && g::choice_in("") == "auto");

    const std::vector<std::string> known = {"NVIDIA GeForce RTX 4060 Ti", "NVIDIA GeForce RTX 4060", "AMD Radeon(TM) Graphics"};
    CHECK(g::card_in_log("[textures] AMD Radeon(TM) Graphics\n[gl] NVIDIA GeForce RTX 4060 Ti/PCIe/SSE2, 3.3.0 NVIDIA 617.42\n", known) == known[0]);
    CHECK(g::card_in_log("[gl] NVIDIA GeForce RTX 4060/PCIe/SSE2, 3.3.0\r\n", known) == known[1]);
    CHECK(g::card_in_log("OpenGL: AMD Radeon(TM) Graphics\n", known) == known[2]);
    CHECK(g::card_in_log("[vulkan] device: NVIDIA GeForce RTX 4060, Vulkan 1.4.0\n", known) == known[1]);
    CHECK(g::card_in_log("[gl] Mesa llvmpipe\n", known).empty() && g::card_in_log("", known).empty());
#if defined(_WIN32)
    // Written, kept through a second start, and taken back; a program with another choice of its own is left alone.
    const auto kept = [](const fs::path &program) {
        wchar_t text[256]{};
        DWORD size = sizeof text;
        const std::wstring name = fs::absolute(program).lexically_normal().make_preferred().wstring();
        const LSTATUS found = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", name.c_str(), RRF_RT_REG_SZ, nullptr, text, &size);
        return found == ERROR_SUCCESS ? std::wstring(text) : std::wstring();
    };
    const fs::path place = folder / "graphics", one = place / "one.exe", other = place / "other.exe";
    fs::create_directories(place);
    std::ofstream(one) << "x";
    std::ofstream(other) << "x";
    CHECK(g::apply(one, "auto") && kept(one).empty());
    CHECK(g::apply(one, "high") && g::apply(one, "high") && kept(one) == L"GpuPreference=2;");
    CHECK(g::apply(other, "low") && kept(other) == L"GpuPreference=1;");
    g::take_back(place, "high");
    CHECK(kept(one).empty() && kept(other) == L"GpuPreference=1;");
    g::take_back(place, "low");
    CHECK(kept(other).empty());
#endif
}

// A .wua (platforms/wiiu/runtime/wua_archive.cpp) with one game in a folder "game": its meta.xml with this title id and a
// program; with no title id, an empty archive. Its blocks are stored as they are.
static fs::path write_wua(const fs::path &path, const std::string &title_id) {
    const auto number = [](std::uint64_t value, int bytes) {
        std::string out;
        while (bytes-- > 0) out += static_cast<char>(value >> (8 * bytes) & 0xFF);
        return out;
    };
    std::string data = "<menu><title_id type=\"hexBinary\" length=\"8\">" + title_id + "</title_id></menu>";
    const std::size_t meta = data.size();
    data += "program";
    const std::size_t program = data.size() - meta;
    data.resize(65536);
    std::string names, tree;
    const auto name = [&](const std::string &text) {
        const std::uint64_t at = names.size();
        names += static_cast<char>(text.size()) + text;
        return at;
    };
    const auto folder = [&](std::uint64_t at, std::uint64_t first, std::uint64_t count) { tree += number(at, 4) + number(first, 4) + number(count, 4) + number(0, 4); };
    const auto file = [&](std::uint64_t at, std::uint64_t offset, std::uint64_t size) { tree += number(at | 0x80000000u, 4) + number(offset, 4) + number(size, 4) + number(0, 4); };
    folder(0x7FFFFFFF, 1, title_id.empty() ? 0 : 1);
    folder(name("game"), 2, 2);
    folder(name("meta"), 4, 1);
    folder(name("code"), 5, 1);
    file(name("meta.xml"), 0, meta);
    file(name("game.rpx"), meta, program);
    std::string records = number(0, 8);
    for (int i = 0; i < 16; ++i) records += number(65535, 2);
    std::string out = data, footer;
    for (const std::string &section : {records, names, tree}) {
        footer += number(out.size(), 8) + number(section.size(), 8);
        out += section;
    }
    footer = number(0, 8) + number(data.size(), 8) + footer;
    footer.resize(140);
    std::ofstream(path, std::ios::binary) << out << footer << "\x16\x9f\x52\xd6";
    return path;
}

int main(int argc, char **argv) {
    // The process test below starts this same program and expects it to return this code.
    if (argc > 2 && std::string(argv[1]) == "--exit-code") {
        std::printf("child ran\n");
        return std::atoi(argv[2]);
    }
    if (argc > 1 && std::string(argv[1]) == "--print-env") {
        for (const char *name : {"LD_LIBRARY_PATH", "GIO_EXTRA_MODULES", "MHF_RESTORE_ENV", "MHF_SYSTEM_LD_LIBRARY_PATH",
                                 "MHF_TEST_KEPT"}) {
            const char *value = std::getenv(name);
            std::printf("%s=%s\n", name, value != nullptr ? value : "(unset)");
        }
        return 0;
    }

    {
        const fs::path folder = fs::temp_directory_path() / "mhf-graphics-cards-test";
        fs::remove_all(folder);
        test_graphics_cards(folder);
        fs::remove_all(folder);
    }

    // Hashes: FIPS 180 test vectors.
    CHECK(sha1_of("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(sha1_of("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK(sha1_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    CHECK(sha256_of("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256_of(std::string(1000, 'a')) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");

    // JSON round trip, escapes and UTF-8.
    auto parsed = Json::parse(R"({"a":[1,2.5,true,null,"x\"y\\zé\n"],"b":{"c":"ñ"}})");
    CHECK(parsed.has_value());
    if (parsed) {
        CHECK((*parsed)["a"].as_array().size() == 5);
        CHECK((*parsed)["a"].as_array()[4].as_string() == "x\"y\\z\xc3\xa9\n");
        CHECK((*parsed)["b"]["c"].as_string() == "\xc3\xb1");
        auto again = Json::parse(parsed->dump());
        CHECK(again.has_value() && again->dump() == parsed->dump());
    }
    CHECK(!Json::parse("{\"a\":}").has_value());
    CHECK(!Json::parse("[1,2").has_value());
    CHECK(!Json::parse(std::string(200, '[')).has_value()); // depth limit

    // PARAM.SFO parsing of a synthetic table.
    {
        std::vector<std::uint8_t> sfo(0x60, 0);
        sfo[1] = 'P'; sfo[2] = 'S'; sfo[3] = 'F';
        sfo[4] = 1;
        sfo[8] = 0x24;  // key table
        sfo[12] = 0x30; // data table
        sfo[16] = 1;    // one entry
        // entry: key offset 0, format 0x0204, length 10, max 16, data offset 0
        sfo[20] = 0; sfo[22] = 0x04; sfo[23] = 0x02; sfo[24] = 10; sfo[28] = 16;
        const char key[] = "DISC_ID";
        std::copy(key, key + 8, sfo.begin() + 0x24);
        const char value[] = "ULES01213";
        std::copy(value, value + 10, sfo.begin() + 0x30);
        auto p = mhf::psp::ParamSfo::parse(sfo);
        CHECK(p.has_value() && p->string("DISC_ID") == "ULES01213");
        // A patched value longer than its stated length still reads to its NUL, within its reserved space.
        const char longer[] = "ULJM05500-FUC";
        std::copy(longer, longer + 14, sfo.begin() + 0x30);
        p = mhf::psp::ParamSfo::parse(sfo);
        CHECK(p.has_value() && p->string("DISC_ID") == "ULJM05500-FUC");
        sfo[28] = 12; // reserved space shorter than the text: cut there
        p = mhf::psp::ParamSfo::parse(sfo);
        CHECK(p.has_value() && p->string("DISC_ID") == "ULJM05500-FU");
        sfo[16] = 200; // entries beyond the buffer
        CHECK(!mhf::psp::ParamSfo::parse(sfo).has_value());
    }

    // Catalog comes from games/*/regions/*.toml.
    bool found = false;
    for (const auto &e : catalog()) found |= std::string(e.disc_id) == "ULES01213" && *e.overlay_files != '\0' && e.elf_size != 0;
    CHECK(found);

    // State, settings clamping, identity persistence.
    const fs::path dir = fs::temp_directory_path() / "mhf_launcher_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    // Processes: the launcher starts the game in its own folder and collects its output. The child changes directory
    // before it starts the program, so a relative program path has to keep working (Linux, where the launcher is often
    // run from the folder it was unzipped in).
    {
        const fs::path base = dir / "process";
        fs::create_directories(base);
        const fs::path log = base / "child.log";
        std::error_code ec;
        fs::path program = fs::relative(fs::path(argv[0]), fs::current_path(), ec);
        if (ec) program = fs::path(argv[0]);
        std::string error;
        auto child = platform::Process::start(program, {"--exit-code", "7"}, base, log, error);
        CHECK(child.has_value());
        if (child) CHECK(child->wait() == 7);
        CHECK(error.empty());
        std::ifstream in(log);
        std::string line;
        std::getline(in, line);
        CHECK(line == "child ran");

#if !defined(_WIN32)
        // The environment the launcher's first program changed for the window (starter_linux.cpp) goes back to what it
        // was for the programs the window starts: LD_LIBRARY_PATH restored, GIO_EXTRA_MODULES removed (it was not set),
        // and what it did not change kept.
        setenv("MHF_RESTORE_ENV", "LD_LIBRARY_PATH:GIO_EXTRA_MODULES", 1);
        setenv("LD_LIBRARY_PATH", "/tmp/.mhforever-test/lib:/opt/system", 1);
        setenv("MHF_SYSTEM_LD_LIBRARY_PATH", "/opt/system:/steam/ubuntu12_64", 1);
        setenv("GIO_EXTRA_MODULES", "/opt/bundle/gio", 1);
        unsetenv("MHF_SYSTEM_GIO_EXTRA_MODULES");
        setenv("MHF_TEST_KEPT", "kept", 1);
        auto env_child = platform::Process::start(program, {"--print-env"}, base, log, error);
        for (const char *name : {"MHF_RESTORE_ENV", "LD_LIBRARY_PATH", "MHF_SYSTEM_LD_LIBRARY_PATH", "GIO_EXTRA_MODULES",
                                 "MHF_TEST_KEPT"}) {
            unsetenv(name);
        }
        CHECK(env_child.has_value());
        if (env_child) CHECK(env_child->wait() == 0);
        std::ifstream env_in(log);
        const std::string env_text((std::istreambuf_iterator<char>(env_in)), std::istreambuf_iterator<char>());
        CHECK(env_text == "LD_LIBRARY_PATH=/opt/system:/steam/ubuntu12_64\nGIO_EXTRA_MODULES=(unset)\n"
                          "MHF_RESTORE_ENV=(unset)\nMHF_SYSTEM_LD_LIBRARY_PATH=(unset)\nMHF_TEST_KEPT=kept\n");
#endif
    }

    // HKDF-SHA256 with an empty salt: RFC 5869 test case 3 (the first 32 bytes of its output).
    {
        const std::string ikm(22, '\x0b');
        const auto okm = hkdf_sha256(ikm.data(), ikm.size(), "");
        CHECK(to_hex(okm.data(), okm.size()) == "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d");
    }

    std::string code;
    {
        Launcher l(dir, dir);
        Json s = l.state();
        code = s["nostrKey"].as_string(); // the friends identity, derived from the seed
        CHECK(std::regex_match(code, std::regex("^[0-9a-f]{64}$")));
        CHECK(s["friends"].as_array().empty() && s["blocked"].as_array().empty());
        CHECK(s["settings"]["friendRelays"].as_array().size() == 5);
        // Friends: what is not a friend is dropped, a key listed twice is kept once, the list survives a restart.
        Json friends(Json::Array{}), blocked(Json::Array{});
        Json one;
        one["key"] = std::string(64, 'a');
        one["name"] = "Rathalos\x01 rider";
        one["added"] = 1761800000;
        friends.array().push_back(one);
        friends.array().push_back(one);
        Json bad;
        bad["key"] = std::string(64, 'G');
        friends.array().push_back(bad);
        blocked.array().push_back(std::string(64, 'b'));
        blocked.array().push_back("not a key");
        l.set_friends(friends, blocked);
        const Json after = l.state();
        CHECK(after["friends"].as_array().size() == 1 && after["friends"].as_array()[0]["name"].as_string() == "Rathalos rider");
        CHECK(after["blocked"].as_array().size() == 1);
        // Relays: wss:// only, else the list is ignored.
        Json relays;
        relays["friendRelays"] = Json(Json::Array{Json("wss://relay.example.org")});
        l.set_settings(relays);
        CHECK(l.state()["settings"]["friendRelays"].as_array().size() == 1);
        relays["friendRelays"] = Json(Json::Array{Json("http://relay.example.org")});
        l.set_settings(relays);
        CHECK(l.state()["settings"]["friendRelays"].as_array()[0].as_string() == "wss://relay.example.org");
        CHECK(s["pseudonym"].as_string() == "Hunter");
        Json partial;
        partial["scale"] = 11;
        partial["musicVolume"] = -5;
        partial["fullscreen"] = true;
        partial["fps"] = 100; // snaps to a multiple of 30
        l.set_settings(partial);
        l.set_pseudonym("Rathalos\x01Slayer");
        s = l.state();
        CHECK(s["settings"]["scale"].as_number() == 10);
        CHECK(s["settings"]["musicVolume"].as_number() == 0);
        CHECK(s["settings"]["fullscreen"].as_bool());
        CHECK(s["settings"]["fps"].as_number() == 90);
        Json fast;
        fast["fps"] = 500;
        l.set_settings(fast);
        CHECK(l.state()["settings"]["fps"].as_number() == 180);
        Json slow;
        slow["fps"] = 5;
        l.set_settings(slow);
        CHECK(l.state()["settings"]["fps"].as_number() == 30);
        Json back;
        back["fps"] = 90;
        l.set_settings(back);
        // HUD size: the in-game menu's steps of 10, from 50 to 100.
        CHECK(l.state()["settings"]["hudSize"].as_number() == 100);
        Json hud;
        hud["hudSize"] = 73;
        l.set_settings(hud);
        CHECK(l.state()["settings"]["hudSize"].as_number() == 70);
        Json tiny;
        tiny["hudSize"] = 10;
        l.set_settings(tiny);
        CHECK(l.state()["settings"]["hudSize"].as_number() == 50);
        // True weapon values: off by default, a bool turns it on, anything else is ignored.
        CHECK(!s["settings"]["trueWeaponValues"].as_bool(true));
        Json true_values;
        true_values["trueWeaponValues"] = true;
        l.set_settings(true_values);
        CHECK(l.state()["settings"]["trueWeaponValues"].as_bool());
        true_values["trueWeaponValues"] = "no";
        l.set_settings(true_values);
        CHECK(l.state()["settings"]["trueWeaponValues"].as_bool());
        // Fast supply box: off by default, a bool turns it on, anything else is ignored.
        CHECK(!l.state()["settings"]["fastSupplyBox"].as_bool(true));
        Json fast_box;
        fast_box["fastSupplyBox"] = true;
        l.set_settings(fast_box);
        CHECK(l.state()["settings"]["fastSupplyBox"].as_bool());
        fast_box["fastSupplyBox"] = "no";
        l.set_settings(fast_box);
        CHECK(l.state()["settings"]["fastSupplyBox"].as_bool());
        // Fast transitions: off by default, a bool turns it on, anything else is ignored.
        CHECK(!l.state()["settings"]["fastTransitions"].as_bool(true));
        Json transitions;
        transitions["fastTransitions"] = true;
        l.set_settings(transitions);
        CHECK(l.state()["settings"]["fastTransitions"].as_bool());
        transitions["fastTransitions"] = "no";
        l.set_settings(transitions);
        CHECK(l.state()["settings"]["fastTransitions"].as_bool());
        // Item and equipment sets: off by default, a bool turns them on, anything else is ignored.
        CHECK(!l.state()["settings"]["hallChat"].as_bool(true));
        Json chat;
        chat["hallChat"] = true;
        l.set_settings(chat);
        CHECK(l.state()["settings"]["hallChat"].as_bool());
        chat["hallChat"] = "no";
        l.set_settings(chat);
        CHECK(l.state()["settings"]["hallChat"].as_bool());
        // The weapon tree: 0 off (the default), 1 the weapons discovered, 2 every weapon; the switch it was still counts.
        CHECK(l.state()["settings"]["weaponTree"].as_number(-1) == 0);
        Json weapon_tree;
        weapon_tree["weaponTree"] = 2;
        l.set_settings(weapon_tree);
        CHECK(l.state()["settings"]["weaponTree"].as_number() == 2);
        weapon_tree["weaponTree"] = "no";
        l.set_settings(weapon_tree);
        CHECK(l.state()["settings"]["weaponTree"].as_number() == 2);
        weapon_tree["weaponTree"] = true;
        l.set_settings(weapon_tree);
        CHECK(l.state()["settings"]["weaponTree"].as_number() == 1);
        weapon_tree["weaponTree"] = 9;
        l.set_settings(weapon_tree);
        CHECK(l.state()["settings"]["weaponTree"].as_number() == 2);
        CHECK(!l.state()["settings"]["questReturn"].as_bool(true));
        Json quest_return;
        quest_return["questReturn"] = true;
        l.set_settings(quest_return);
        CHECK(l.state()["settings"]["questReturn"].as_bool());
        quest_return["questReturn"] = "no";
        l.set_settings(quest_return);
        CHECK(l.state()["settings"]["questReturn"].as_bool());
        CHECK(!l.state()["settings"]["hideHelmet"].as_bool(true));
        Json hide_helmet;
        hide_helmet["hideHelmet"] = true;
        l.set_settings(hide_helmet);
        CHECK(l.state()["settings"]["hideHelmet"].as_bool());
        hide_helmet["hideHelmet"] = "no";
        l.set_settings(hide_helmet);
        CHECK(l.state()["settings"]["hideHelmet"].as_bool());
        CHECK(!l.state()["settings"]["sendAllToBox"].as_bool(true));
        Json send_all;
        send_all["sendAllToBox"] = true;
        l.set_settings(send_all);
        CHECK(l.state()["settings"]["sendAllToBox"].as_bool());
        send_all["sendAllToBox"] = "no";
        l.set_settings(send_all);
        CHECK(l.state()["settings"]["sendAllToBox"].as_bool());
        CHECK(!l.state()["settings"]["hallSmithy"].as_bool(true));
        Json hall_smithy;
        hall_smithy["hallSmithy"] = true;
        l.set_settings(hall_smithy);
        CHECK(l.state()["settings"]["hallSmithy"].as_bool());
        CHECK(!l.state()["settings"]["keyQuests"].as_bool(true));
        Json key_quests;
        key_quests["keyQuests"] = true;
        l.set_settings(key_quests);
        CHECK(l.state()["settings"]["keyQuests"].as_bool());
        key_quests["keyQuests"] = "no";
        l.set_settings(key_quests);
        CHECK(l.state()["settings"]["keyQuests"].as_bool());
        // The graphics card is the launcher's own setting, the same for every game: one of three words.
        CHECK(l.graphics_choice() == "auto" && l.state()["graphicsCards"].is_array());
        Json graphics_card;
        graphics_card["graphicsCard"] = "high";
        l.set_settings(graphics_card);
        CHECK(l.graphics_choice() == "high" && l.state()["settings"]["graphicsCard"].as_string() == "high");
        graphics_card["graphicsCard"] = "best";
        l.set_settings(graphics_card);
        CHECK(l.graphics_choice() == "high");
        graphics_card["graphicsCard"] = "auto";
        l.set_settings(graphics_card);
        CHECK(l.graphics_choice() == "auto");
        CHECK(!l.state()["settings"]["fpsCounter"].as_bool(true));
        Json fps_counter;
        fps_counter["fpsCounter"] = true;
        l.set_settings(fps_counter);
        CHECK(l.state()["settings"]["fpsCounter"].as_bool());
        fps_counter["fpsCounter"] = "no";
        l.set_settings(fps_counter);
        CHECK(l.state()["settings"]["fpsCounter"].as_bool());
        CHECK(!l.state()["settings"]["loadouts"].as_bool(true));
        Json loadouts;
        loadouts["loadouts"] = true;
        l.set_settings(loadouts);
        CHECK(l.state()["settings"]["loadouts"].as_bool());
        loadouts["loadouts"] = "no";
        l.set_settings(loadouts);
        CHECK(l.state()["settings"]["loadouts"].as_bool());
        // Smithy browsing: off by default, a bool turns it on, anything else is ignored.
        CHECK(!l.state()["settings"]["smithyBrowse"].as_bool(true));
        Json smithy;
        smithy["smithyBrowse"] = true;
        l.set_settings(smithy);
        CHECK(l.state()["settings"]["smithyBrowse"].as_bool());
        smithy["smithyBrowse"] = "no";
        l.set_settings(smithy);
        CHECK(l.state()["settings"]["smithyBrowse"].as_bool());
        // Smithy layout: off by default, a bool turns it on, anything else is ignored.
        CHECK(!l.state()["settings"]["smithyLayout"].as_bool(true));
        Json layout;
        layout["smithyLayout"] = true;
        l.set_settings(layout);
        CHECK(l.state()["settings"]["smithyLayout"].as_bool());
        layout["smithyLayout"] = "no";
        l.set_settings(layout);
        CHECK(l.state()["settings"]["smithyLayout"].as_bool());
        // Analog camera: off by default, a bool turns it on, anything else is ignored.
        CHECK(!l.state()["settings"]["analogCamera"].as_bool(true));
        Json camera;
        camera["analogCamera"] = true;
        l.set_settings(camera);
        CHECK(l.state()["settings"]["analogCamera"].as_bool());
        camera["analogCamera"] = "no";
        l.set_settings(camera);
        CHECK(l.state()["settings"]["analogCamera"].as_bool());
        // Its turn and tilt speeds: 100% by default, kept to 50..200 in steps of 10.
        CHECK(l.state()["settings"]["analogCameraTurnSpeed"].as_number() == 100);
        CHECK(l.state()["settings"]["analogCameraTiltSpeed"].as_number() == 100);
        Json speeds;
        speeds["analogCameraTurnSpeed"] = 147;
        speeds["analogCameraTiltSpeed"] = 500;
        l.set_settings(speeds);
        CHECK(l.state()["settings"]["analogCameraTurnSpeed"].as_number() == 150);
        CHECK(l.state()["settings"]["analogCameraTiltSpeed"].as_number() == 200);
        speeds["analogCameraTurnSpeed"] = 10;
        speeds["analogCameraTiltSpeed"] = 100;
        l.set_settings(speeds);
        CHECK(l.state()["settings"]["analogCameraTurnSpeed"].as_number() == 50);
        CHECK(l.state()["settings"]["analogCameraTiltSpeed"].as_number() == 100);
        // And the aim's: kept to 20..200.
        CHECK(l.state()["settings"]["analogAimSpeed"].as_number() == 100);
        speeds["analogAimSpeed"] = 44;
        l.set_settings(speeds);
        CHECK(l.state()["settings"]["analogAimSpeed"].as_number() == 40);
        speeds["analogAimSpeed"] = 1;
        l.set_settings(speeds);
        CHECK(l.state()["settings"]["analogAimSpeed"].as_number() == 20);
        // Mouse camera: off by default, a bool turns it on; its sensitivity 100% by default, kept to 25..300 in steps of 25.
        CHECK(!l.state()["settings"]["mouseCamera"].as_bool(true));
        CHECK(l.state()["settings"]["mouseCameraSpeed"].as_number() == 100);
        Json mouse;
        mouse["mouseCamera"] = true;
        mouse["mouseCameraSpeed"] = 140;
        l.set_settings(mouse);
        CHECK(l.state()["settings"]["mouseCamera"].as_bool());
        CHECK(l.state()["settings"]["mouseCameraSpeed"].as_number() == 150);
        mouse["mouseCamera"] = "no";
        mouse["mouseCameraSpeed"] = 1000;
        l.set_settings(mouse);
        CHECK(l.state()["settings"]["mouseCamera"].as_bool());
        CHECK(l.state()["settings"]["mouseCameraSpeed"].as_number() == 300);
        mouse["mouseCameraSpeed"] = 0;
        l.set_settings(mouse);
        CHECK(l.state()["settings"]["mouseCameraSpeed"].as_number() == 25);
        // Texture filtering: auto by default, accepts auto/linear/nearest, ignores anything else, and stays compatible with legacy smoothTextures.
        CHECK(l.state()["settings"]["textureFilter"].as_string() == "auto");
        {
            Json tf;
            tf["textureFilter"] = "nearest";
            l.set_settings(tf);
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "nearest");
            CHECK(!l.state()["settings"]["smoothTextures"].as_bool(true));
            tf["textureFilter"] = "linear";
            l.set_settings(tf);
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "linear");
            CHECK(l.state()["settings"]["smoothTextures"].as_bool());
            for (const Json &bad : {Json("bilinear"), Json("AUTO"), Json(42), Json(true)}) {
                Json bad_tf;
                bad_tf["textureFilter"] = bad;
                l.set_settings(bad_tf);
                CHECK(l.state()["settings"]["textureFilter"].as_string() == "linear");
            }
            // Legacy smoothTextures writes map to linear / auto, while an explicit textureFilter wins over smoothTextures.
            Json legacy;
            legacy["smoothTextures"] = false;
            l.set_settings(legacy);
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "auto");
            legacy["smoothTextures"] = true;
            l.set_settings(legacy);
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "linear");
            Json both;
            both["textureFilter"] = "nearest";
            both["smoothTextures"] = true;
            l.set_settings(both);
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "nearest");
            CHECK(!l.state()["settings"]["smoothTextures"].as_bool(true));
            Json reset;
            reset["textureFilter"] = "auto";
            l.set_settings(reset);
        }

        // Texture pack filtering: mipmaps off and anisotropy 16x by default; anisotropy snaps to 1, 2, 4, 8 or 16.
        CHECK(!l.state()["settings"]["packMipmaps"].as_bool(true));
        CHECK(l.state()["settings"]["anisotropy"].as_number() == 16);
        Json filtering;
        filtering["packMipmaps"] = true;
        filtering["anisotropy"] = 5;
        l.set_settings(filtering);
        CHECK(l.state()["settings"]["packMipmaps"].as_bool());
        CHECK(l.state()["settings"]["anisotropy"].as_number() == 4);
        filtering["anisotropy"] = 0;
        l.set_settings(filtering);
        CHECK(l.state()["settings"]["anisotropy"].as_number() == 1);
        filtering["anisotropy"] = 64;
        l.set_settings(filtering);
        CHECK(l.state()["settings"]["anisotropy"].as_number() == 16);
        filtering["packMipmaps"] = false;
        l.set_settings(filtering);
        // Projected shadows: off, whole map, low quality and darkness 50 by default; quality 0..2, darkness 0..100.
        CHECK(!l.state()["settings"]["projectedShadows"].as_bool(true));
        CHECK(l.state()["settings"]["wholeMapShadows"].as_bool(false));
        CHECK(l.state()["settings"]["shadowQuality"].as_number() == 0);
        CHECK(l.state()["settings"]["shadowDarkness"].as_number() == 50);
        Json shadows;
        shadows["projectedShadows"] = true;
        shadows["wholeMapShadows"] = false;
        shadows["shadowQuality"] = 7;
        shadows["shadowDarkness"] = -20;
        l.set_settings(shadows);
        CHECK(l.state()["settings"]["projectedShadows"].as_bool());
        CHECK(!l.state()["settings"]["wholeMapShadows"].as_bool(true));
        CHECK(l.state()["settings"]["shadowQuality"].as_number() == 2);
        CHECK(l.state()["settings"]["shadowDarkness"].as_number() == 0);
        shadows["projectedShadows"] = false;
        shadows["wholeMapShadows"] = true;
        shadows["shadowQuality"] = 0;
        shadows["shadowDarkness"] = 50;
        l.set_settings(shadows);
        // Widescreen: off by default, a bool turns it on.
        CHECK(!l.state()["settings"]["widescreen"].as_bool(true));
        Json wide;
        wide["widescreen"] = true;
        l.set_settings(wide);
        CHECK(l.state()["settings"]["widescreen"].as_bool());
        wide["widescreen"] = "yes";
        l.set_settings(wide);
        CHECK(l.state()["settings"]["widescreen"].as_bool()); // not a bool: unchanged
        wide["widescreen"] = false;
        l.set_settings(wide);
        CHECK(!l.state()["settings"]["skipIntro"].as_bool(true)); // the intro plays unless asked
        CHECK(!l.state()["settings"]["gatheringAssistance"].as_bool(true));
        Json gathering;
        gathering["gatheringAssistance"] = true;
        l.set_settings(gathering);
        CHECK(l.state()["settings"]["gatheringAssistance"].as_bool());
        gathering["gatheringAssistance"] = "no";
        l.set_settings(gathering);
        CHECK(l.state()["settings"]["gatheringAssistance"].as_bool());
        // Hunting horn songs: off by default, a bool turns them on, anything else is ignored.
        CHECK(!l.state()["settings"]["hornSongs"].as_bool(true));
        Json horn;
        horn["hornSongs"] = true;
        l.set_settings(horn);
        CHECK(l.state()["settings"]["hornSongs"].as_bool());
        horn["hornSongs"] = "no";
        l.set_settings(horn);
        CHECK(l.state()["settings"]["hornSongs"].as_bool());
        // Their place: next to the horn's note sheet by default, one of the known names, anything else ignored.
        CHECK(l.state()["settings"]["hornSongsPlace"].as_string() == "next-to-sheet");
        Json place;
        place["hornSongsPlace"] = "bottom-left";
        l.set_settings(place);
        CHECK(l.state()["settings"]["hornSongsPlace"].as_string() == "bottom-left");
        place["hornSongsPlace"] = "middle";
        l.set_settings(place);
        CHECK(l.state()["settings"]["hornSongsPlace"].as_string() == "bottom-left");
        place["hornSongsPlace"] = "custom:120,200"; // dragged there in the game
        l.set_settings(place);
        CHECK(l.state()["settings"]["hornSongsPlace"].as_string() == "custom:120,200");
        place["hornSongsPlace"] = "custom:900,20"; // off the screen
        l.set_settings(place);
        CHECK(l.state()["settings"]["hornSongsPlace"].as_string() == "custom:120,200");
        CHECK(s["pseudonym"].as_string() == "RathalosSlayer");

        // Language: one of the disc's languages, or "ask" (empty) for the game's own language screen. Anything else is
        // ignored, as the game ignores a language its disc does not offer.
        CHECK(l.state()["settings"]["language"].as_string().empty());
        Json spanish;
        spanish["language"] = "es";
        l.set_settings(spanish);
        CHECK(l.state()["settings"]["language"].as_string() == "es");
        Json unknown_language;
        unknown_language["language"] = "xx";
        l.set_settings(unknown_language);
        CHECK(l.state()["settings"]["language"].as_string() == "es");
        Json not_a_language;
        not_a_language["language"] = 3;
        l.set_settings(not_a_language);
        CHECK(l.state()["settings"]["language"].as_string() == "es");

        // Keyboard bindings: defaults, a change, a button left without a key, and input the launcher ignores.
        s = l.state();
        CHECK(s["settings"]["keys"]["south"].as_string() == "KeyK");
        CHECK(s["settings"]["keys"]["stick_up"].as_string() == "KeyW");
        Json keys;
        keys["south"] = "KeyZ";
        keys["select"] = "";                  // deliberately unbound
        keys["jump"] = "KeyP";                // not a button of the pad
        keys["north"] = std::string(40, 'X'); // not a key code
        keys["start"] = 5;                    // not a string
        Json edited;
        edited["keys"] = keys;
        l.set_settings(edited);
        const Json state = l.state(); // a copy: the members of a temporary would not outlive this line
        const Json &saved = state["settings"]["keys"];
        CHECK(saved["south"].as_string() == "KeyZ");
        CHECK(saved["select"].as_string().empty());
        CHECK(saved["north"].as_string() == "KeyI");
        CHECK(saved["start"].as_string() == "Enter");
        CHECK(!saved.has("jump"));

        CHECK(l.state()["settings"]["shareFriendLocation"].as_bool());
        Json privacy;
        privacy["shareFriendLocation"] = false;
        l.set_settings(privacy);
        CHECK(!Launcher(dir, dir).state()["settings"]["shareFriendLocation"].as_bool());
        // Discord: the copy being played, unless the player turned it off. A launcher setting, the same for every copy.
        CHECK(l.playing("ULES01213", 5) && l.playing("ULES01213", 5)->details == "MH: Freedom Unite" && l.playing("ULES01213", 5)->since == 5);
        CHECK(!l.playing("no such disc", 5));
        Json hidden;
        hidden["discordPresence"] = false;
        l.set_settings(hidden);
        CHECK(!l.playing("ULES01213", 5) && !Launcher(dir, dir).playing("ULES01213", 5));

        // The online server: an address is kept, anything else is refused.
        CHECK(state["settings"]["adhocServer"].as_string().empty());
        for (const char *bad : {"has space", "a/b", ":27312", "host:", "host:0", "host:65535", "host:70000", "host:12x", "ho$t"}) {
            Json bad_edit;
            bad_edit["adhocServer"] = bad;
            l.set_settings(bad_edit);
            CHECK(l.state()["settings"]["adhocServer"].as_string().empty());
        }
        Json server_edit;
        server_edit["adhocServer"] = "relay.example.org:27400";
        l.set_settings(server_edit);
        CHECK(l.state()["settings"]["adhocServer"].as_string() == "relay.example.org:27400");

        // The VPN server: its address is checked as any server's, its certificate has to be one, and is kept for this user alone.
        {
            Json edit;
            edit["vpnHost"] = "no good";
            l.set_settings(edit);
            CHECK(l.state()["settings"]["vpnHost"].as_string().empty());
            edit["vpnHost"] = "10.1.2.3";
            l.set_settings(edit);
            CHECK(l.state()["settings"]["vpnHost"].as_string() == "10.1.2.3");
            const auto given = dir / "hunter.ovpn";
            std::ofstream(given) << "hello\n";
            CHECK(!l.set_vpn_certificate(given).empty() && !std::filesystem::exists(l.vpn_file()));
            std::ofstream(given) << "client\nremote vpn.example 1194\n";
            CHECK(l.set_vpn_certificate(given).empty());
            CHECK(l.state()["settings"]["vpnCertificate"].as_string() == "hunter.ovpn");
#if !defined(_WIN32)
            CHECK((std::filesystem::status(l.vpn_file()).permissions() & std::filesystem::perms(077)) == std::filesystem::perms::none);
#endif
            CHECK(l.set_vpn_certificate({}).empty() && !std::filesystem::exists(l.vpn_file()));
            CHECK(l.state()["settings"]["vpnCertificate"].as_string().empty());
        }

        // The private room: a code is kept in the game's form, anything else is refused, "" goes back to the public halls.
        CHECK(state["settings"]["adhocRoom"].as_string().empty());
        Json room_edit;
        room_edit["adhocRoom"] = "k7qf-29xm";
        l.set_settings(room_edit);
        CHECK(l.state()["settings"]["adhocRoom"].as_string() == "K7QF29XM");
        for (const char *bad : {"K7QF29X", "K7QF29XMM", "K7QF29XU", "room"}) {
            Json bad_edit;
            bad_edit["adhocRoom"] = bad;
            l.set_settings(bad_edit);
            CHECK(l.state()["settings"]["adhocRoom"].as_string() == "K7QF29XM");
        }
        room_edit["adhocRoom"] = "";
        l.set_settings(room_edit);
        CHECK(l.state()["settings"]["adhocRoom"].as_string().empty());

        // Controller bindings: defaults, a change with several sources, an unbound button, and input the launcher ignores.
        CHECK(state["settings"]["pad"]["south"].as_string() == "south");
        CHECK(state["settings"]["pad"]["left_shoulder"].as_string() == "left_shoulder+left_trigger");
        CHECK(state["padDefaults"]["select"].as_string() == "back");
        Json pad;
        pad["south"] = "dpad_up+right_trigger";
        pad["east"] = "";                // deliberately unbound
        pad["west"] = "banana";          // not a source
        pad["north"] = "south+nothing";  // one part is not a source
        pad["start"] = 5;                // not a string
        pad["stick"] = "right";
        pad["jump"] = "south";           // not a button of the pad
        Json pad_edit;
        pad_edit["pad"] = pad;
        l.set_settings(pad_edit);
        const Json pad_state = l.state();
        const Json &pad_saved = pad_state["settings"]["pad"];
        CHECK(pad_saved["south"].as_string() == "dpad_up+right_trigger");
        CHECK(pad_saved["east"].as_string().empty());
        CHECK(pad_saved["west"].as_string() == "west");
        CHECK(pad_saved["north"].as_string() == "north");
        CHECK(pad_saved["start"].as_string() == "start");
        CHECK(pad_saved["stick"].as_string() == "right");
        CHECK(!pad_saved.has("jump"));

        // What the player changed in the game's own menu comes back through a file the game writes.
        {
            std::ofstream(l.controls_file()) << "keymap=south=KeyZ,select=,west=KeyX,start=Space,jump=KeyP,north=" << std::string(40, 'Y')
                                             << "\npadmap=south=dpad_up+right_trigger,up=south,west=banana,stick=right\nunknown=1\nroom=AB12-CD34\nserver=psp.mgn.pub"
                                             << "\nmusic-volume=40\nsfx-volume=35\n";
        }
        l.import_game_controls();
        const Json from_game = l.state();
        CHECK(from_game["settings"]["keys"]["west"].as_string() == "KeyX");
        CHECK(from_game["settings"]["keys"]["start"].as_string() == "Space");
        CHECK(from_game["settings"]["keys"]["north"].as_string() == "KeyI"); // not a key code: unchanged
        CHECK(from_game["settings"]["pad"]["up"].as_string() == "south");
        CHECK(from_game["settings"]["pad"]["west"].as_string() == "west");   // not a source: unchanged
        CHECK(from_game["settings"]["pad"]["stick"].as_string() == "right");
        CHECK(from_game["settings"]["adhocRoom"].as_string() == "AB12CD34"); // the room chosen in the game's Online tab
        CHECK(from_game["settings"]["adhocServer"].as_string() == "psp.mgn.pub"); // and the server
        CHECK(from_game["settings"]["musicVolume"].as_number() == 40); // the volumes set in the game's Audio tab
        CHECK(from_game["settings"]["sfxVolume"].as_number() == 35);
        CHECK(!fs::exists(l.controls_file())); // taken over: the file is gone
        {
            std::ofstream(l.controls_file()) << "room=\nserver=bad host!\nmusic-volume=150\nsfx-volume=loud\n"; // back to the public halls in the game
        }
        l.import_game_controls();
        CHECK(l.state()["settings"]["adhocRoom"].as_string().empty());
        CHECK(l.state()["settings"]["adhocServer"].as_string() == "psp.mgn.pub"); // not a server: unchanged
        CHECK(l.state()["settings"]["musicVolume"].as_number() == 100); // kept within 0..100
        CHECK(l.state()["settings"]["sfxVolume"].as_number() == 35);    // not a number: unchanged
        // The options the game's menu changes while playing come back under the launcher's names; others are ignored.
        const bool true_values_before = l.state()["settings"]["trueWeaponValues"].as_bool();
        {
            std::ofstream(l.controls_file()) << "horn-songs=true\nhud-size=70\noption.fastSupplyBox=true\noption.analogCamera=true\n"
                                             << "option.analogCameraTurnSpeed=140\noption.analogCameraTiltSpeed=999\n"
                                             << "option.trueWeaponValues=maybe\noption.copyImage=true\n"
                                             << "option.packMipmaps=true\noption.anisotropy=8\n"
                                             << "option.projectedShadows=true\noption.wholeMapShadows=false\n"
                                             << "option.shadowQuality=1\noption.shadowDarkness=70\n"
                                             << "option.widescreen=true\noption.gatheringAssistance=false\n";
        }
        l.import_game_controls();
        CHECK(l.state()["settings"]["packMipmaps"].as_bool()); // the texture pack filtering from the Video tab
        CHECK(l.state()["settings"]["anisotropy"].as_number() == 8);
        CHECK(l.state()["settings"]["projectedShadows"].as_bool()); // the shadows' settings from the Video tab
        CHECK(!l.state()["settings"]["wholeMapShadows"].as_bool(true));
        CHECK(l.state()["settings"]["shadowQuality"].as_number() == 1);
        CHECK(l.state()["settings"]["shadowDarkness"].as_number() == 70);
        CHECK(l.state()["settings"]["widescreen"].as_bool()); // widescreen from the Video tab
        CHECK(l.state()["settings"]["hornSongs"].as_bool());
        CHECK(l.state()["settings"]["hudSize"].as_number() == 70);
        CHECK(l.state()["settings"]["fastSupplyBox"].as_bool());
        CHECK(l.state()["settings"]["analogCamera"].as_bool());
        CHECK(l.state()["settings"]["analogCameraTurnSpeed"].as_number() == 140);
        CHECK(l.state()["settings"]["analogCameraTiltSpeed"].as_number() == 200); // kept within 50..200
        CHECK(l.state()["settings"]["trueWeaponValues"].as_bool() == true_values_before); // not a switch: unchanged
        CHECK(!l.state()["settings"]["copyImage"].as_bool(true));                // not one the game changes

        CHECK(!l.state()["settings"]["gatheringAssistance"].as_bool(true));
        CHECK(!l.state()["settings"]["smaa"].as_bool(true));
        {
            Json smaa_edit;
            smaa_edit["smaa"] = true;
            l.set_settings(smaa_edit);
            CHECK(l.state()["settings"]["smaa"].as_bool());
            Json bad_str;
            bad_str["smaa"] = "yes";
            l.set_settings(bad_str);
            CHECK(l.state()["settings"]["smaa"].as_bool());
            Json bad_num;
            bad_num["smaa"] = 1;
            l.set_settings(bad_num);
            CHECK(l.state()["settings"]["smaa"].as_bool());
            smaa_edit["smaa"] = false;
            l.set_settings(smaa_edit);
            CHECK(!l.state()["settings"]["smaa"].as_bool(true));
        }
        std::ofstream(l.controls_file()) << "option.gatheringAssistance=true\noption.textureFilter=nearest\noption.smaa=true\n";
        l.import_game_controls();
        CHECK(l.state()["settings"]["gatheringAssistance"].as_bool());
        CHECK(l.state()["settings"]["textureFilter"].as_string() == "nearest");
        CHECK(l.state()["settings"]["smaa"].as_bool());
        std::ofstream(l.controls_file()) << "option.textureFilter=bogus\noption.smaa=bogus\n";
        l.import_game_controls();
        CHECK(l.state()["settings"]["textureFilter"].as_string() == "nearest");
        CHECK(l.state()["settings"]["smaa"].as_bool());
        std::ofstream(l.controls_file()) << "option.weaponTree=1\n"; // what the in-game menu chose
        l.import_game_controls();
        CHECK(l.state()["settings"]["weaponTree"].as_number() == 1);
        std::ofstream(l.controls_file()) << "option.smaa=false\n";
        l.import_game_controls();
        CHECK(!l.state()["settings"]["smaa"].as_bool(true));
        std::ofstream(l.controls_file()) << "option.smaa=true\n";
        l.import_game_controls();
        CHECK(l.state()["settings"]["smaa"].as_bool());
        auto plan = l.plan_launch("mhfu");
        CHECK(!plan.error.empty()); // no game files here
    }
    {
        Launcher again(dir, dir); // reloads launcher.json
        CHECK(again.state()["nostrKey"].as_string() == code);
        CHECK(again.state()["friends"].as_array().size() == 1);
        CHECK(again.state()["settings"]["fullscreen"].as_bool());
        CHECK(again.state()["settings"]["fps"].as_number() == 90);
        CHECK(again.state()["settings"]["gatheringAssistance"].as_bool());
        CHECK(again.state()["settings"]["textureFilter"].as_string() == "nearest");
        CHECK(again.state()["settings"]["smaa"].as_bool());
        CHECK(again.state()["settings"]["sfxVolume"].as_number() == 35); // the game's volume survives a restart
        CHECK(again.state()["settings"]["language"].as_string() == "es");
        CHECK(again.state()["settings"]["keys"]["south"].as_string() == "KeyZ");
        CHECK(again.state()["settings"]["keys"]["select"].as_string().empty());
        CHECK(again.state()["settings"]["keys"]["east"].as_string() == "KeyL");
        CHECK(again.state()["settings"]["pad"]["south"].as_string() == "dpad_up+right_trigger");
        CHECK(again.state()["settings"]["pad"]["stick"].as_string() == "right");
        // The mouse camera needed the analog camera before the aim speed came: settings from then do not start holding the
        // mouse, and those from after keep what the player chose.
        {
            const fs::path camera_dir = dir / "legacy_mouse_camera";
            fs::create_directories(camera_dir);
            const fs::path img = camera_dir / "disc.iso";
            std::ofstream(img) << "x";
            std::ofstream(camera_dir / "launcher.json")
                << R"({"settings": {"analogCamera": false, "mouseCamera": true}, "games": [{"discId": "ULES01213", "isoPath": ")"
                << img.generic_string() << R"("}, {"discId": "ULUS10391", "isoPath": ")" << img.generic_string()
                << R"("}], "gameSettings": {"ULES01213": {"analogCamera": false, "mouseCamera": true},)"
                << R"( "ULUS10391": {"analogCamera": true, "mouseCamera": true}}})";
            {
                Launcher l(camera_dir, camera_dir);
                CHECK(l.select_game("ULUS10391") && l.state()["settings"]["mouseCamera"].as_bool());
                CHECK(l.select_game("ULES01213") && !l.state()["settings"]["mouseCamera"].as_bool(true));
                Json only_mouse;
                only_mouse["mouseCamera"] = true;
                l.set_settings(only_mouse);
            }
            Launcher l(camera_dir, camera_dir);
            CHECK(l.select_game("ULES01213") && l.state()["settings"]["mouseCamera"].as_bool() && !l.state()["settings"]["analogCamera"].as_bool(true));
        }
        // Legacy launcher.json migration: smoothTextures: true without textureFilter migrates to linear (both global and per-copy).
        {
            const fs::path global_dir = dir / "legacy_tf_global";
            fs::create_directories(global_dir);
            std::ofstream(global_dir / "launcher.json") << R"({"settings": {"smoothTextures": true}})";
            Launcher l(global_dir, global_dir);
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "linear");
        }
        {
            const fs::path copy_dir = dir / "legacy_tf_copy";
            fs::create_directories(copy_dir);
            const fs::path img = copy_dir / "disc.iso";
            std::ofstream(img) << "x";
            std::ofstream(copy_dir / "launcher.json")
                << R"({"games": [{"discId": "ULES01213", "isoPath": ")" << img.generic_string()
                << R"("}, {"discId": "ULJM05500-FUC", "isoPath": ")" << img.generic_string()
                << R"("}], "gameSettings": {"ULJM05500-FUC": {"smoothTextures": true, "weaponTree": true}}})";
            Launcher l(copy_dir, copy_dir);
            CHECK(l.select_game("ULES01213"));
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "auto");
            CHECK(l.select_game("ULJM05500-FUC"));
            CHECK(l.state()["settings"]["textureFilter"].as_string() == "linear");
            CHECK(l.state()["settings"]["weaponTree"].as_number() == 1); // the switch it was: what the hunter discovered
            // The advanced controls: only actions the game has, with inputs that exist; what is left out is gone.
            {
                Json actions;
                actions["hunt.gather"] = "KeyE|pad.west@hold|pad.banana|Escape";
                actions["hunt.run"] = "";
                actions["hunt.fly"] = "KeyF";
                actions["village.talk"] = "Escape";
                actions["hunt.draw"] = "touch.hunt.draw|touch.a b"; // a button on the touch screen
                Json partial;
                partial["actions"] = actions;
                l.set_settings(partial);
                const Json saved = l.state()["settings"]["actions"];
                CHECK(saved["hunt.gather"].as_string() == "KeyE|pad.west@hold");
                CHECK(saved.has("hunt.run") && saved["hunt.run"].as_string().empty());
                CHECK(saved["hunt.draw"].as_string() == "touch.hunt.draw");
                CHECK(!saved.has("hunt.fly") && !saved.has("village.talk"));
                CHECK(l.state()["actions"].as_array().size() > 50);
                partial["actions"] = Json(Json::Object{});
                l.set_settings(partial);
                CHECK(l.state()["settings"]["actions"].as_object().empty());
            }
        }
    }

    // launcher.json lives in the data folder; one left next to the executable by an older version is copied there once.
    {
        const fs::path base = dir / "config_base", data = dir / "config_data";
        fs::create_directories(base);
        std::ofstream(base / "launcher.json") << R"({"pseudonym": "OldHunter", "identitySeed": ")" << std::string(64, 'a')
                                              << R"("})";
        {
            Launcher l(base, data);
            CHECK(l.state()["pseudonym"].as_string() == "OldHunter");
            CHECK(fs::is_regular_file(data / "launcher.json"));
            CHECK(fs::is_regular_file(base / "launcher.json")); // the old file stays
            Json s;
            s["fullscreen"] = true;
            l.set_settings(s);
        }
        Launcher again(base, data); // the data folder's file wins from now on
        CHECK(again.state()["settings"]["fullscreen"].as_bool());
        CHECK(again.state()["pseudonym"].as_string() == "OldHunter");
    }

    // Saves live outside the launcher folder; the ones an older version left next to it are imported once, copied and
    // never overwritten or deleted.
    {
        const fs::path base = dir / "saves_base", data = dir / "saves_data";
        const fs::path old_save = base / "memstick" / "PSP" / "SAVEDATA" / "ULES01213SLOT1";
        fs::create_directories(old_save);
        std::ofstream(old_save / "DATA.BIN", std::ios::binary) << "old";
        Launcher l(base, data);
        CHECK(l.saves_dir() == data / "saves");
        l.import_legacy_saves("ULES01213");
        const fs::path stick = data / "saves" / "ULES01213"; // one memory stick per game
        const fs::path moved = stick / "PSP" / "SAVEDATA" / "ULES01213SLOT1" / "DATA.BIN";
        CHECK(fs::is_regular_file(moved));
        CHECK(fs::is_regular_file(old_save / "DATA.BIN")); // the old copy stays
        std::ofstream(moved, std::ios::binary) << "newer";  // played on after the import
        l.import_legacy_saves("ULES01213");                 // same source: nothing happens
        std::string text;
        std::ifstream(moved, std::ios::binary) >> text;
        CHECK(text == "newer");
        fs::remove(moved);
        Launcher again(base, data);
        again.import_legacy_saves("ULES01213");             // a deleted save does not come back
        CHECK(!fs::exists(moved));
        // A second old folder (another unzipped version) is imported too, without touching what exists.
        const fs::path base2 = dir / "saves_base2";
        fs::create_directories(base2 / "memstick" / "PSP" / "SAVEDATA" / "ULES01213SLOT2");
        std::ofstream(base2 / "memstick" / "PSP" / "SAVEDATA" / "ULES01213SLOT2" / "DATA.BIN") << "two";
        Launcher third(base2, data);
        third.import_legacy_saves("ULES01213");
        CHECK(fs::is_regular_file(stick / "PSP" / "SAVEDATA" / "ULES01213SLOT2" / "DATA.BIN"));
    }

    // A saves folder the player chooses: the saves are copied there, a game that already has saves there keeps them,
    // nothing is deleted, the choice survives a restart, and "default" goes back.
    {
        const fs::path base = dir / "folder_base", data = dir / "folder_data", chosen = dir / "folder_chosen";
        const fs::path save = data / "saves" / "ULES01213" / "PSP" / "SAVEDATA" / "ULES01213SLOT1" / "DATA.BIN";
        fs::create_directories(save.parent_path());
        std::ofstream(save, std::ios::binary) << "mine";
        const fs::path theirs = chosen / "ULUS10391" / "PSP" / "SAVEDATA" / "ULUS10391SLOT1" / "DATA.BIN";
        fs::create_directories(theirs.parent_path());
        std::ofstream(theirs, std::ios::binary) << "kept";
        fs::create_directories(data / "saves" / "ULUS10391" / "PSP" / "SAVEDATA" / "ULUS10391SLOT1");
        std::ofstream(data / "saves" / "ULUS10391" / "PSP" / "SAVEDATA" / "ULUS10391SLOT1" / "DATA.BIN") << "other";
        {
            Launcher l(base, data);
            CHECK(!l.state()["savesFolderCustom"].as_bool());
            const auto change = l.set_saves_folder(chosen);
            CHECK(change.changed && change.error.empty());
            CHECK(change.copied == 1); // ULES01213; ULUS10391 already had saves there
            CHECK(l.saves_dir() == chosen);
            CHECK(l.state()["savesFolderCustom"].as_bool());
            std::string text;
            std::ifstream(chosen / "ULES01213" / "PSP" / "SAVEDATA" / "ULES01213SLOT1" / "DATA.BIN", std::ios::binary) >> text;
            CHECK(text == "mine");
            std::ifstream(theirs, std::ios::binary) >> text;
            CHECK(text == "kept");
            CHECK(fs::is_regular_file(save)); // the old folder keeps its copy
            const auto inside = l.set_saves_folder(chosen / "ULES01213" / "deeper");
            CHECK(!inside.changed && !inside.error.empty());
            CHECK(l.saves_dir() == chosen);
        }
        Launcher again(base, data);
        CHECK(again.saves_dir() == chosen);
        const auto back = again.set_saves_folder({});
        CHECK(back.changed && back.error.empty());
        CHECK(again.saves_dir() == data / "saves");
        CHECK(!again.state()["savesFolderCustom"].as_bool());
    }

    // Issue #151: a saves folder other programs use too (here RetroArch's, with PPSSPP's folders in it). Only the games'
    // own folders are copied out of it, a folder around it or a PSP/SAVEDATA folder is refused, and nothing is touched.
    {
        const fs::path base = dir / "shared_base", data = dir / "shared_data", shared = dir / "retroarch" / "saves";
        const fs::path mine = shared / "ULES01213" / "PSP" / "SAVEDATA" / "ULES01213SLOT1" / "DATA.BIN";
        fs::create_directories(mine.parent_path());
        std::ofstream(mine, std::ios::binary) << "mine";
        fs::create_directories(shared / "PSP" / "SAVEDATA" / "ULUS10391SLOT1");
        std::ofstream(shared / "PSP" / "SAVEDATA" / "ULUS10391SLOT1" / "DATA.BIN") << "ppsspp";
        fs::create_directories(shared / "SYSTEM");
        std::ofstream(shared / "notes.txt") << "theirs";
        Launcher l(base, data);
        CHECK(l.set_saves_folder(shared).changed);
        CHECK(l.saves_dir() == shared);

        const auto around = l.set_saves_folder(dir / "retroarch"); // the folder right outside the current one
        CHECK(!around.changed && !around.error.empty());
        CHECK(!fs::exists(dir / "retroarch" / "PSP"));
        CHECK(l.saves_dir() == shared);

        const auto savedata = l.set_saves_folder(dir / "ppsspp" / "memstick" / "psp" / "savedata");
        CHECK(!savedata.changed && !savedata.error.empty());
        CHECK(!fs::exists(dir / "ppsspp"));

        const fs::path elsewhere = dir / "elsewhere";
        const auto moved = l.set_saves_folder(elsewhere);
        CHECK(moved.changed && moved.error.empty());
        CHECK(moved.copied == 1); // ULES01213 only
        CHECK(fs::is_regular_file(elsewhere / "ULES01213" / "PSP" / "SAVEDATA" / "ULES01213SLOT1" / "DATA.BIN"));
        CHECK(!fs::exists(elsewhere / "PSP"));
        CHECK(!fs::exists(elsewhere / "SYSTEM"));
        CHECK(!fs::exists(elsewhere / "notes.txt"));
        CHECK(fs::is_regular_file(mine)); // the old folder is untouched
        CHECK(fs::is_regular_file(shared / "PSP" / "SAVEDATA" / "ULUS10391SLOT1" / "DATA.BIN"));
    }

    // Updates: versions, the release GitHub describes, and putting the new files in place (and back on failure).
    {
        namespace up = mhf::launcher::update;
        CHECK(up::newer("v0.6.3", "0.6.2"));
        CHECK(up::newer("0.7.0", "0.6.12"));
        CHECK(up::newer("v1.0", "0.9.9"));
        CHECK(!up::newer("v0.6.2", "0.6.2"));
        CHECK(!up::newer("0.6.1", "0.6.2"));
        CHECK(!up::newer("garbage", "0.6.2"));
        const auto release = Json::parse(R"({"tag_name":"v0.6.3","html_url":"https://github.com/Mango77x/MHForever/releases/tag/v0.6.3",
            "assets":[{"name":"MHForever-0.6.3-linux-x64.tar.gz","size":100,"digest":"sha256:AAAA000000000000000000000000000000000000000000000000000000000000",
                       "browser_download_url":"https://github.com/Mango77x/MHForever/releases/download/v0.6.3/MHForever-0.6.3-linux-x64.tar.gz"},
                      {"name":"MHForever-0.6.3-windows-x64.zip","size":200,"digest":"sha256:bbbb000000000000000000000000000000000000000000000000000000000000",
                       "browser_download_url":"https://github.com/Mango77x/MHForever/releases/download/v0.6.3/MHForever-0.6.3-windows-x64.zip"}]})");
        CHECK(release.has_value());
        if (release) {
            const auto win = up::pick(*release, "windows-x64.zip");
            CHECK(win && win->version == "0.6.3" && win->archive_size == 200 && win->sha256.rfind("bbbb", 0) == 0);
            const auto lin = up::pick(*release, "linux-x64.tar.gz");
            CHECK(lin && lin->sha256.rfind("aaaa", 0) == 0); // lowercased
            CHECK(!up::pick(*release, "macos.zip"));
        }
        const auto no_digest = Json::parse(R"({"tag_name":"v0.6.3","assets":[{"name":"x-windows-x64.zip","size":1,
            "browser_download_url":"https://github.com/x.zip"}]})");
        CHECK(no_digest && !up::pick(*no_digest, "windows-x64.zip")); // no checksum, no update

        // macOS: the update replaces the whole application, and the replaced one goes at the next start.
        {
            const fs::path apps = dir / "bundle_test";
            fs::remove_all(apps);
            const fs::path bundle = apps / "MHForever.app", macos = bundle / "Contents" / "MacOS";
            fs::create_directories(macos);
            std::ofstream(macos / "MHForever") << "old launcher";
            CHECK(up::app_bundle(macos) == bundle);
            CHECK(up::app_bundle(macos / "") == bundle);
            CHECK(!up::app_bundle(apps));                                  // a development build: no bundle
            CHECK(!up::app_bundle(apps / "Other.app" / "Contents" / "MacOS")); // not there
            fs::create_directories(apps / "build" / "Contents" / "MacOS");
            CHECK(!up::app_bundle(apps / "build" / "Contents" / "MacOS")); // not an .app
            CHECK(up::replaced_bundle(bundle) == apps / ".MHForever-old.app");

            const fs::path incoming = apps / ".MHForever-update" / "MHForever.app";
            fs::create_directories(incoming / "Contents" / "MacOS");
            std::ofstream(incoming / "Contents" / "MacOS" / "MHForever") << "new launcher";
            const auto first_line = [](const fs::path &p) { std::ifstream in(p); std::string t; std::getline(in, t); return t; };
            CHECK(up::replace_bundle(incoming, bundle).empty());
            CHECK(first_line(macos / "MHForever") == "new launcher");
            CHECK(first_line(apps / ".MHForever-old.app" / "Contents" / "MacOS" / "MHForever") == "old launcher");
            CHECK(!fs::exists(incoming));
            up::remove_old(macos);                     // the new launcher's start
            CHECK(!fs::exists(apps / ".MHForever-old.app"));
            CHECK(!fs::exists(apps / ".MHForever-update"));
            CHECK(first_line(macos / "MHForever") == "new launcher");
            CHECK(up::bundle_place_error(bundle).empty());
            CHECK(!fs::exists(apps / ".MHForever-update")); // asking leaves nothing behind
            CHECK(!up::bundle_place_error(apps / "missing" / "MHForever.app").empty());
            CHECK(!fs::exists(apps / "missing"));
#if defined(__APPLE__)
            { // where the application cannot be replaced, the update says so before it downloads anything
                up::Release release;
                release.archive = "MHForever-9.9.9-macos-arm64.zip";
                release.archive_url = "file:///nowhere/" + release.archive;
                int phases = 0;
                fs::permissions(apps, fs::perms::owner_write, fs::perm_options::remove);
                const std::string error = up::apply(release, dir, macos, [&](const char *, double) { ++phases; });
                fs::permissions(apps, fs::perms::owner_write, fs::perm_options::add);
                CHECK(error.starts_with("Cannot write in "));
                CHECK(phases == 0);
                CHECK(first_line(macos / "MHForever") == "new launcher");
            }
#endif
            CHECK(!up::replace_bundle(apps / "missing.app", bundle).empty()); // nothing to put in place
            CHECK(first_line(macos / "MHForever") == "new launcher");          // left as it was
            fs::remove_all(apps);
        }

        const fs::path root = dir / "update_test", app = root / "app", unpacked = root / "unpacked";
        fs::remove_all(root);
        fs::create_directories(app / "fonts");
        fs::create_directories(unpacked / "fonts");
        const auto text = [](const fs::path &p) { std::ifstream in(p); std::string t; std::getline(in, t); return t; };
        {
            // An unfinished download goes on from where it stopped, and another version's is thrown away.
            const fs::path work = root / "work", source = root / "source.bin";
            fs::create_directories(work);
            const std::string whole = std::string(3000, 'a') + std::string(2000, 'b');
            const auto put = [](const fs::path &p, const std::string &s) { std::ofstream(p, std::ios::binary) << s; };
            put(source, whole);
            up::Release r;
            r.version = "9.9.9";
            r.archive = "MHForever-9.9.9-" + up::archive_suffix();
            r.archive_url = (source.generic_string().front() == '/' ? "file://" : "file:///") + source.generic_string();
            r.archive_size = whole.size();
            r.sha256 = up::sha256_of(source);
            const fs::path stale = work / ("MHForever-9.9.8-" + up::archive_suffix());
            const auto quiet = [](const char *, double) {};
            put(stale, "old");
            put(work / r.archive, std::string(3000, 'x')); // kept as it is, so the whole cannot match the checksum
            CHECK(up::apply(r, work, app, quiet).find("SHA-256") != std::string::npos);
            CHECK(!fs::exists(stale) && !fs::exists(work / r.archive));
            put(work / r.archive, whole.substr(0, 3000));
            CHECK(up::apply(r, work, app, quiet).find("could not be unpacked") != std::string::npos); // it is not an archive
            CHECK(up::sha256_of(work / r.archive) == r.sha256);
            put(work / r.archive, whole + "more than there is");
            CHECK(up::apply(r, work, app, quiet).find("could not be unpacked") != std::string::npos);
            CHECK(!fs::exists(app / ".mhforever-update-backup")); // nothing was put in place
        }
        const fs::path backup = app / ".mhforever-update-backup";
        std::ofstream(app / "MHForever.exe") << "old launcher";
        std::ofstream(app / "fonts" / "a.ttf") << "old font";
        std::ofstream(app / "game.log") << "mine";
        std::ofstream(app / "MHForever.exe.old") << "personal launcher backup";
        std::ofstream(app / "fonts" / "personal.old") << "personal nested file";
        up::remove_old(app);
        CHECK(text(app / "MHForever.exe.old") == "personal launcher backup");
        CHECK(text(app / "fonts" / "personal.old") == "personal nested file");
        std::ofstream(unpacked / "MHForever.exe") << "new launcher";
        std::ofstream(unpacked / "fonts" / "a.ttf") << "new font";
        std::ofstream(unpacked / "fonts" / "b.ttf") << "added";
        CHECK(up::install(unpacked, app).empty());
        CHECK(text(app / "MHForever.exe") == "new launcher");
        CHECK(text(app / "fonts" / "a.ttf") == "new font");
        CHECK(text(app / "fonts" / "b.ttf") == "added");
        CHECK(text(app / "game.log") == "mine"); // not in the archive: untouched
        CHECK(text(backup / "files" / "MHForever.exe") == "old launcher");
        CHECK(text(backup / "files" / "fonts" / "a.ttf") == "old font");
        up::remove_old(app);
        CHECK(!fs::exists(backup));
        CHECK(text(app / "MHForever.exe.old") == "personal launcher backup");
        CHECK(text(app / "fonts" / "personal.old") == "personal nested file");
#ifndef _WIN32
        // Release archives contain ordinary files. Reject linked entries and linked destination folders.
        fs::create_symlink("a.ttf", unpacked / "fonts" / "alias.ttf");
        CHECK(!up::install(unpacked, app).empty());
        fs::remove(unpacked / "fonts" / "alias.ttf");
        fs::create_directory(unpacked / "linked");
        std::ofstream(unpacked / "linked" / "new.txt") << "new file";
        fs::create_directory_symlink("fonts", app / "linked");
        CHECK(!up::install(unpacked, app).empty());
        CHECK(!fs::exists(app / "fonts" / "new.txt"));
        CHECK(!fs::exists(backup));
        fs::remove(app / "linked");
        fs::remove_all(unpacked / "linked");
#endif
        // A conflicting directory path after earlier replacements puts those files back.
        fs::create_directories(unpacked / "zz_blocked");
        std::ofstream(unpacked / "zz_blocked" / "file") << "x";
        std::ofstream(app / "zz_blocked") << "a file where the archive has a folder";
        std::ofstream(unpacked / "MHForever.exe") << "newer launcher";
        fs::create_directories(unpacked / "added" / "nested");
        std::ofstream(unpacked / "added" / "nested" / "file") << "new file";
        CHECK(!up::install(unpacked, app).empty());
        CHECK(text(app / "MHForever.exe") == "new launcher"); // rolled back
        CHECK(!fs::exists(app / "added"));
        CHECK(fs::is_directory(app / "fonts"));
        CHECK(!fs::exists(backup));
        CHECK(text(app / "MHForever.exe.old") == "personal launcher backup");

        // Startup and a retry preserve the backups of an unfinished install.
        fs::create_directories(backup / "files");
        std::ofstream(backup / "files" / "MHForever.exe") << "interrupted update backup";
        up::remove_old(app);
        CHECK(!up::install(unpacked, app).empty());
        CHECK(text(backup / "files" / "MHForever.exe") == "interrupted update backup");
        CHECK(text(app / "MHForever.exe") == "new launcher");
        // The legacy updater's adjacent .old files are cleaned only once, using the release's file list.
        const fs::path legacy = root / "legacy";
        fs::create_directories(legacy / "fonts");
        std::ofstream(legacy / "MHForever.exe") << "new launcher";
        std::ofstream(legacy / "MHForever.exe.old") << "legacy updater backup";
        std::ofstream(legacy / "fonts" / "a.ttf") << "new font";
        std::ofstream(legacy / "fonts" / "a.ttf.old") << "legacy font backup";
        std::ofstream(legacy / "notes") << "personal";
        std::ofstream(legacy / "notes.old") << "personal backup";
        std::ofstream(legacy / "fonts" / "personal.old") << "personal nested backup";
        std::ofstream(legacy / "missing.old") << "no corresponding shipped file";
        const fs::path manifest = legacy / ".mhforever-release-files";
        const fs::path migrated = legacy / ".mhforever-legacy-cleanup-complete";
        up::remove_old(legacy);
        CHECK(fs::exists(legacy / "MHForever.exe.old") && !fs::exists(migrated));
        std::ofstream(manifest) << "MHForever release files v1\nMHForever.exe\n../outside\n";
        up::remove_old(legacy);
        CHECK(fs::exists(legacy / "MHForever.exe.old") && !fs::exists(migrated));
#ifndef _WIN32
        fs::create_directory(root / "outside");
        std::ofstream(root / "outside" / "file") << "outside";
        std::ofstream(root / "outside" / "file.old") << "outside backup";
        fs::create_directory_symlink(root / "outside", legacy / "linked");
        std::ofstream(legacy / "real") << "real";
        fs::create_symlink(root / "outside" / "file.old", legacy / "real.old");
#endif
        {
            std::ofstream list(manifest, std::ios::binary);
            list << "MHForever release files v1\nMHForever.exe\nfonts/a.ttf\nmissing\nlinked/file\nreal\n";
        }
        up::remove_old(legacy);
        CHECK(!fs::exists(legacy / "MHForever.exe.old"));
        CHECK(!fs::exists(legacy / "fonts" / "a.ttf.old"));
        CHECK(text(legacy / "notes.old") == "personal backup");
        CHECK(text(legacy / "fonts" / "personal.old") == "personal nested backup");
        CHECK(fs::exists(legacy / "missing.old"));
#ifndef _WIN32
        CHECK(text(root / "outside" / "file.old") == "outside backup");
        CHECK(fs::is_symlink(legacy / "real.old"));
#endif
        CHECK(fs::is_directory(migrated));
        std::ofstream(legacy / "MHForever.exe.old") << "personal backup created after migration";
        up::remove_old(legacy);
        CHECK(text(legacy / "MHForever.exe.old") == "personal backup created after migration");

        // From the old layout (every program beside the launcher) to app/: the first start after the update removes, by
        // the file lists only, what moved, and never a file no release listed.
        {
            const auto write_list = [](const fs::path &file, std::initializer_list<const char *> names) {
                std::ofstream out(file, std::ios::binary);
                out << "MHForever release files v1\n";
                for (const char *name : names) out << name << '\n';
            };
            const fs::path rel = root / "release";
            for (const char *folder : {"fonts/hd-text", "code", "memstick/PSP", "app/fonts/hd-text", "app/code"}) {
                fs::create_directories(rel / folder);
            }
            for (const char *f : {"MHForever.exe", "README.txt", "mhfu.exe", "avcodec-61.dll", "LICENSE", "fonts/a.ttf",
                                  "fonts/hd-text/g.png", "code/t.dll"}) {
                std::ofstream(rel / f) << "old";
            }
            std::ofstream(rel / "fonts" / "mine.ttf") << "player's font";
            std::ofstream(rel / "memstick" / "PSP" / "save") << "save";
            std::ofstream(rel / "launcher.json") << "{}";
            std::ofstream(rel / "game.log") << "last game";
            std::ofstream(rel / "dropped.dll") << "shipped by an older release only";
            fs::create_directory(rel / ".mhforever-legacy-cleanup-complete");
            for (const char *f : {"app/mhfu.exe", "app/avcodec-61.dll", "app/LICENSE", "app/fonts/a.ttf",
                                  "app/fonts/hd-text/g.png", "app/code/t.dll"}) {
                std::ofstream(rel / f) << "new";
            }
            write_list(rel / "app" / ".mhforever-release-files",
                       {"MHForever.exe", "README.txt", "app/mhfu.exe", "app/avcodec-61.dll", "app/LICENSE", "app/fonts/a.ttf",
                        "app/fonts/hd-text/g.png", "app/code/t.dll"});
            // From 0.13 or older (no list beside the launcher): what moved goes.
            up::remove_old(rel);
            CHECK(!fs::exists(rel / "mhfu.exe") && !fs::exists(rel / "avcodec-61.dll") && !fs::exists(rel / "LICENSE"));
            CHECK(!fs::exists(rel / "code") && !fs::exists(rel / "fonts" / "hd-text") && !fs::exists(rel / "fonts" / "a.ttf"));
            CHECK(text(rel / "fonts" / "mine.ttf") == "player's font"); // never listed: it stays, and so does its folder
            CHECK(text(rel / "MHForever.exe") == "old" && text(rel / "README.txt") == "old"); // still shipped there
            CHECK(text(rel / "memstick" / "PSP" / "save") == "save" && fs::exists(rel / "launcher.json"));
            CHECK(text(rel / "dropped.dll") == "shipped by an older release only"); // no list names it
            CHECK(text(rel / "app" / "game.log") == "last game" && !fs::exists(rel / "game.log"));
            CHECK(text(rel / "app" / "mhfu.exe") == "new" && text(rel / "app" / "code" / "t.dll") == "new");
            CHECK(!fs::exists(rel / ".mhforever-legacy-cleanup-complete"));
            // From 0.14: its list, left beside the launcher, also names what no release ships any more.
            std::ofstream(rel / "mhfu.exe") << "old";
            write_list(rel / ".mhforever-release-files", {"MHForever.exe", "README.txt", "mhfu.exe", "dropped.dll"});
#if defined(_WIN32)
            {
                // A game still running from the old place: its program cannot go yet, and the list stays for next time.
                std::ifstream running(rel / "mhfu.exe");
                up::remove_old(rel);
                CHECK(fs::exists(rel / "mhfu.exe") && fs::exists(rel / ".mhforever-release-files"));
                CHECK(!fs::exists(rel / "dropped.dll"));
            }
#endif
            up::remove_old(rel);
            CHECK(!fs::exists(rel / "mhfu.exe") && !fs::exists(rel / "dropped.dll") && !fs::exists(rel / ".mhforever-release-files"));
            CHECK(text(rel / "MHForever.exe") == "old" && text(rel / "app" / "game.log") == "last game");
            // An update by this launcher: what the replaced release shipped and the new one does not goes too.
            const fs::path newer = root / "newer";
            fs::create_directories(newer / "app");
            std::ofstream(newer / "MHForever.exe") << "newer";
            std::ofstream(newer / "app" / "mhfu.exe") << "newer";
            write_list(newer / "app" / ".mhforever-release-files", {"MHForever.exe", "app/mhfu.exe"});
            CHECK(up::install(newer, rel).empty());
            up::remove_old(rel);
            CHECK(!fs::exists(rel / "app" / "avcodec-61.dll") && !fs::exists(rel / "app" / "code") && !fs::exists(rel / "README.txt"));
            CHECK(text(rel / "app" / "mhfu.exe") == "newer" && text(rel / "MHForever.exe") == "newer");
            CHECK(text(rel / "app" / "game.log") == "last game" && text(rel / "fonts" / "mine.ttf") == "player's font");
            CHECK(!fs::exists(rel / ".mhforever-update-backup"));
            // A development build (no app/ list) is never tidied.
            const fs::path flat = root / "flat";
            fs::create_directories(flat);
            std::ofstream(flat / "mhfu.exe") << "dev";
            write_list(flat / ".mhforever-release-files", {"mhfu.exe"});
            up::remove_old(flat);
            CHECK(text(flat / "mhfu.exe") == "dev");
        }

        const fs::path hashed = root / "hashed.bin";
        std::ofstream(hashed, std::ios::binary) << "abc";
        CHECK(up::sha256_of(hashed) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        fs::remove_all(root);
    }

    // Not a disc image.
    {
        std::ofstream(dir / "junk.iso") << "not an iso";
        Launcher l(dir, dir);
        auto r = l.add_game(dir / "junk.iso", {});
        CHECK(!r.game && !r.error.empty());
        // A compressed one, whatever its name says.
        std::ofstream(dir / "small.iso", std::ios::binary) << "CISO and what follows";
        const auto packed = l.add_game(dir / "small.iso", {});
        CHECK(!packed.game && packed.error.find("compressed") != std::string::npos);
    }

    // Importing saves made by a PSP or PPSSPP: found by the disc id, other versions only mentioned, nothing of the
    // player's own save ever lost.
    {
        const auto sfo_with = [](const std::string &key, const std::string &value) {
            std::vector<std::uint8_t> v(0x80, 0);
            v[1] = 'P'; v[2] = 'S'; v[3] = 'F';
            v[4] = 1;
            v[8] = 0x24;  // key table
            v[12] = 0x40; // data table
            v[16] = 1;    // one entry
            v[22] = 0x04; v[23] = 0x02; // utf-8 text
            v[24] = static_cast<std::uint8_t>(value.size() + 1);
            v[28] = 0x30;
            std::copy(key.begin(), key.end(), v.begin() + 0x24);
            std::copy(value.begin(), value.end(), v.begin() + 0x40);
            return std::string(v.begin(), v.end());
        };
        const auto put = [](const fs::path &file, const std::string &content) {
            fs::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << content;
        };
        const auto read = [](const fs::path &file) {
            std::ifstream in(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        const fs::path base = dir / "saveimport";
        fs::remove_all(base);
        const fs::path stick = base / "from" / "PSP" / "SAVEDATA";
        put(stick / "ULES01213" / "PARAM.SFO", sfo_with("SAVEDATA_TITLE", "Game Data"));
        put(stick / "ULES01213" / "MHP2NDG.BIN", "encrypted data of the new save");
        put(stick / "ULES01213" / "ICON0.PNG", "icon");
        put(stick / "ULES01213" / "Thumbs.db", "junk");
        put(stick / "ULUS10391" / "PARAM.SFO", sfo_with("TITLE", "Monster Hunter Freedom Unite"));
        put(stick / "NPJH12345" / "PARAM.SFO", sfo_with("TITLE", "Another Game"));
        put(stick / "NOSFO" / "MHP2NDG.BIN", "no PARAM.SFO here");

        Launcher l(base / "app", base / "data", base / "saves");
        // The memory stick folder, its PSP/SAVEDATA folder and the save folder itself all lead to the save.
        for (const fs::path &source : {base / "from", stick, stick / "ULES01213"}) {
            const auto scan = l.scan_saves("ULES01213", source);
            CHECK(scan.found.size() == 1 && scan.found[0].folder == "ULES01213" && scan.found[0].title == "Game Data");
            CHECK(scan.note.empty() && !scan.found[0].exists);
        }
        // Only another version in the folder: nothing to import, and the player is told why.
        fs::create_directories(base / "us" / "PSP" / "SAVEDATA");
        fs::copy(stick / "ULUS10391", base / "us" / "PSP" / "SAVEDATA" / "ULUS10391", fs::copy_options::recursive);
        const auto us = l.scan_saves("ULES01213", base / "us");
        CHECK(us.found.empty() && us.note.find("ULUS10391") != std::string::npos);
        fs::create_directories(base / "empty");
        const auto nothing = l.scan_saves("ULES01213", base / "empty");
        CHECK(nothing.found.empty() && nothing.note.find("ULES01213") != std::string::npos);
        // FUComplete takes the saves of the release its Saves setting picks (North American by default), not its own id.
        {
            Launcher f(base / "fapp", base / "fdata", base / "fsaves");
            const auto na = f.scan_saves("ULJM05500-FUC", base / "us");
            CHECK(na.found.size() == 1 && na.found[0].folder == "ULUS10391" && na.note.empty());
            Json eu;
            eu["fucSaveRegion"] = "ULES01213";
            f.set_settings(eu);
            const auto other = f.scan_saves("ULJM05500-FUC", base / "us");
            CHECK(other.found.empty() && other.note.find("FUComplete > Saves") != std::string::npos);
        }

        // The first import: the files arrive (not the junk), nothing is left in the staging folder.
        const auto found = l.scan_saves("ULES01213", base / "from").found;
        auto done = l.import_saves("ULES01213", found);
        const fs::path mine = base / "saves" / "ULES01213" / "PSP" / "SAVEDATA" / "ULES01213";
        CHECK(done.error.empty() && done.imported == 1 && done.backup.empty());
        CHECK(read(mine / "MHP2NDG.BIN") == "encrypted data of the new save" && fs::exists(mine / "ICON0.PNG"));
        CHECK(!fs::exists(mine / "Thumbs.db") && !fs::exists(base / "saves" / "ULES01213" / ".import"));
        CHECK(l.scan_saves("ULES01213", base / "from").found[0].exists);

        // The second one replaces it, and the old one is kept, not deleted.
        put(mine / "MHP2NDG.BIN", "the player's own save");
        done = l.import_saves("ULES01213", found);
        CHECK(done.error.empty() && done.imported == 1 && !done.backup.empty());
        CHECK(read(mine / "MHP2NDG.BIN") == "encrypted data of the new save");
        CHECK(read(done.backup / "ULES01213" / "MHP2NDG.BIN") == "the player's own save");

        // A folder name that tries to leave the saves folder, or a folder without PARAM.SFO, is ignored.
        Launcher::SaveCandidate bad;
        bad.folder = "..";
        bad.path = stick / "ULES01213";
        Launcher::SaveCandidate nosfo;
        nosfo.folder = "NOSFO";
        nosfo.path = stick / "NOSFO";
        done = l.import_saves("ULES01213", {bad, nosfo});
        CHECK(done.imported == 0 && done.error.empty() && !fs::exists(base / "saves" / "ULES01213" / "PSP" / "SAVEDATA" / "NOSFO"));

        // The disc id of the player's copy is looked up by game id (none added in this test launcher).
        CHECK(l.disc_id_for("mhfu").empty());
    }

    // Texture packs: the review finds the pack inside the chosen folder and the ini each release uses; it is used where it
    // is or copied into the data folder (the copy before kept as a backup); removing the copy deletes it, and a pack
    // used where it is is only forgotten.
    {
        const fs::path base = dir / "texturepack";
        fs::remove_all(base);
        const auto put = [](const fs::path &file, const std::string &content) {
            fs::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << content;
        };
        const fs::path download = base / "MH2G_KHD";
        put(download / "MAIN" / "textures.ini", "[options]\nhash = quick\n[hashes]\n000000000000000000000001 = jp.png\n");
        put(download / "MAIN" / "textures_FU_EU.ini",
            "[options]\nhash = quick\n[hashes]\n000000000000000000000002 = eu.png\n000000000000000000000003 = gone.png\n");
        put(download / "MAIN" / "textures_FU_US.ini", "[options]\nhash = quick\n[hashes]\n000000000000000000000004 = us.png\n");
        put(download / "MAIN" / "eu.png", "png");
        put(download / "MAIN" / "jp.png", "png");
        put(download / "MAIN" / "us.png", "png");
        put(download / "ADDONS" / "readme.txt", "-");
        put(base / "nothing" / "readme.txt", "-");

        Launcher l(base / "app", base / "data", base / "saves");
        const std::string eu = "ULES01213", us = "ULUS10391";
        const Json none = l.review_texture_pack(eu, base / "nothing");
        CHECK(!none["ok"].as_bool() && !none["error"].as_string().empty());
        // Each release gets the ini for it.
        const Json review = l.review_texture_pack(eu, download);
        CHECK(review["ok"].as_bool() && fs::path(review["folder"].as_string()) == download / "MAIN");
        CHECK(review["ini"].as_string() == "textures_FU_EU.ini" && review["keys"].as_number() == 2 && review["missing"].as_number() == 1);
        CHECK(l.review_texture_pack(us, download)["ini"].as_string() == "textures_FU_US.ini");

        // One pack per copy, kept in its own settings.
        const auto pack_of = [&](const std::string &disc) {
            const Json data = *Json::parse([&] {
                std::ifstream in(base / "data" / "launcher.json", std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(in), {});
            }());
            return data["gameSettings"][disc];
        };
        CHECK(!l.set_texture_pack(eu, base / "nothing"));
        CHECK(l.set_texture_pack(eu, download));
        CHECK(fs::path(pack_of(eu)["texturePack"].as_string()) == download / "MAIN" && pack_of(eu)["texturePackEnabled"].as_bool());
        CHECK(pack_of(eu)["texturePackSummary"].as_string().find("textures_FU_EU.ini") != std::string::npos);
        CHECK(!pack_of(us)["texturePack"].is_string());
        l.set_texture_pack_enabled(eu, false);
        CHECK(!pack_of(eu)["texturePackEnabled"].as_bool());

        std::string error;
        double last = 0;
        CHECK(l.install_texture_pack(eu, download, [&last](double share, const std::string &) { last = share; return true; }, error));
        CHECK(error.empty() && last == 1.0 && fs::exists(l.installed_texture_pack(eu) / "textures_FU_EU.ini"));
        CHECK(fs::path(pack_of(eu)["texturePack"].as_string()) == l.installed_texture_pack(eu));
        // A second copy keeps the first as a backup; a cancelled one leaves the pack in use as it was.
        CHECK(l.install_texture_pack(eu, download, [](double, const std::string &) { return true; }, error));
        CHECK(fs::exists(base / "data" / "textures" / ".backup"));
        CHECK(!l.install_texture_pack(eu, download, [](double, const std::string &) { return false; }, error) && error == "Cancelled");
        CHECK(fs::exists(l.installed_texture_pack(eu) / "eu.png"));
        // From a list of files, as the folder an Android player chose: the ini files come first, so that a pack for another
        // game is refused before its images; nothing is written outside the pack.
        {
            using File = Launcher::PackFile;
            const std::vector<File> files{{"eu.png", 3}, {"ui/hud/a.png", 3}, {"textures_FU_EU.ini", 3}, {"textures.ini", 3}, {"../out.png", 3}, {".hidden", 3}};
            std::vector<std::string> copied;
            const Launcher::PackCopy copy = [&](std::size_t file, const fs::path &to, std::string &) {
                copied.push_back(files[file].path);
                put(to, files[file].path.ends_with(".ini") ? "[options]\nhash = quick\n[hashes]\n000000000000000000000002 = eu.png\n" : "png");
                return true;
            };
            const auto go_on = [](double, const std::string &) { return true; };
            CHECK(l.install_texture_pack(eu, files, copy, 1, go_on, error));
            CHECK(copied.size() == 4 && copied[0].ends_with(".ini") && copied[1].ends_with(".ini"));
            CHECK(fs::exists(l.installed_texture_pack(eu) / "ui" / "hud" / "a.png") && !fs::exists(base / "data" / "textures" / "out.png"));
            CHECK(l.install_texture_pack(eu, files, [](std::size_t, const fs::path &, std::string &why) { why = "gone"; return false; }, 3, go_on, error) == false);
            CHECK(error.find("gone") != std::string::npos && fs::exists(l.installed_texture_pack(eu) / "eu.png"));
            CHECK(!l.install_texture_pack(eu, std::vector<File>{{"a.png", 3}}, copy, 1, go_on, error));
        }
        // Removing MHForever's copy deletes it; the download is untouched, and the other copy's settings too.
        CHECK(l.set_texture_pack(us, download));
        CHECK(l.set_texture_pack(eu, {}));
        CHECK(!fs::exists(l.installed_texture_pack(eu)) && fs::exists(download / "MAIN" / "eu.png"));
        CHECK(!pack_of(eu)["texturePack"].is_string() && pack_of(us)["texturePack"].is_string());
        // A pack used where it is is only forgotten.
        CHECK(l.set_texture_pack(us, {}) && fs::exists(download / "MAIN" / "textures.ini"));
    }

    // Friends in the game's Online tab: the launcher writes only what reads as a friend or an invite; the game's actions
    // come back once, and only "invite" or "dismiss" with a key.
    {
        const fs::path g = dir / "game_friends";
        fs::create_directories(g);
        Launcher l(g, g);
        Json entries(Json::Array{});
        Json good;
        good["kind"] = "friend";
        good["key"] = std::string(64, 'c');
        good["name"] = "Rath\tian";
        good["state"] = "playing";
        good["server"] = "socom.cc";
        good["room"] = "K7QF29XM";
        entries.array().push_back(good);
        Json bad = good;
        bad["room"] = "K7QF-29XM"; // not the stored form
        entries.array().push_back(bad);
        Json invite = good;
        invite["kind"] = "invite";
        entries.array().push_back(invite);
        l.write_game_friends(entries);
        std::ifstream in(l.game_friends_file());
        std::string line1, line2, line3;
        std::getline(in, line1);
        std::getline(in, line2);
        CHECK(line1 == "friend\t" + std::string(64, 'c') + "\tplaying\tsocom.cc\tK7QF29XM\tRathian");
        CHECK(line2.rfind("invite\t", 0) == 0 && !std::getline(in, line3));
        in.close();
        std::ofstream(l.friend_actions_file()) << "invite " << std::string(64, 'c') << "\nrm -rf /\ndismiss nothex\n";
        const auto actions = l.take_friend_actions();
        CHECK(actions.size() == 1 && actions[0].first == "invite");
        CHECK(l.take_friend_actions().empty() && !fs::exists(l.friend_actions_file()));
    }

    // An identity seed that is not 64 hex digits (a launcher.json edited by hand) is replaced, never read as one.
    {
        const fs::path broken = dir / "broken_seed";
        fs::create_directories(broken);
        std::ofstream(broken / "launcher.json") << "{\"identitySeed\": \"" << std::string(64, 'z') << "\"}";
        Launcher l(broken, broken);
        CHECK(std::regex_match(l.state()["nostrKey"].as_string(), std::regex("^[0-9a-f]{64}$")));
    }

    // A failed write must never destroy the saved state. Putting a directory where save() wants its temporary file makes
    // the write fail the same way a full disk does.
    {
        const fs::path blocked = dir / "blocked";
        fs::create_directories(blocked);
        std::string blocked_code;
        {
            Launcher l(blocked, blocked);
            blocked_code = l.state()["nostrKey"].as_string();
        }
        fs::create_directories(blocked / "launcher.json.tmp");
        {
            Launcher l(blocked, blocked);
            l.set_pseudonym("Changed"); // save() cannot write
        }
        fs::remove_all(blocked / "launcher.json.tmp");
        CHECK(fs::is_regular_file(blocked / "launcher.json"));
        Launcher after(blocked, blocked);
        CHECK(after.state()["nostrKey"].as_string() == blocked_code); // same identity, not a fresh one
        CHECK(after.state()["pseudonym"].as_string() == "Hunter");      // the previous file is intact
    }

    // The release keeps the game programs in its app/ folder (platform.hpp, kAppDir), a development build beside the
    // launcher: the plan names the program, the folder it starts in and game.log there.
    {
        const fs::path base = dir / "app_base", data = dir / "app_data";
        fs::remove_all(base);
        fs::create_directories(base / "app");
        fs::create_directories(data);
        const fs::path image = base / "disc.iso";
        std::ofstream(image) << "x";
#if defined(_WIN32)
        const char *program = "mhfu.exe", *launcher = "MHForever.exe";
#else
        const char *program = "mhfu", *launcher = "MHForever";
#endif
        std::ofstream(base / program) << "left by an older release";
        std::ofstream(data / "launcher.json") << R"({"games": [{"discId": "ULES01213", "isoPath": ")" << image.generic_string()
                                              << R"("}]})";
        Launcher l(base, data);
        CHECK(l.programs_dir() == base / "app");
        CHECK(l.plan_launch("mhfu").error.find("app folder") != std::string::npos); // not the one beside the launcher
        std::ofstream(base / "app" / program) << "eu program";
        const auto plan = l.plan_launch("mhfu");
        CHECK(plan.program == base / "app" / program);
        CHECK(plan.cwd == base / "app");
#if defined(__APPLE__)
        CHECK(plan.log == data / "game.log");
#else
        CHECK(plan.log == base / "app" / "game.log");
#endif
        CHECK(plan.error.find("app folder") == std::string::npos); // what is still missing is the decrypted executable
        CHECK(platform::install_dir_of(base / "app") == base / "app"); // no launcher above: not a release's app folder
        std::ofstream(base / launcher) << "launcher";
        CHECK(platform::install_dir_of(base / "app") == base);
        CHECK(platform::install_dir_of(base) == base);
        fs::remove_all(base / "app");
        CHECK(l.programs_dir() == base); // a development build
        fs::remove_all(base);
        fs::remove_all(data);
    }

    // Each region has its own program: the European disc starts mhfu, the North American one mhfu-us.
    {
        const fs::path base = dir / "region_base", data = dir / "region_data";
        fs::create_directories(base);
        fs::create_directories(data);
        const fs::path image = base / "disc.iso";
        std::ofstream(image) << "x";
#if defined(_WIN32)
        const char *eu = "mhfu.exe", *us = "mhfu-us.exe";
#else
        const char *eu = "mhfu", *us = "mhfu-us";
#endif
        std::ofstream(base / eu) << "eu program";
        std::ofstream(data / "launcher.json") << R"({"games": [{"discId": "ULUS10391", "isoPath": ")"
                                              << image.generic_string() << R"("}]})";
        Launcher l(base, data);
        const auto plan = l.plan_launch("mhfu");
        CHECK(plan.error.find(us) != std::string::npos); // the missing program is the US one, not the EU one
        std::ofstream(base / us) << "us program";
        const auto with_us = l.plan_launch("mhfu");
        CHECK(with_us.error.find(us) == std::string::npos); // found now; what is still missing is the executable

        // A saves folder nothing can be written in is told before the game opens. (A file in its place refuses it on every system.)
        const fs::path saves = dir / "refused_saves";
        fs::remove_all(saves);
        Launcher writes(base, data, saves);
        const auto allowed = writes.plan_launch("mhfu");
        CHECK(allowed.error.find("could not save") == std::string::npos);
        CHECK(!fs::exists(install::game_saves_dir(saves, "ULUS10391") / ".mhforever-write-test"));
        fs::remove_all(saves);
        std::ofstream(saves) << "x";
        const auto refused = writes.plan_launch("mhfu");
        CHECK(refused.error.find("could not save") != std::string::npos && refused.error.find("refused_saves") != std::string::npos);
        fs::remove(saves);

        // Two copies in the library: the Library chooses which one Home, Play and the saves use, and it is remembered.
        fs::remove(base / us);
        std::ofstream(data / "launcher.json") << R"({"games": [{"discId": "ULES01213", "isoPath": ")" << image.generic_string()
                                              << R"("}, {"discId": "ULUS10391", "isoPath": ")" << image.generic_string() << R"("}]})";
        Launcher two(base, data);
        CHECK(two.state()["selectedDisc"].as_string() == "ULES01213"); // nothing chosen yet: the first playable copy
        CHECK(two.disc_id_for("mhfu") == "ULES01213");
        CHECK(two.plan_launch("mhfu").error.find(us) == std::string::npos);
        CHECK(two.select_game("ULUS10391"));
        CHECK(!two.select_game("ULJM05500")); // not in the library
        CHECK(two.state()["selectedDisc"].as_string() == "ULUS10391");
        CHECK(two.disc_id_for("mhfu") == "ULUS10391");
        CHECK(two.plan_launch("mhfu").error.find(us) != std::string::npos);
        // Video, audio and controls belong to the copy: changing them for North America leaves Europe as it was.
        Json eu_start;
        const double eu_scale = two.state()["settings"]["scale"].as_number(); // the copy's own (Europe) values are the defaults
        Json change;
        change["scale"] = 2;
        change["musicVolume"] = 30;
        change["damageNumbers"] = true;
        change["damageStyle"] = 0; // Modern
        change["copyImage"] = true; // the launcher's own setting, shared by every copy
        two.set_settings(change);
        CHECK(two.state()["settings"]["scale"].as_number() == 2);
        CHECK(two.select_game("ULES01213"));
        CHECK(two.state()["settings"]["scale"].as_number() == eu_scale);
        CHECK(two.state()["settings"]["musicVolume"].as_number() == 100);
        CHECK(!two.state()["settings"]["damageNumbers"].as_bool());
        CHECK(two.state()["settings"]["damageStyle"].as_number() == 1); // Classic
        CHECK(two.state()["settings"]["copyImage"].as_bool());
        CHECK(two.select_game("ULUS10391"));
        CHECK(two.state()["settings"]["scale"].as_number() == 2 && two.state()["settings"]["musicVolume"].as_number() == 30);
        Launcher again(base, data); // survives a restart
        CHECK(again.state()["selectedDisc"].as_string() == "ULUS10391");
        CHECK(again.state()["settings"]["damageNumbers"].as_bool());
        CHECK(again.state()["settings"]["damageStyle"].as_number() == 0);
        again.remove_game("ULUS10391"); // one copy only: the other region stays
        CHECK(again.state()["games"].as_array().size() == 1 && again.state()["selectedDisc"].as_string() == "ULES01213");
    }

    // Play time is each copy's own, next to the total of every game.
    {
        const fs::path base = dir / "stats_base", data = dir / "stats_data";
        fs::create_directories(base);
        fs::create_directories(data);
        const std::string old_total = R"("stats": {"secondsPlayed": 7200, "sessions": 3, "lastPlayed": 1700000000})";
        const auto library = [&](const std::string &games, const std::string &stats) {
            std::ofstream(data / "launcher.json") << R"({"games": [)" << games << "], " << stats << "}";
        };
        const std::string unite = R"({"discId": "ULES01213", "isoPath": "a.iso"})", freedom = R"({"discId": "ULES00318", "isoPath": "b.iso"})";
        const auto stats_of = [](Launcher &l, const std::string &disc_id) {
            const Json state = l.state();
            for (const auto &g : state["games"].as_array()) {
                if (g["discId"].as_string() == disc_id) return g["stats"];
            }
            return Json();
        };
        // Several copies: what was played before cannot be told apart, so it stays in the total alone.
        library(unite + ", " + freedom, old_total);
        {
            Launcher l(base, data);
            CHECK(stats_of(l, "ULES01213")["sessions"].as_number() == 0 && stats_of(l, "ULES00318")["sessions"].as_number() == 0);
            CHECK(stats_of(l, "ULES00318")["lastPlayed"].is_null());
            CHECK(l.select_game("ULES00318")); // the copy a session counts for is the one it started, not the one shown
            l.record_session("ULES01213", 100);
            l.record_session("ULES01213", 50);
            CHECK(stats_of(l, "ULES01213")["secondsPlayed"].as_number() == 150 && stats_of(l, "ULES01213")["sessions"].as_number() == 2);
            CHECK(stats_of(l, "ULES01213")["lastPlayed"].as_number() > 1700000000);
            CHECK(stats_of(l, "ULES00318")["sessions"].as_number() == 0);
            CHECK(l.state()["stats"]["secondsPlayed"].as_number() == 7350 && l.state()["stats"]["sessions"].as_number() == 5);
        }
        Launcher again(base, data); // survives a restart, and is not handed out again
        CHECK(stats_of(again, "ULES01213")["sessions"].as_number() == 2 && stats_of(again, "ULES00318")["sessions"].as_number() == 0);
        again.remove_game("ULES01213"); // removing a copy keeps the total
        CHECK(again.state()["stats"]["sessions"].as_number() == 5);
        // One copy: everything played before was it.
        library(unite, old_total);
        {
            Launcher l(base, data);
            CHECK(stats_of(l, "ULES01213")["secondsPlayed"].as_number() == 7200 && stats_of(l, "ULES01213")["sessions"].as_number() == 3);
            CHECK(stats_of(l, "ULES01213")["lastPlayed"].as_number() == 1700000000);
        }
        // Removed and added again: its own count is still there.
        library(unite, old_total + R"(, "gameStats": {"ULES01213": {"secondsPlayed": 60, "sessions": 1, "lastPlayed": 1700000000}})");
        Launcher back(base, data);
        CHECK(stats_of(back, "ULES01213")["secondsPlayed"].as_number() == 60 && stats_of(back, "ULES01213")["sessions"].as_number() == 1);
        // A launch says which copy it starts.
        CHECK(back.plan_launch("").disc_id == "ULES01213");
    }

    // The Japanese disc speaks only Japanese and has no language screen: a language chosen for its copy never reaches
    // the game.
    {
        const fs::path base = dir / "japan_base", data = dir / "japan_data";
        fs::create_directories(base);
        fs::create_directories(data);
        const fs::path image = base / "disc.iso";
        std::ofstream(image) << "x";
        const CatalogEntry *japan = nullptr;
        for (const auto &e : catalog()) {
            if (std::string(e.disc_id) == "ULJM05500") japan = &e;
        }
        CHECK(japan != nullptr);
        if (japan) {
            std::ofstream(base / "ULJM05500_EBOOT.BIN", std::ios::binary) << std::string(japan->dev_executable_size, '\0');
#if defined(_WIN32)
            std::ofstream(base / "mhfu-jp.exe") << "jp program";
#else
            std::ofstream(base / "mhfu-jp") << "jp program";
#endif
            std::ofstream(data / "launcher.json") << R"({"games": [{"discId": "ULJM05500", "isoPath": ")"
                                                  << image.generic_string() << R"("}]})";
            Launcher l(base, data);
            Json english;
            english["language"] = "en";
            l.set_settings(english);
            const auto plan = l.plan_launch("mhfu");
            CHECK(plan.error.empty());
            CHECK(std::find(plan.args.begin(), plan.args.end(), "--language") == plan.args.end());
        }
    }

    // Launch arguments and saved choices for every Unite edition, using synthetic files only.
    for (const auto &edition : catalog()) {
        if (std::string_view(edition.game) != "mhfu") continue;
        const fs::path base = dir / (std::string("gathering_") + edition.disc_id), data = base / "data";
        fs::create_directories(data);
        const fs::path image = base / "disc.iso";
        std::ofstream(image) << "synthetic image";
        std::ofstream(base / (std::string(edition.disc_id) + "_EBOOT.BIN"), std::ios::binary)
            << std::string(edition.dev_executable_size, '\0');
        const std::string_view disc = edition.disc_id;
        std::string program = disc == "ULUS10391" ? "mhfu-us" : disc == "ULJM05500" ? "mhfu-jp"
                              : disc == "ULJM05500-FUC" ? "mhfu-fuc" : "mhfu";
#if defined(_WIN32)
        program += ".exe";
#endif
        std::ofstream(base / program) << "synthetic program";
        std::ofstream(data / "launcher.json") << "{\"games\":[{\"discId\":\"" << edition.disc_id
            << "\",\"isoPath\":\"" << image.generic_string()
            << "\"}],\"retroAchievements\":{\"user\":\"aba\",\"token\":\"plain:t\"}}";
        if (std::string_view(edition.edition) == "fuc") {
            const fs::path stick = data / "saves" / edition.disc_id;
            fs::create_directories(fuc::save_folder(stick));
            std::ofstream(fuc::save_folder(stick) / "CONFIG.BIN", std::ios::binary) << std::string(64, '\0');
        }
        Launcher l(base, data);
        // The game menu and launcher must agree on all four editions.
        CHECK(!l.state()["settings"]["damageNumbers"].as_bool());
        CHECK(l.state()["settings"]["damageStyle"].as_number() == 1);
        const auto initial = l.plan_launch("mhfu");
        const auto style = std::find(initial.args.begin(), initial.args.end(), "--damage-style");
        CHECK(style != initial.args.end() && style + 1 != initial.args.end() && *(style + 1) == "1");
        CHECK(std::find(initial.args.begin(), initial.args.end(), "--damage-numbers") == initial.args.end());
        CHECK(std::find(initial.args.begin(), initial.args.end(), "--damage-calculated") == initial.args.end());
        std::ofstream(l.controls_file()) << "option.damageNumbers=true\noption.damageOnlyMine=true\noption.damageCalculated=true\n"
            "option.damageStyle=0\noption.damageSize=79\noption.damageDuration=9999\noption.damageSpread=-10\n";
        l.import_game_controls();
        {
            Launcher restored(base, data);
            const auto damage = restored.plan_launch("mhfu");
            CHECK(damage.error.empty());
            const auto &args = damage.args;
            CHECK(std::find(args.begin(), args.end(), "--damage-numbers") != args.end());
            CHECK(std::find(args.begin(), args.end(), "--damage-only-mine") != args.end());
            CHECK(std::find(args.begin(), args.end(), "--damage-calculated") == args.end());
            CHECK(!restored.state()["settings"].has("damageCalculated"));
            const auto check_number = [&](const char *key, const char *value) {
                const auto it = std::find(args.begin(), args.end(), key);
                CHECK(it != args.end() && it + 1 != args.end() && *(it + 1) == value);
            };
            check_number("--damage-style", "0");
            check_number("--damage-size", "80");
            check_number("--damage-duration", "2000");
            check_number("--damage-spread", "0");
        }
        std::ofstream(l.controls_file()) << "option.damageNumbers=false\noption.damageStyle=1\n";
        l.import_game_controls();
        CHECK(!l.state()["settings"]["damageNumbers"].as_bool());
        CHECK(l.state()["settings"]["damageStyle"].as_number() == 1);
        // The advanced controls changed in the game's own menu: kept, and an action of another game is not.
        std::ofstream(l.controls_file()) << "actions=camera.left=KeyJ,village.talk=KeyK|KeyL@hold,no.such.action=KeyM\n";
        l.import_game_controls();
        CHECK(l.state()["settings"]["actions"]["camera.left"].as_string() == "KeyJ");
        CHECK(l.state()["settings"]["actions"]["village.talk"].as_string() == "KeyK|KeyL@hold");
        CHECK(l.state()["settings"]["actions"].as_object().size() == 2);
        for (bool enabled : {false, true, false}) {
            Json gathering;
            gathering["gatheringAssistance"] = enabled;
            gathering["skipIntro"] = enabled;
            gathering["holdToGather"] = enabled;
            gathering["hideHelmet"] = enabled;
            gathering["sendAllToBox"] = enabled;
            l.set_settings(gathering);
            const auto plan = l.plan_launch("mhfu");
            CHECK(plan.error.empty());
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--skip-intro") != plan.args.end()) == enabled);
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--hide-helmet") != plan.args.end()) == enabled);
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--send-all-to-box") != plan.args.end()) == enabled);
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--gathering-indicators") != plan.args.end()) == enabled);
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--auto-gathering-tools") != plan.args.end()) == enabled);
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--hold-to-gather") != plan.args.end()) == enabled);
            Launcher again(base, data);
            CHECK(again.state()["settings"]["gatheringAssistance"].as_bool() == enabled);
            CHECK(again.state()["settings"]["holdToGather"].as_bool() == enabled);
            CHECK(again.state()["settings"]["skipIntro"].as_bool() == enabled);
        }
        { // Mods: added, chosen, put in order, given to the game; achievements are paused while one is on.
            const std::string disc = edition.disc_id;
            const auto text = [](const fs::path &file, const std::string &what) {
                fs::create_directories(file.parent_path());
                std::ofstream(file, std::ios::binary) << what;
            };
            text(base / "mods/sword/mod.ini", "[MOD INFO]\nName=Sword\nType=EquipGS\nFiles=f\n");
            text(base / "mods/sword/f", "sword");
            text(base / "mods/sky/mod.ini", "[MOD INFO]\nName=Sky\nType=File\nFiles=f\nTarget=3389\n");
            text(base / "mods/sky/f", "sky");
            const auto given = [](const Launcher::LaunchPlan &plan) {
                const auto flag = std::find(plan.args.begin(), plan.args.end(), "--mods");
                if (flag == plan.args.end()) return std::string();
                std::ifstream in(fs::path(std::u8string((flag + 1)->begin(), (flag + 1)->end())), std::ios::binary);
                std::string list((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                std::replace(list.begin(), list.end(), '\\', '/');
                return list;
            };
            const auto item = [&](std::size_t i) { return l.state()["mods"]["items"].as_array().at(i); };
            CHECK(l.state()["mods"]["supported"].as_bool() && l.state()["mods"]["items"].as_array().empty());
            CHECK(given(l.plan_launch("mhfu")).empty() && l.plan_launch("mhfu").env.size() == 2);
            CHECK(l.import_mods(disc, base / "mods/sword").added.size() == 1);
            CHECK(!item(0)["on"].as_bool() && item(0)["chooses"].as_bool()); // nothing chosen yet
            CHECK(given(l.plan_launch("mhfu")).empty());
            std::string key;
            const Json details = l.mod_details(disc, "sword");
            for (const Json &c : details["choices"].as_array()) {
                if (c["name"].as_string() == "Halberd") key = c["key"].as_string();
            }
            l.set_mod(disc, "sword", true, key);
            CHECK(item(0)["replaces"].as_string() == "Halberd" && l.state()["mods"]["on"].as_number() == 1);
            const auto plan = l.plan_launch("mhfu");
            CHECK(plan.error.empty() && plan.env.empty());
            CHECK(given(plan).starts_with(key + "=") && given(plan).find("sword/f") != std::string::npos);
            // Another for the same file: the new one goes first and wins, until it is moved down.
            CHECK(l.import_mods(disc, base / "mods/sky").added.size() == 1);
            CHECK(item(0)["id"].as_string() == "sky" && item(1)["conflicts"].as_array().size() == 1);
            CHECK(given(l.plan_launch("mhfu")).find("sky/f") != std::string::npos);
            l.move_mod(disc, "sky", 1);
            CHECK(item(0)["id"].as_string() == "sword" && item(0)["conflicts"].as_array().empty());
            CHECK(given(l.plan_launch("mhfu")).find("sword/f") != std::string::npos);
            Launcher again(base, data);
            CHECK(again.state()["mods"]["items"].as_array().at(0)["replaces"].as_string() == "Halberd");
            // Added again, it keeps its place and what it replaces.
            CHECK(l.import_mods(disc, base / "mods/sword").added.size() == 1);
            CHECK(item(0)["id"].as_string() == "sword" && item(0)["on"].as_bool());
            l.remove_mod(disc, "../" + disc); // only what the list shows
            l.remove_mod(disc, "sword");
            CHECK(l.state()["mods"]["items"].as_array().size() == 1 && !fs::exists(data / "mods" / disc / "sword"));
            l.set_mod(disc, "sky", false);
            CHECK(given(l.plan_launch("mhfu")).empty() && l.plan_launch("mhfu").env.size() == 2);
            l.remove_mod(disc, "sky");
            // Changes to the code, which only the Japanese release takes here: a lower priority goes first.
            const std::string code("\0\x40\x80\x08" "\4\0\0\0" "\0\0\0\0" "\xFF\xFF\xFF\xFF" "\0\0\0\0", 20);
            text(base / "mods/first/mod.ini", "[MOD INFO]\nName=First\nType=Code\nFiles=c\n");
            text(base / "mods/first/c", code);
            text(base / "mods/base/mod.ini", "[MOD INFO]\nName=Base\nType=Code\nFiles=c\nPriority=0\n");
            text(base / "mods/base/c", code);
            CHECK(l.import_mods(disc, base / "mods/base").added.size() == 1 && l.import_mods(disc, base / "mods/first").added.size() == 1);
            const bool takes_code = disc.starts_with("ULJM");
            CHECK(item(0)["problem"].as_string().empty() == takes_code);
            l.set_mod(disc, "first", true);
            l.set_mod(disc, "base", true);
            CHECK(l.state()["mods"]["on"].as_number() == (takes_code ? 2 : 0));
            const std::string both = given(l.plan_launch("mhfu"));
            CHECK(both.empty() != takes_code);
            CHECK(!takes_code || (both.starts_with("code=") && both.find("base/c") < both.find("first/c") && l.plan_launch("mhfu").env.empty()));
            l.remove_mod(disc, "first");
            l.remove_mod(disc, "base");
            if (takes_code) { // The options of a mod: kept, given to the game, and changed from it.
                const std::string marked("0.01" "\1\0\0\0" "\x10\0\0\0" "\1\0\0\0" "MHFOPT01" "\0\0\0\0" "\0\0\0\0" "\xFF\xFF\xFF\xFF", 36);
                text(base / "mods/turn/mod.ini", "[MOD INFO]\nName=Turn\nType=Code\nFiles=c\n[Settings]\nItems=on;speed\n[Setting on]\nType=Switch\n"
                                                 "[Setting speed]\nType=Number\nFormat=F32\nMin=0\nMax=1\nStep=0.25\nDefault=0.5\n");
                text(base / "mods/turn/c", marked);
                CHECK(l.import_mods(disc, base / "mods/turn").added.size() == 1);
                l.set_mod(disc, "turn", true);
                const auto speed = [&](Launcher &from) { return from.state()["mods"]["items"].as_array().at(0)["options"].as_array().at(1); };
                CHECK(speed(l)["value"].as_string() == "0.50" && !speed(l)["changed"].as_bool());
                CHECK(l.set_mod_option(disc, "turn", "speed", "0.75"));
                CHECK(!l.set_mod_option(disc, "turn", "speed", "2") && !l.set_mod_option(disc, "turn", "other", "1") && !l.set_mod_option(disc, "x", "on", "1"));
                CHECK(speed(l)["value"].as_string() == "0.75" && speed(l)["changed"].as_bool());
                l.set_mod(disc, "turn", false); // which keeps them
                l.set_mod(disc, "turn", true);
                Launcher again(base, data);
                CHECK(speed(again)["value"].as_string() == "0.75");
                const std::string list = given(l.plan_launch("mhfu"));
                CHECK(list.starts_with("options=turn\tTurn\noption=on\t") && list.find("option=speed\t1\t1\t1\t2\t75\t0\t100\t25\t") != std::string::npos);
                CHECK(list.find("code=") > list.find("option=speed") && list.ends_with("options=\n"));
                text(l.controls_file(), "mod-option.speed=0.25\tturn\nmod-option.on=5\tturn\nmod-option.on=1\tother\n");
                l.import_game_controls();
                CHECK(speed(l)["value"].as_string() == "0.25");
                CHECK(l.set_mod_option(disc, "turn", "", "") && speed(l)["value"].as_string() == "0.50" && !speed(l)["changed"].as_bool());
                l.remove_mod(disc, "turn");
            }
        }
        for (const char *mode : {"auto", "linear", "nearest"}) {
            Json tf;
            tf["textureFilter"] = mode;
            l.set_settings(tf);
            const auto plan = l.plan_launch("mhfu");
            CHECK(plan.error.empty());
            CHECK(std::find(plan.args.begin(), plan.args.end(), "--smooth-textures") == plan.args.end());
            const auto flag = std::find(plan.args.begin(), plan.args.end(), "--texture-filter");
            if (std::string_view(mode) == "auto") {
                CHECK(flag == plan.args.end());
            } else {
                CHECK(flag != plan.args.end() && flag + 1 != plan.args.end() && *(flag + 1) == mode);
            }
        }
        for (bool enabled : {false, true, false}) {
            Json smaa;
            smaa["smaa"] = enabled;
            l.set_settings(smaa);
            const auto plan = l.plan_launch("mhfu");
            CHECK(plan.error.empty());
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--smaa") != plan.args.end()) == enabled);
        }
    }

    // The two original Portable 3rd copies share a program and save folder. The launcher
    // still keeps the HUD per disc and the smithy's choices with Freedom Unite.
    {
        const auto base = dir / "damage_copies", data = base / "data";
        fs::create_directories(data);
        const auto image = base / "disc.iso";
        std::ofstream(image) << "synthetic image";
        std::ofstream(data / "launcher.json") << R"({"games":[{"discId":"ULES01213","isoPath":")" << image.generic_string()
            << R"("},{"discId":"ULJM05800","isoPath":")" << image.generic_string()
            << R"("},{"discId":"NPJB40001-EN","isoPath":")" << image.generic_string()
            << R"("},{"discId":"ULJM05800-EN","isoPath":")" << image.generic_string()
            << R"("}],"settings":{"damageCalculated":true},"gameSettings":{"ULES01213":{"damageCalculated":false}}})";
        Launcher l(base, data);
        CHECK(l.select_game("ULES01213"));
        // Ignore the retired option from old global and per-copy settings.
        CHECK(!l.state()["settings"].has("damageCalculated"));
        Json fu;
        fu["weaponTree"] = 2;
        fu["damageNumbers"] = true;
        fu["damageStyle"] = 1;
        l.set_settings(fu);
        CHECK(l.select_game("ULJM05800-EN"));
        CHECK(!l.state()["settings"]["damageNumbers"].as_bool());
        Json en;
        en["damageNumbers"] = true;
        en["damageStyle"] = 0;
        en["damageSize"] = 85;
        l.set_settings(en);
        CHECK(l.select_game("ULJM05800"));
        CHECK(!l.state()["settings"]["damageNumbers"].as_bool());
        CHECK(!l.state()["settings"].has("damageCalculated"));
        CHECK(l.state()["settings"]["damageStyle"].as_number(-1) == 1);
        CHECK(l.state()["settings"]["damageSize"].as_number() == 100);
        Launcher again(base, data);
        CHECK(again.select_game("NPJB40001-EN"));
        CHECK(!again.state()["settings"]["damageNumbers"].as_bool());
        CHECK(again.state()["settings"]["damageSize"].as_number() == 100);
        CHECK(again.select_game("ULJM05800-EN"));
        CHECK(again.state()["settings"]["damageNumbers"].as_bool());
        CHECK(!again.state()["settings"].has("damageCalculated"));
        CHECK(again.state()["settings"]["damageStyle"].as_number(-1) == 0);
        CHECK(again.state()["settings"]["damageSize"].as_number() == 85);
        CHECK(again.select_game("ULES01213"));
        CHECK(again.state()["settings"]["weaponTree"].as_number() == 2);
        CHECK(again.state()["settings"]["damageNumbers"].as_bool());
        CHECK(!again.state()["settings"].has("damageCalculated"));
        CHECK(again.state()["settings"]["damageStyle"].as_number(-1) == 1);
    }

    // Portable 3rd's Japanese copy and its English translation: one program, one saves folder. The HD Ver. the same, with
    // a program and a folder of its own.
    for (const char *disc : {"ULJM05800", "ULJM05800-EN", "NPJB40001", "NPJB40001-EN"}) {
        const bool hd = std::string_view(disc).starts_with("NPJB40001");
        const std::string saves = hd ? "NPJB40001" : "ULJM05800";
        const CatalogEntry *entry = nullptr;
        for (const auto &e : catalog()) {
            if (std::string_view(e.disc_id) == disc) entry = &e;
        }
        if (entry == nullptr) continue; // a build without Portable 3rd
        const fs::path base = dir / (std::string("p3rd_") + disc), data = base / "data";
        fs::create_directories(data);
        const fs::path image = base / "disc.iso";
        std::ofstream(image) << "synthetic image";
        std::ofstream(base / (std::string(disc) + "_EBOOT.BIN"), std::ios::binary) << std::string(entry->dev_executable_size, '\0');
#if defined(_WIN32)
        std::ofstream(base / (hd ? "mhp3-hd.exe" : "mhp3-jp.exe")) << "synthetic program";
#else
        std::ofstream(base / (hd ? "mhp3-hd" : "mhp3-jp")) << "synthetic program";
#endif
        std::ofstream(data / "launcher.json") << "{\"games\":[{\"discId\":\"" << disc << "\",\"isoPath\":\""
                                              << image.generic_string() << "\"}]}";
        Launcher l(base, data);
        CHECK(!l.state()["settings"]["damageNumbers"].as_bool());
        // The enhancements it shares with Freedom Unite, off until they are turned on.
        for (const bool on : {true, false}) {
            Json shared;
            for (const char *key : {"skipIntro", "fastTransitions", "holdToGather", "sharpnessGauge", "hallChat"}) shared[key] = on;
            shared["hideHelmet"] = on; // Freedom Unite's alone
            shared["sendAllToBox"] = on; // Freedom Unite's alone
            l.set_settings(shared);
            const auto args = l.plan_launch("mhp3").args;
            CHECK(std::find(args.begin(), args.end(), "--send-all-to-box") == args.end());
            CHECK(std::find(args.begin(), args.end(), "--hide-helmet") == args.end());
            for (const char *flag : {"--skip-intro", "--fast-transitions", "--hold-to-gather", "--sharpness-gauge", "--hall-chat"}) {
                CHECK((std::find(args.begin(), args.end(), flag) != args.end()) == on);
            }
        }
        // The VPN server (docs/34-vpn-server.md): a PSP game is given its address, and the certificate once one is kept.
        {
            Json online;
            online["adhocServer"] = "vpn";
            online["vpnHost"] = "10.1.2.3";
            l.set_settings(online);
            auto args = l.plan_launch("mhp3").args;
            const auto value = [&args](const char *flag) {
                const auto it = std::find(args.begin(), args.end(), flag);
                return it != args.end() && it + 1 != args.end() ? *(it + 1) : std::string();
            };
            CHECK(value("--adhoc-server") == "vpn" && value("--vpn-host") == "10.1.2.3");
            CHECK(std::find(args.begin(), args.end(), "--vpn-profile") == args.end());
            std::ofstream(base / "hunter.ovpn") << "client\nremote vpn.example 1194\n";
            CHECK(l.set_vpn_certificate(base / "hunter.ovpn").empty());
            args = l.plan_launch("mhp3").args;
            CHECK(!value("--vpn-profile").empty() && fs::path(value("--vpn-profile")) == l.vpn_file());
            CHECK(l.set_vpn_certificate({}).empty());
            online["adhocServer"] = "";
            l.set_settings(online);
        }
        // Both programs accept the same damage settings. All four copies opt in separately.
        const auto first = l.plan_launch("mhp3");
        CHECK(first.error.empty());
        CHECK(std::find(first.args.begin(), first.args.end(), "--damage-numbers") == first.args.end());
        CHECK(std::find(first.args.begin(), first.args.end(), "--damage-calculated") == first.args.end());
        {
            const auto style = std::find(first.args.begin(), first.args.end(), "--damage-style");
            CHECK(style != first.args.end() && style + 1 != first.args.end() && *(style + 1) == "1");
        }
        std::ofstream(l.controls_file()) << "option.damageNumbers=true\noption.damageOnlyMine=true\noption.damageCalculated=true\n"
            "option.damageStyle=0\noption.damageSize=85\noption.damageDuration=1000\noption.damageSpread=65\n";
        l.import_game_controls();
        Launcher restored(base, data);
        const auto plan = restored.plan_launch("mhp3");
        CHECK(restored.state()["settings"]["damageNumbers"].as_bool());
        {
            for (const char *flag : {"--damage-numbers", "--damage-only-mine"})
                CHECK(std::find(plan.args.begin(), plan.args.end(), flag) != plan.args.end());
            CHECK(std::find(plan.args.begin(), plan.args.end(), "--damage-calculated") == plan.args.end());
            CHECK(!restored.state()["settings"].has("damageCalculated"));
            const auto verify = [&](const char *flag, const char *value) {
                auto it = std::find(plan.args.begin(), plan.args.end(), flag);
                CHECK(it != plan.args.end() && it + 1 != plan.args.end() && *(it + 1) == value);
            };
            verify("--damage-style", "0");
            verify("--damage-size", "85");
            verify("--damage-duration", "1000");
            verify("--damage-spread", "70"); // 65 rounds up to the next ten.
        }
        CHECK(plan.error.empty());
        const auto stick = std::find(plan.args.begin(), plan.args.end(), "--memstick");
        CHECK(stick != plan.args.end() && stick + 1 != plan.args.end() && fs::path(*(stick + 1)).filename() == saves);
        CHECK(saves_id(disc) == saves);
        // Every copy imports the saves the game itself writes, which the HD Ver. names as the PSP release does.
        const fs::path stick_dir = base / "stick", save = stick_dir / "PSP" / "SAVEDATA" / "ULJM0580000";
        fs::create_directories(save);
        const char no_keys[20] = {'\0', 'P', 'S', 'F', 1, 1, 0, 0, 20, 0, 0, 0, 20, 0, 0, 0, 0, 0, 0, 0};
        std::ofstream(save / "PARAM.SFO", std::ios::binary).write(no_keys, sizeof no_keys);
        CHECK(l.scan_saves(disc, stick_dir).found.size() == 1);
    }
    CHECK(saves_id("ULES01213") == "ULES01213");

    // Dos, a PS2 disc: told by its SYSTEM.CNF, started with its own program, and its settings come back from the game.
    {
        const fs::path base = dir / "dos", data = base / "data";
        fs::create_directories(data);
        // A disc image with SYSTEM.CNF, the program and DATA.BIN, long enough for the bytes that tell the translation.
        const auto disc = [&](const char *name, const std::string &boot) {
            constexpr std::size_t kSector = 2048;
            const std::string config = "BOOT2 = cdrom0:\\" + boot + ";1\r\nVER = 1.04\r\n";
            const std::size_t data_size = 600 * 1024;
            std::string image(kSector * 24 + data_size, '\0');
            const auto both = [&](std::size_t at, std::uint32_t v) {
                for (int i = 0; i < 4; ++i) image[at + static_cast<std::size_t>(i)] = image[at + 7 - static_cast<std::size_t>(i)] = static_cast<char>(v >> (8 * i));
            };
            const auto record = [&](std::size_t at, const std::string &id, std::uint32_t sector, std::uint32_t size, bool folder) {
                const std::size_t length = (33 + id.size() + 1) & ~std::size_t{1};
                image[at] = static_cast<char>(length);
                both(at + 2, sector);
                both(at + 10, size);
                image[at + 25] = folder ? 2 : 0;
                image[at + 28] = 1;
                image[at + 32] = static_cast<char>(id.size());
                image.replace(at + 33, id.size(), id);
                return at + length;
            };
            const std::size_t volume = 16 * kSector;
            image[volume] = 1;
            image.replace(volume + 1, 5, "CD001");
            image[volume + 6] = 1;
            both(volume + 80, static_cast<std::uint32_t>(image.size() / kSector));
            image[volume + 129] = 8; // sectors of 2048 bytes
            record(volume + 156, std::string(1, '\0'), 18, kSector, true);
            std::size_t at = record(18 * kSector, std::string(1, '\0'), 18, kSector, true);
            at = record(at, std::string(1, '\1'), 18, kSector, true);
            at = record(at, "DATA.BIN;1", 24, static_cast<std::uint32_t>(data_size), false);
            at = record(at, boot + ";1", 20, 64, false);
            record(at, "SYSTEM.CNF;1", 19, static_cast<std::uint32_t>(config.size()), false);
            image.replace(19 * kSector, config.size(), config);
            std::ofstream(base / name, std::ios::binary) << image;
            return base / name;
        };
        Launcher l(base, data, data / "saves");
        const auto other = l.add_game(disc("other.iso", "SLUS_200.00"), {});
        CHECK(!other.game && other.error.find("SLUS-20000") != std::string::npos);
        const auto added = l.add_game(disc("dos.iso", "SLPM_662.80"), {});
        CHECK(added.game && (*added.game)["discId"].as_string() == "SLPM-66280-EN" && (*added.game)["platform"].as_string() == "ps2");
        CHECK(added.game && (*added.game)["verification"].as_string() == "different" && (*added.game)["supported"].as_bool());
        CHECK(added.game && (*added.game)["notice"].as_string().find("version 1.03 of the English patch") != std::string::npos); // its program is not that one's
        CHECK(l.plan_launch("mhdos").error.find("mhdos-en") != std::string::npos); // its program is not there
#if defined(_WIN32)
        std::ofstream(base / "mhdos-en.exe") << "synthetic program";
#else
        std::ofstream(base / "mhdos-en") << "synthetic program";
#endif
        CHECK(l.state()["executable"]["found"].as_bool()); // nothing to locate
        const auto has = [](const Launcher::LaunchPlan &plan, const char *flag) { return std::find(plan.args.begin(), plan.args.end(), flag) != plan.args.end(); };
        const auto value = [](const Launcher::LaunchPlan &plan, const char *flag) {
            const auto it = std::find(plan.args.begin(), plan.args.end(), flag);
            return it != plan.args.end() && it + 1 != plan.args.end() ? *(it + 1) : std::string();
        };
        const auto first = l.plan_launch("mhdos");
        CHECK(first.error.empty());
        CHECK(value(first, "--scale") == "4" && fs::path(value(first, "--saves")) == data / "saves" / "SLPM-66280");
        CHECK(has(first, "--widescreen") && value(first, "--fps") == "60"); // from the start, unlike the PSP games
        CHECK(!has(first, "--psp-controls") && !has(first, "--analog-camera") && !has(first, "--volume") && !has(first, "--exe"));
        // A texture pack in PCSX2's format: images named by what they replace, in any folder, without an ini.
        {
            const fs::path pack = base / "pcsx2", images = pack / "SLPM-66280" / "replacements" / "HUD";
            fs::create_directories(images);
            fs::create_directories(pack / "SLPM-66280" / "dumps");
            std::ofstream(images / "1a2b-3c-00002614.png") << "image";
            std::ofstream(images / "1a2b-3d-00002614.dds") << "image";
            std::ofstream(pack / "SLPM-66280" / "dumps" / "ff-3c-00002614.png") << "the game's own";
            std::ofstream(pack / "readme.txt") << "text";
            const std::string dos = "SLPM-66280-EN";
            CHECK(!l.review_texture_pack(dos, data)["ok"].as_bool() && !has(first, "--texture-pack"));
            const Json review = l.review_texture_pack(dos, pack);
            CHECK(review["ok"].as_bool() && review["keys"].as_number() == 2 && review["bytes"].as_number() == 10);
            CHECK(l.set_texture_pack(dos, pack) && fs::path(value(l.plan_launch("mhdos"), "--texture-pack")) == pack);
            std::string error;
            CHECK(l.install_texture_pack(dos, pack, [](double, const std::string &) { return true; }, error) && error.empty());
            const fs::path kept = l.installed_texture_pack(dos);
            CHECK(fs::exists(kept / "SLPM-66280" / "replacements" / "HUD" / "1a2b-3d-00002614.dds"));
            CHECK(!fs::exists(kept / "SLPM-66280" / "dumps") && !fs::exists(kept / "readme.txt"));
            CHECK(fs::path(value(l.plan_launch("mhdos"), "--texture-pack")) == kept);
            l.set_texture_pack_enabled(dos, false);
            CHECK(!has(l.plan_launch("mhdos"), "--texture-pack"));
            CHECK(l.set_texture_pack(dos, fs::path()) && !fs::exists(kept));
        }
        // What the game's own menu changed.
        std::ofstream(l.controls_file()) << "volume=60\noption.scale=6\noption.fps=120\noption.textureFilter=nearest\noption.pspControls=true\n"
                                         << "option.widescreen=false\noption.analogCamera=true\noption.analogCameraTurnSpeed=150\n"
                                         << "option.analogAimSpeed=70\noption.mouseCamera=true\noption.mouseCameraSpeed=200\n";
        l.import_game_controls();
        const auto changed = l.plan_launch("mhdos");
        CHECK(value(changed, "--scale") == "6" && value(changed, "--volume") == "60" && value(changed, "--texture-filter") == "nearest");
        CHECK(value(changed, "--fps") == "120");
        CHECK(has(changed, "--psp-controls") && has(changed, "--analog-camera") && !has(changed, "--widescreen"));
        CHECK(value(changed, "--analog-aim-speed") == "70" && has(changed, "--mouse-camera") && value(changed, "--mouse-camera-speed") == "200");
        CHECK(!has(first, "--mouse-camera") && !has(first, "--analog-aim-speed"));
        // The advanced controls, by the PS2's buttons on the page.
        CHECK(!has(changed, "--actions"));
        Json partial;
        partial["actions"]["gunlance.reload"] = "KeyG";
        l.set_settings(partial);
        CHECK(value(l.plan_launch("mhdos"), "--actions") == "gunlance.reload=KeyG");
        const Json with_actions = l.state(); // kept: a range over a temporary's member would dangle
        for (const auto &a : with_actions["actions"].as_array()) {
            if (a["id"].as_string() == "lance.guard") CHECK(a["simple"].as_array().size() == 1 && a["simple"].as_array()[0].as_string() == "right_shoulder");
            if (a["id"].as_string() == "lance.middle") CHECK(a["simple"].as_array()[0].as_string() == "right_up");
            if (a["id"].as_string() == "weapon.dodge") CHECK(a["simple"].as_array()[0].as_string() == "south");
            if (a["id"].as_string() == "items.map") CHECK(a["simple"].as_array()[0].as_string() == "select");
            CHECK(!a["simple"].as_array().empty()); // each one says how the game does it
        }
        CHECK(value(changed, "--analog-camera-turn-speed") == "150" && !has(changed, "--analog-camera-tilt-speed"));
        // The Japanese copy runs in the same program and uses the same memory card.
        {
            const fs::path japan = base / "japan";
            fs::create_directories(japan);
            std::ofstream(japan / "launcher.json") << "{\"games\":[{\"discId\":\"SLPM-66280\",\"isoPath\":\"" << (base / "dos.iso").generic_string() << "\"}]}";
            Launcher launcher(base, japan, data / "saves");
            const auto plan = launcher.plan_launch("mhdos");
            CHECK(plan.error.empty() && plan.program.filename().string().starts_with("mhdos-en"));
            CHECK(fs::path(value(plan, "--saves")) == data / "saves" / "SLPM-66280");
        }
        // A copy an older launcher marked "unverified" is looked at again, once, and again when its file changes.
        {
            const fs::path old = base / "old";
            fs::create_directories(old);
            const fs::path image = disc("old.iso", "SLPM_662.80");
            const auto library = [&](const std::string &file) {
                std::ofstream(old / "launcher.json") << "{\"games\":[{\"discId\":\"SLPM-66280-EN\",\"isoPath\":\"" << file
                                                     << "\",\"verification\":\"unverified\"}]}";
            };
            const auto shown = [](Launcher &launcher, const char *what) {
                const Json now = launcher.state();
                return now["games"].as_array().empty() ? std::string("no copy") : now["games"].as_array()[0][what].as_string();
            };
            library(image.generic_string());
            {
                Launcher updated(base, old, old / "saves");
                CHECK(shown(updated, "verification") == "unverified" && shown(updated, "notice").empty());
                CHECK(updated.recheck_copies());
                CHECK(shown(updated, "verification") == "different" && !shown(updated, "notice").empty());
                CHECK(!updated.recheck_copies());
            }
            Launcher again(base, old, old / "saves");
            CHECK(!again.recheck_copies() && shown(again, "verification") == "different"); // kept in launcher.json
            fs::resize_file(image, 26 * 2048); // cut short
            CHECK(again.recheck_copies() && shown(again, "verification") == "incomplete");
            fs::remove(image); // its drive is not connected: what was known stays
            CHECK(!again.recheck_copies() && shown(again, "verification") == "incomplete");
        }
        bool listed = false;
        const Json state = l.state();
        for (const auto &g : state["games"].as_array()) listed |= g["platform"].as_string() == "ps2" && g["achievements"].as_bool();
        CHECK(listed);
    }

    // SMAA launch argument for Freedom (mhf1), using synthetic files only.
    for (const auto &edition : catalog()) {
        if (std::string_view(edition.disc_id) != "ULES00318") continue;
        const fs::path base = dir / "smaa_mhf1", data = base / "data";
        fs::create_directories(data);
        const fs::path image = base / "disc.iso";
        std::ofstream(image) << "synthetic image";
        std::ofstream(base / (std::string(edition.disc_id) + "_EBOOT.BIN"), std::ios::binary)
            << std::string(edition.dev_executable_size, '\0');
        std::string program = "mhf1";
#if defined(_WIN32)
        program += ".exe";
#endif
        std::ofstream(base / program) << "synthetic program";
        std::ofstream(data / "launcher.json") << "{\"games\":[{\"discId\":\"" << edition.disc_id
            << "\",\"isoPath\":\"" << image.generic_string() << "\"}]}";
        Launcher l(base, data);
        for (bool enabled : {false, true, false}) {
            Json smaa;
            smaa["smaa"] = enabled;
            l.set_settings(smaa);
            const auto plan = l.plan_launch("mhf1");
            CHECK(plan.error.empty());
            CHECK((std::find(plan.args.begin(), plan.args.end(), "--smaa") != plan.args.end()) == enabled);
        }
        // The enhancements and the widescreen it shares with Freedom Unite, in every release of it.
        for (const bool on : {true, false}) {
            Json shared;
            for (const char *key : {"skipIntro", "fastTransitions", "holdToGather", "sharpnessGauge", "widescreen", "hallChat"}) shared[key] = on;
            l.set_settings(shared);
            const auto args = l.plan_launch("mhf1").args;
            for (const char *flag : {"--skip-intro", "--fast-transitions", "--hold-to-gather", "--sharpness-gauge", "--widescreen", "--hall-chat"}) {
                CHECK((std::find(args.begin(), args.end(), flag) != args.end()) == on);
            }
        }
    }

    // FUComplete's options go into its CONFIG.BIN, byte by byte, and its minimap size always stays at its default.
    {
        std::vector<std::uint8_t> config(64, 0);
        config[0x17] = 2; // 50%, as a player may have set it in FUComplete's own tool
        fuc::Options options;
        options.save_region = 2;
        options.true_raw = true;
        options.fov = 3;
        options.camera = 0;
        options.drink_buff = true;
        CHECK(fuc::apply(config, options));
        CHECK(config[0x11] == 2 && config[0x12] == 1 && config[0x13] == 0);
        CHECK(config[0x14] == 0x8F && config[0x15] == 0x3F);
        CHECK(config[0x16] == 0 && config[0x17] == 0 && config[0x1B] == 1);
        std::vector<std::uint8_t> short_config(0x10, 0);
        CHECK(!fuc::apply(short_config, options));

        // A memory stick FUComplete already set up: only the option bytes change, the image is not read.
        const fs::path stick = dir / "fuc_stick";
        fs::create_directories(fuc::save_folder(stick));
        std::vector<std::uint8_t> stored(64, 0xEE);
        std::ofstream(fuc::save_folder(stick) / "CONFIG.BIN", std::ios::binary)
            .write(reinterpret_cast<const char *>(stored.data()), static_cast<std::streamsize>(stored.size()));
        CHECK(fuc::prepare(dir / "no_such_image.iso", stick, options).empty());
        std::ifstream in(fuc::save_folder(stick) / "CONFIG.BIN", std::ios::binary);
        const std::vector<std::uint8_t> written((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(written.size() == 64 && written[0] == 0xEE && written[0x11] == 2 && written[0x17] == 0 && written[0x1C] == 0xEE);
        // A first start needs FUComplete's files from the image; without a readable one the player is told so.
        CHECK(!fuc::prepare(dir / "no_such_image.iso", dir / "fuc_empty_stick", options).empty());
    }

    // The player's copy (requires game data).
    if (const char *iso = std::getenv("MHF_TEST_ISO")) {
        // Identification: a developer executable of the right size is already known, so only the image is checked.
        {
            fs::create_directories(dir / "exe");
            std::ofstream(dir / "exe" / "ULES01213_EBOOT.BIN", std::ios::binary) << std::string(1910384, '\0');
            Launcher l(dir, dir / "data_identify");
            double last = 0;
            auto r = l.add_game(iso, {[&](const char *, double f) { last = f; }});
            CHECK(r.game.has_value());
            if (r.game) {
                CHECK((*r.game)["discId"].as_string() == "ULES01213");
                CHECK((*r.game)["verification"].as_string() == "verified" && (*r.game)["notice"].as_string().empty());
            }
            CHECK(last > 0.99);
            std::printf("identified %s\n", r.game ? r.game->dump().c_str() : r.error.c_str());

            // The language reaches the game as --language, and "ask" leaves the flag out so the game keeps its own
            // language screen.
#if defined(_WIN32)
            std::ofstream(dir / "mhfu.exe") << "game program";
#else
            std::ofstream(dir / "mhfu") << "game program";
#endif
            Json chosen_language;
            chosen_language["language"] = "es";
            l.set_settings(chosen_language);
            const auto started = l.plan_launch("mhfu");
            CHECK(started.error.empty());
            const auto flag = std::find(started.args.begin(), started.args.end(), "--language");
            CHECK(flag != started.args.end());
            if (flag != started.args.end()) CHECK(flag + 1 != started.args.end() && *(flag + 1) == "es");
            Json ask;
            ask["language"] = "";
            l.set_settings(ask);
            const auto asked = l.plan_launch("mhfu");
            CHECK(std::find(asked.args.begin(), asked.args.end(), "--language") == asked.args.end());

            // The analog camera's speeds reach the game only with the camera on, and only when not 100%.
            Json camera_speed;
            camera_speed["analogCamera"] = true;
            camera_speed["analogCameraTurnSpeed"] = 150;
            camera_speed["analogCameraTiltSpeed"] = 100;
            l.set_settings(camera_speed);
            const auto fast = l.plan_launch("mhfu");
            const auto turn = std::find(fast.args.begin(), fast.args.end(), "--analog-camera-turn-speed");
            CHECK(turn != fast.args.end());
            if (turn != fast.args.end()) CHECK(turn + 1 != fast.args.end() && *(turn + 1) == "150");
            CHECK(std::find(fast.args.begin(), fast.args.end(), "--analog-camera-tilt-speed") == fast.args.end());
            camera_speed["analogCamera"] = false;
            l.set_settings(camera_speed);
            const auto off = l.plan_launch("mhfu");
            // With the camera off the speeds still go (the in-game menu can turn it on), the switch does not.
            CHECK(std::find(off.args.begin(), off.args.end(), "--analog-camera") == off.args.end());
            CHECK(std::find(off.args.begin(), off.args.end(), "--analog-camera-turn-speed") != off.args.end());

            // Texture pack filtering reaches the game with the pack only: mipmaps when on, anisotropy when not 16x.
            const fs::path pack = dir / "launch_pack";
            fs::create_directories(pack);
            std::ofstream(pack / "textures.ini") << "[hashes]\n000000000000000000000001 = a.png\n";
            std::ofstream(pack / "a.png") << "png";
            Json filtering;
            filtering["packMipmaps"] = true;
            filtering["anisotropy"] = 4;
            l.set_settings(filtering);
            const auto no_pack = l.plan_launch("mhfu");
            CHECK(std::find(no_pack.args.begin(), no_pack.args.end(), "--pack-mipmaps") == no_pack.args.end());
            CHECK(std::find(no_pack.args.begin(), no_pack.args.end(), "--anisotropy") == no_pack.args.end());
            const std::string disc = "ULES01213";
            CHECK(l.set_texture_pack(disc, pack));
            const auto with_pack = l.plan_launch("mhfu");
            CHECK(std::find(with_pack.args.begin(), with_pack.args.end(), "--pack-mipmaps") != with_pack.args.end());
            const auto level = std::find(with_pack.args.begin(), with_pack.args.end(), "--anisotropy");
            CHECK(level != with_pack.args.end());
            if (level != with_pack.args.end()) CHECK(level + 1 != with_pack.args.end() && *(level + 1) == "4");
            CHECK(l.set_texture_pack(disc, {}));

            // The shadows' settings reach the game when they differ from its defaults, the switch only when on.
            const auto has = [](const auto &args, const char *flag) { return std::find(args.begin(), args.end(), flag) != args.end(); };
            const auto value_of = [](const auto &args, const char *flag) {
                const auto at = std::find(args.begin(), args.end(), flag);
                return at != args.end() && at + 1 != args.end() ? *(at + 1) : std::string();
            };
            Json shadows;
            shadows["projectedShadows"] = false;
            shadows["wholeMapShadows"] = true;
            shadows["shadowQuality"] = 0;
            shadows["shadowDarkness"] = 50;
            l.set_settings(shadows);
            const auto defaults = l.plan_launch("mhfu");
            CHECK(!has(defaults.args, "--projected-shadows") && !has(defaults.args, "--no-whole-map-shadows"));
            CHECK(!has(defaults.args, "--shadow-quality") && !has(defaults.args, "--shadow-darkness"));
            shadows["projectedShadows"] = true;
            shadows["wholeMapShadows"] = false;
            shadows["shadowQuality"] = 2;
            shadows["shadowDarkness"] = 30;
            l.set_settings(shadows);
            const auto chosen = l.plan_launch("mhfu");
            CHECK(has(chosen.args, "--projected-shadows") && has(chosen.args, "--no-whole-map-shadows"));
            CHECK(value_of(chosen.args, "--shadow-quality") == "2");
            CHECK(value_of(chosen.args, "--shadow-darkness") == "30");
            shadows["projectedShadows"] = false;
            l.set_settings(shadows);
            const auto off_but_kept = l.plan_launch("mhfu");
            CHECK(!has(off_but_kept.args, "--projected-shadows") && value_of(off_but_kept.args, "--shadow-quality") == "2");

            Json gathering;
            for (bool enabled : {false, true, false}) {
                gathering["gatheringAssistance"] = enabled;
                l.set_settings(gathering);
                const auto gathered = l.plan_launch("mhfu");
                CHECK(has(gathered.args, "--gathering-indicators") == enabled);
                CHECK(has(gathered.args, "--auto-gathering-tools") == enabled);
            }

            // Widescreen reaches the game as a switch, only when on.
            Json wide;
            wide["widescreen"] = false;
            l.set_settings(wide);
            CHECK(!has(l.plan_launch("mhfu").args, "--widescreen"));
            wide["widescreen"] = true;
            l.set_settings(wide);
            CHECK(has(l.plan_launch("mhfu").args, "--widescreen"));
            wide["widescreen"] = false;
            l.set_settings(wide);
        }
        // Executable preparation: the encrypted executable on the disc must pass the identity gate of the catalog.
        // Without a decryptor in this build the only acceptable outcome is "unavailable", never "another release".
        {
            const CatalogEntry *entry = nullptr;
            for (const auto &e : catalog()) {
                if (std::string(e.disc_id) == "ULES01213") entry = &e;
            }
            CHECK(entry != nullptr);
            if (entry) {
                const fs::path data = dir / "data_prepare";
                const auto r = install::install_from_image(iso, *entry, data, install::InstallOptions{true, false},
                                                           install::builtin_decryptor(), {});
                if (install::builtin_decryptor()) {
                    CHECK(r.error == install::InstallError::None);
                    // Byte for byte the executable the recompiled code was generated from.
                    std::ifstream in(r.executable, std::ios::binary);
                    install::Bytes bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    CHECK(install::sha1_hex(bytes) == entry->dev_executable_sha1);
                } else {
                    CHECK(r.error == install::InstallError::PreparationUnavailable);
                }
                std::printf("preparation: %s\n", r.error == install::InstallError::None ? "prepared" : r.message.c_str());
            }
        }
    }

    // Removing 3 Ultimate's innate defense is opt-in, saved per copy, and never forwarded to another title.
    {
        const fs::path base = dir / "mh3u_defense", data = base / "data";
        fs::create_directories(data);
        const auto cartridge = [&](const char *name, std::uint64_t title_id) {
            std::string header(0x200, '\0');
            header.replace(0x100, 4, "NCSD");
            for (int i = 0; i < 8; ++i) header[static_cast<std::size_t>(0x108 + i)] = static_cast<char>((title_id >> (8 * i)) & 0xFF);
            std::ofstream(base / name, std::ios::binary) << header;
            return base / name;
        };
#if defined(_WIN32)
        const std::string program = "mhf_3ds_play.exe", suffix = ".dll";
#elif defined(__APPLE__)
        const std::string program = "mhf_3ds_play", suffix = ".dylib";
#else
        const std::string program = "mhf_3ds_play", suffix = ".so";
#endif
        std::ofstream(base / program) << "3ds runtime";
        Launcher l(base, data);
        CHECK(l.state()["settings"]["removeMh3uDefenseBonus"].is_bool());
        CHECK(!l.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        const auto add = [&](const char *name, std::uint64_t title, const char *disc, const char *library) {
            CHECK(l.add_game(cartridge(name, title), {}).game.has_value());
            CHECK(l.select_game(disc));
            const fs::path code = base / (std::string(library) + suffix);
            std::ofstream(code) << "code";
            CHECK(l.set_executable(code));
        };
        add("mh3u_eu.cci", 0x00040000000B1D00ull, "CTR-P-AMHP", "00040000000b1d00");
        add("mh3u_us.cci", 0x00040000000AE400ull, "CTR-P-AMHE", "00040000000ae400");
        add("mh4u.cci", 0x0004000000126100ull, "CTR-P-BFGP", "0004000000126100");
        const auto opted_in = [&](Launcher &launcher, const char *game) {
            const auto plan = launcher.plan_launch(game);
            CHECK(plan.error.empty());
            return std::count(plan.args.begin(), plan.args.end(), "--mh3u-no-defense-bonus");
        };
        CHECK(l.select_game("CTR-P-AMHP"));
        CHECK(!opted_in(l, "mh3u"));
        Json enable;
        enable["removeMh3uDefenseBonus"] = true;
        l.set_settings(enable);
        CHECK(l.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        CHECK(opted_in(l, "mh3u") == 1);
        CHECK(l.select_game("CTR-P-AMHE"));
        CHECK(!l.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        CHECK(!opted_in(l, "mh3u"));
        l.set_settings(enable); // North America's copy has it too, with a setting of its own.
        CHECK(opted_in(l, "mh3u") == 1);
        CHECK(l.select_game("CTR-P-BFGP"));
        l.set_settings(enable); // Even a saved true value must not affect 4 Ultimate.
        CHECK(!opted_in(l, "mh4u"));
        Launcher again(base, data);
        CHECK(again.select_game("CTR-P-AMHP"));
        CHECK(again.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        CHECK(opted_in(again, "mh3u") == 1);
        Json invalid;
        invalid["removeMh3uDefenseBonus"] = "true";
        again.set_settings(invalid);
        CHECK(again.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        Json disable;
        disable["removeMh3uDefenseBonus"] = false;
        again.set_settings(disable);
        CHECK(!opted_in(again, "mh3u"));
        Launcher disabled(base, data);
        CHECK(disabled.select_game("CTR-P-AMHP"));
        CHECK(!disabled.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        CHECK(!opted_in(disabled, "mh3u"));
        CHECK(disabled.select_game("CTR-P-AMHE"));
        CHECK(disabled.state()["settings"]["removeMh3uDefenseBonus"].as_bool());
        CHECK(opted_in(disabled, "mh3u") == 1);
    }

    // A Wii U game (a synthetic .wua): told by the title id of its meta.xml, whatever its folder is called, used in place,
    // and started with the Wii U runtime, the title's recompiled code and its own saves folder.
#if defined(__APPLE__)
    { // macOS has no OpenGL 4.5: the launcher says so
        const fs::path base = dir / "wiiu", data = base / "data";
        fs::create_directories(data);
        Launcher l(base, data);
        const auto refused = l.add_game(write_wua(base / "usa.wua", "0005000010118300"), {});
        CHECK(!refused.game && refused.error.find("OpenGL 4.5") != std::string::npos);
    }
#else
    {
        const fs::path base = dir / "wiiu", data = base / "data";
        fs::create_directories(data);
        Launcher l(base, data);
        CHECK(l.add_game(write_wua(base / "empty.wua", ""), {}).error.find("no Wii U game") != std::string::npos);
        CHECK(l.add_game(write_wua(base / "other.wua", "0005000010101D00"), {}).error.find("0005000010101D00") != std::string::npos);
        {
            std::ofstream(base / "cut.wua", std::ios::binary) << std::string(200, '\0') << "\x16\x9f\x52\xd6";
            CHECK(!l.add_game(base / "cut.wua", {}).game);
        }
        const auto usa = l.add_game(write_wua(base / "usa.wua", "0005000010118300"), {});
        CHECK(usa.game && (*usa.game)["discId"].as_string() == "WUP-P-AHDE" && (*usa.game)["supported"].as_bool());
        const fs::path image = write_wua(base / "europe.wua", "0005000010117200");
        const auto europe = l.add_game(image, {});
        CHECK(europe.game && (*europe.game)["discId"].as_string() == "WUP-P-AHDP" && (*europe.game)["supported"].as_bool());
        CHECK(europe.game && (*europe.game)["platform"].as_string() == "wiiu" && (*europe.game)["verification"].as_string() == "different");
        CHECK(l.disc_id_for("mh3u_wiiu") == "WUP-P-AHDP");
        {
            const Json shown = l.state(); // no mods yet, and the actions by the GamePad's buttons
            CHECK(!shown["mods"]["supported"].as_bool());
            const auto &actions = shown["actions"].as_array();
            const auto target = std::ranges::find_if(actions, [](const Json &a) { return a["id"].as_string() == "camera.target"; });
            CHECK(target != actions.end() && (*target)["simple"].as_array().size() == 2 && (*target)["simple"].as_array()[0].as_string() == "r2");
        }
#if defined(_WIN32)
        const std::string program = "mhf_wiiu_play.exe", library = "0005000010117200.dll";
#else
        const std::string program = "mhf_wiiu_play", library = "0005000010117200.so";
#endif
        std::ofstream(base / program) << "wii u runtime";
        CHECK(l.plan_launch("mh3u_wiiu").error.find(library) != std::string::npos); // no code yet
        CHECK(l.wiki_file("mh3u_wiiu").empty() && !l.plan_wiki("mh3u_wiiu").launch.error.empty()); // it has no wiki
        fs::create_directories(base / "code");
        std::ofstream(base / "code" / library) << "code";
        Json settings;
        settings["screenLayout"] = "side";
        settings["cornerSize"] = 67;    // to the nearest step of 10
        settings["volume"] = 64.4;
        settings["mouseCameraSpeed"] = 150;
        settings["fullscreen"] = true;
        settings["actions"]["great_sword.guard"] = "KeyG";
        settings["scale"] = 3; // nor this nor the next are for a Wii U game
        settings["widescreen"] = true;
        l.set_settings(settings);
        const auto plan = l.plan_launch("mh3u_wiiu");
        CHECK(plan.error.empty() && plan.program == base / program);
        const std::vector<std::string> expected = {
            fs::weakly_canonical(image).string(), "--code", fs::weakly_canonical(base / "code" / library).string(), "--data", (data / "saves" / "WUP-P-AHDP").string(),
            "--layout", "side", "--corner-size", "70", "--volume", "64", "--mouse-camera-speed", "150", "--fps", "60", "--fullscreen", "--keymap", mhf::host::format_keymap({}), "--padmap", mhf::host::format_padmap({}), "--actions", "great_sword.guard=KeyG", "--controls-file", l.controls_file().string()};
        CHECK(plan.args == expected);
        if (plan.args != expected) {
            for (const auto &a : plan.args) std::fprintf(stderr, "  arg: %s\n", a.c_str());
        }
        CHECK(fs::is_directory(data / "saves" / "WUP-P-AHDP"));
        // What the game's menu changed comes back through the controls file.
        std::ofstream(l.controls_file()) << "volume=35\noption.screenLayout=hidden\noption.cornerSize=120\noption.mouseCameraSpeed=75\noption.fps=120\noption.nativeFrameRate=true\nactions=hunt.kick=KeyF\n";
        l.import_game_controls();
        const Json now = l.state()["settings"];
        CHECK(now["actions"]["hunt.kick"].as_string() == "KeyF");
        CHECK(now["fps"].as_number() == 120 && now["nativeFrameRate"].as_bool());
        const auto native = l.plan_launch("mh3u_wiiu").args;
        CHECK(std::ranges::find(native, "--native-rate") != native.end() && std::ranges::find(native, "--fps") == native.end());
        CHECK(now["volume"].as_number() == 35 && now["screenLayout"].as_string() == "hidden" && now["cornerSize"].as_number() == 120 && now["mouseCameraSpeed"].as_number() == 75);
    }
#endif

    // A 3DS cartridge (synthetic: only the NCSD header): told by its title id, used in place, and started with the 3DS
    // runtime, the title's recompiled code and its own saves folder.
    {
        const fs::path base = dir / "cartridge", data = base / "data";
        fs::create_directories(data);
        const auto cartridge = [&](const char *name, std::uint64_t title_id) {
            std::string header(0x200, '\0');
            header.replace(0x100, 4, "NCSD");
            for (int i = 0; i < 8; ++i) header[static_cast<std::size_t>(0x108 + i)] = static_cast<char>((title_id >> (8 * i)) & 0xFF);
            std::ofstream(base / name, std::ios::binary) << header;
            return base / name;
        };
        Launcher l(base, data);
        const auto unknown = l.add_game(cartridge("other.cci", 0x0004000000030000ull), {});
        CHECK(!unknown.game && unknown.error.find("0004000000030000") != std::string::npos);
        const auto usa = l.add_game(cartridge("usa.3ds", 0x0004000000126300ull), {});
        CHECK(usa.game && (*usa.game)["discId"].as_string() == "CTR-P-BFGE" && (*usa.game)["supported"].as_bool());
        const auto japan = l.add_game(cartridge("4g.cci", 0x000400000011D700ull), {}); // Monster Hunter 4G
        CHECK(japan.game && (*japan.game)["discId"].as_string() == "CTR-P-BFGJ" && (*japan.game)["supported"].as_bool());
        const fs::path image = cartridge("mh4u.cci", 0x0004000000126100ull);
        const auto europe = l.add_game(image, {});
        CHECK(europe.game && (*europe.game)["discId"].as_string() == "CTR-P-BFGP" && (*europe.game)["supported"].as_bool());
        CHECK(europe.game && (*europe.game)["platform"].as_string() == "3ds" && (*europe.game)["verification"].as_string() == "incomplete");
        CHECK(l.disc_id_for("mh4u") == "CTR-P-BFGP");
#if defined(_WIN32)
        const std::string program = "mhf_3ds_play.exe", library = "0004000000126100.dll";
#elif defined(__APPLE__)
        const std::string program = "mhf_3ds_play", library = "0004000000126100.dylib";
#else
        const std::string program = "mhf_3ds_play", library = "0004000000126100.so";
#endif
        std::ofstream(base / program) << "3ds runtime";
        CHECK(l.plan_launch("mh4u").error.find(library) != std::string::npos); // no code yet
        // The wiki is read from the cartridge alone, without the code.
        {
            const auto wiki = l.plan_wiki("mh4u");
            const fs::path file = data / "wiki" / "CTR-P-BFGP.json";
            const std::vector<std::string> args = {fs::weakly_canonical(image).string(), "--extract-wiki", file.string()};
            CHECK(wiki.launch.error.empty() && wiki.launch.program == base / program && wiki.launch.args == args);
            CHECK(wiki.file == file && l.wiki_file("mh4u") == file && fs::is_directory(file.parent_path()));
            CHECK(wiki.launch.log == data / "wiki" / "CTR-P-BFGP.log");
            CHECK(l.wiki_file("mhfu").empty() && !l.plan_wiki("mhfu").launch.error.empty()); // no copy of it
            // Each game's file has its own layout number: what the launcher reads is what the reader writes.
            CHECK(Launcher::wiki_schema("mhfu") == mhf::mhfu::wiki::kSchemaVersion && Launcher::wiki_schema("mh4u") == mhf::mh4u::wiki::kSchemaVersion);
            CHECK(Launcher::wiki_schema("mh3u") == mhf::mh3u::wiki::kSchemaVersion);
            CHECK(Launcher::wiki_schema("mhp3") == mhf::mhp3::wiki::kSchemaVersion);
            CHECK(Launcher::wiki_schema("mhf2") == mhf::mhf2::wiki::kSchemaVersion);
            CHECK(Launcher::wiki_schema("mhf1") == mhf::mhf1::wiki::kSchemaVersion);
            CHECK(Launcher::wiki_schema("mhdos") == mhf::mhdos::wiki::kSchemaVersion);
            CHECK(Launcher::wiki_schema("") == 0);
            const auto holds = [&](const std::string &text) { std::ofstream(file, std::ios::binary) << text; };
            CHECK(!Launcher::wiki_current(file, "mh4u")); // not there yet
            holds("{\"schema\":" + std::to_string(mhf::mh4u::wiki::kSchemaVersion) + ",\"game\":\"mh4u\"}");
            CHECK(Launcher::wiki_current(file, "mh4u") && !Launcher::wiki_current(file, "mhfu") && !Launcher::wiki_current(file, "mhf1"));
            holds("{\"schema\":11,\"game\":\"mhfu\"}");
            CHECK(!Launcher::wiki_current(file, "mhfu")); // key-quest data requires a fresh extraction
            holds("{\"schema\":" + std::to_string(mhf::mhfu::wiki::kSchemaVersion) + ",\"game\":\"mhfu\"}");
            CHECK(Launcher::wiki_current(file, "mhfu") && !Launcher::wiki_current(file, "mh4u"));
            holds("{\"game\":\"mh4u\",\"schema\":1}");
            CHECK(!Launcher::wiki_current(file, "mh4u"));
        }
        {
            // Same runtime and layout number, but a different cartridge, cache and log.
            Launcher three(base, base / "data3");
            const auto image3 = cartridge("mh3u.cci", 0x00040000000B1D00ull);
            CHECK(three.add_game(image3, {}).game.has_value());
            const auto wiki = three.plan_wiki("mh3u");
            const fs::path file = base / "data3" / "wiki" / "CTR-P-AMHP.json";
            const std::vector<std::string> args = {fs::weakly_canonical(image3).string(), "--extract-wiki", file.string()};
            CHECK(wiki.launch.error.empty() && wiki.launch.program == base / program && wiki.launch.args == args);
            CHECK(wiki.file == file && wiki.launch.log == file.parent_path() / "CTR-P-AMHP.log");
            const auto schema3 = "{\"schema\":" + std::to_string(mhf::mh3u::wiki::kSchemaVersion);
            std::ofstream(file) << schema3 << ",\"game\":\"mh3u\"}";
            CHECK(Launcher::wiki_current(file, "mh3u") && !Launcher::wiki_current(file, "mh4u"));
            std::ofstream(file) << schema3 << ",\"game\":\"mh4u\"}";
            CHECK(!Launcher::wiki_current(file, "mh3u"));
            std::ofstream(file) << "{\"schema\":0,\"game\":\"mh3u\"}";
            CHECK(!Launcher::wiki_current(file, "mh3u"));

            // The wishlist: kept with the copy's saves, what it asks for added up for the game, what cannot be read left out.
            const Json none = three.wishlist("mh3u");
            CHECK(none["entries"].as_array().empty() && none["owned"].is_null() && !none["synced"].as_bool(true));
            const auto entries = Json::parse(R"([{"type":"item","id":12,"quantity":3,"name":"Ore"},
                {"type":"piece","kind":"blade","id":45,"name":"Sword","other":1},
                {"type":"materials","kind":"blade","id":45,"recipe":"create0","name":"Sword","items":[{"id":12,"quantity":2,"name":"Ore"},{"id":-1,"quantity":2},{"id":7,"quantity":1,"name":"Bone"}]},
                {"type":"item","id":12,"quantity":0,"name":"Ore"},{"type":"item","id":1.5,"quantity":1},{"type":"piece","id":3},{"type":"materials","kind":"gun","id":1,"items":[]},{"type":"other","id":1},7])");
            const Json kept = three.set_wishlist("mh3u", "", *entries);
            CHECK(kept["error"].is_null() && kept["entries"].as_array().size() == 3 && kept["entries"].as_array()[2]["items"].as_array().size() == 2);
            CHECK(three.wishlist("mh3u").dump() == kept.dump());
            fs::path wanted_file;
            for (const auto &f : fs::recursive_directory_iterator(base)) {
                if (f.path().filename() == "wanted.txt") wanted_file = f.path();
            }
            std::ifstream wanted_in(wanted_file, std::ios::binary);
            const auto wanted = mhf::host::parse_wanted(std::string((std::istreambuf_iterator<char>(wanted_in)), std::istreambuf_iterator<char>()));
            CHECK(wanted && wanted->items.size() == 2 && wanted->items[0].id == 12 && wanted->items[0].quantity == 5 && wanted->pieces.size() == 1);
            mhf::host::Owned owned;
            owned.items[12] = 4;
            owned.pieces[{"blade", 45}] = 1;
            std::ofstream(wanted_file.parent_path() / "owned.txt", std::ios::binary) << mhf::host::format_owned(owned);
            const Json have = three.wishlist("mh3u")["owned"];
            CHECK(have["items"]["12"].as_number() == 4 && have["pieces"]["blade:45"].as_number() == 1);
            CHECK(three.set_wishlist("mhfu", "", *entries)["error"].is_string()); // no copy of that game

            // A hunter's own list: apart from the shared one, with that hunter's numbers.
            const std::string ana = mhf::host::hunter_key("Ana"), bo = mhf::host::hunter_key("Bo");
            const fs::path lists = wanted_file.parent_path();
            CHECK(three.wishlist("mh3u", ana)["hunter"].as_string().empty() && three.wishlist("mh3u")["ownedBy"].as_string().empty());
            const Json made = three.set_wishlist("mh3u", ana, Json(Json::Array{entries->as_array()[1]}));
            CHECK(made["error"].is_null() && made["hunter"].as_string() == ana && made["entries"].as_array().size() == 1 && made["owned"].is_null());
            CHECK(made["hunters"].as_array().size() == 1 && made["hunters"].as_array()[0]["name"].as_string() == "Ana" && made["hunters"].as_array()[0]["own"].as_bool(false));
            CHECK(three.wishlist("mh3u")["entries"].as_array().size() == 3 && fs::is_regular_file(lists / "hunters" / ana / "wanted.txt"));
            fs::create_directories(lists / "hunters" / bo);
            fs::create_directories(lists / "hunters" / "not a key");
            owned.items[12] = 9;
            std::ofstream(lists / "hunters" / bo / "owned.txt", std::ios::binary) << mhf::host::format_owned(owned);
            // Bo played last, without a list: the shared one, with Bo's numbers. Then Ana did.
            Json now = three.wishlist("mh3u", std::nullopt);
            CHECK(now["hunter"].as_string().empty() && now["ownedBy"].as_string() == "Bo" && now["owned"]["items"]["12"].as_number() == 9);
            CHECK(now["hunters"].as_array().size() == 2 && !now["hunters"].as_array()[1]["own"].as_bool(true));
            owned.items[12] = 2;
            std::ofstream(lists / "hunters" / ana / "owned.txt", std::ios::binary) << mhf::host::format_owned(owned);
            fs::last_write_time(lists / "hunters" / ana / "owned.txt", fs::last_write_time(lists / "hunters" / bo / "owned.txt") + std::chrono::seconds(5));
            now = three.wishlist("mh3u", std::nullopt);
            CHECK(now["hunter"].as_string() == ana && now["ownedBy"].as_string() == "Ana" && now["owned"]["items"]["12"].as_number() == 2);
            // Deleted: the hunter is still known, and back to the shared list, which cannot be deleted.
            now = three.set_wishlist("mh3u", ana, nullptr);
            CHECK(now["error"].is_null() && now["hunter"].as_string().empty() && now["entries"].as_array().size() == 3 && now["hunters"].as_array().size() == 2);
            CHECK(!fs::exists(lists / "hunters" / ana / "wanted.txt") && fs::exists(lists / "hunters" / ana / "owned.txt"));
            CHECK(three.set_wishlist("mh3u", "", nullptr)["error"].is_string() && three.wishlist("mh3u")["entries"].as_array().size() == 3);
            CHECK(three.set_wishlist("mh3u", "../x", *entries)["error"].is_string());
        }
        fs::create_directories(base / "elsewhere");
        std::ofstream(base / "elsewhere" / library) << "code";
        CHECK(!l.set_executable(base / "elsewhere" / "other.dll"));
        CHECK(l.set_executable(base / "elsewhere" / library));
        Json settings;
        settings["scale"] = 3;
        settings["widescreen"] = true;
        settings["screenLayout"] = "sideways"; // not a layout: ignored
        settings["cornerSize"] = 67;           // to the nearest step of 10
        settings["hudSize"] = 60;
        settings["fps"] = 120; // not for 4 Ultimate: it has "frameCap", 30 or 60
        settings["frameCap"] = 30;
        settings["volume"] = 64.4;
        settings["integerScale"] = true;
        settings["renderScale"] = 12; // past the largest, 8
        settings["screenFilter"] = "sharp";
        settings["analogCamera"] = true;
        settings["analogAimSpeed"] = 60;
        settings["mouseCameraSpeed"] = 150;
        l.set_settings(settings);
        Json blurry;
        blurry["screenFilter"] = "blurry"; // not a filter: ignored
        l.set_settings(blurry);
        const auto plan = l.plan_launch("mh4u");
        CHECK(plan.error.empty());
        CHECK(plan.program == base / program);
        const std::vector<std::string> expected = {
            fs::weakly_canonical(image).string(), "--code", fs::weakly_canonical(base / "elsewhere" / library).string(), "--data",
            (data / "saves" / "CTR-P-BFGP").string(), "--scale", "3", "--layout", "top-corner", "--corner-size", "70", "--widescreen",
            "16:9", "--hud-size", "60", "--render", "8", "--integer-scale", "--screen-filter", "sharp", "--volume", "64", "--analog-camera", "--analog-aim-speed", "60", "--mouse-camera-speed", "150", "--keymap", mhf::host::format_keymap({}), "--padmap", mhf::host::format_padmap({}), "--fps", "30", "--controls-file",
            l.controls_file().string()};
        CHECK(plan.args == expected);
        if (plan.args != expected) {
            for (const auto &a : plan.args) std::fprintf(stderr, "  arg: %s\n", a.c_str());
        }
        CHECK(fs::is_directory(data / "saves" / "CTR-P-BFGP"));
        // The screens chosen in the game's menu come back through the controls file.
        std::ofstream(l.controls_file()) << "option.screenLayout=hidden\noption.cornerSize=120\noption.renderScale=0\noption.integerScale=false\noption.screenFilter=smooth\n"
                                            "option.controlsHintSeen=true\nhud-size=80\noption.frameCap=60\nvolume=35\noption.analogCamera=false\noption.analogCameraTurnSpeed=130\n"
                                            "option.analogAimSpeed=90\noption.mouseCameraSpeed=75\n";
        l.import_game_controls();
        CHECK(l.state()["settings"]["volume"].as_number() == 35);
        CHECK(l.state()["settings"]["hudSize"].as_number() == 80);
        CHECK(l.state()["settings"]["frameCap"].as_number() == 60);
        CHECK(!l.state()["settings"]["analogCamera"].as_bool(true));
        CHECK(l.state()["settings"]["analogCameraTurnSpeed"].as_number() == 130);
        CHECK(l.state()["settings"]["analogAimSpeed"].as_number() == 90);
        CHECK(l.state()["settings"]["mouseCameraSpeed"].as_number() == 75);
        CHECK(!l.state()["settings"]["integerScale"].as_bool());
        CHECK(l.state()["settings"]["screenFilter"].as_string() == "smooth");
        // The kick notice, once shown, is not asked for again.
        CHECK(l.state()["settings"]["controlsHintSeen"].as_bool());
        Json partial;
        partial["actions"]["hunt.kick"] = "KeyV";
        l.set_settings(partial);
        const auto again = l.plan_launch("mh4u").args;
        const auto bound = std::find(again.begin(), again.end(), "--actions");
        CHECK(bound != again.end() && *(bound + 1) == "hunt.kick=KeyV");
        CHECK(std::find(again.begin(), again.end(), "--controls-hint-seen") != again.end());
        CHECK(std::find(plan.args.begin(), plan.args.end(), "--controls-hint-seen") == plan.args.end());
        // The resolution back to automatic: the runtime works it out from the display.
        CHECK(l.state()["settings"]["renderScale"].as_number() == 0);
        CHECK(std::find(again.begin(), again.end(), "--render") == again.end());
        CHECK(std::find(again.begin(), again.end(), "--fps") == again.end()); // 60 is the runtime's own
        CHECK(l.state()["settings"]["screenLayout"].as_string() == "hidden");
        CHECK(l.state()["settings"]["cornerSize"].as_number() == 120);
        CHECK(!fs::exists(l.controls_file()));
        // The state the UI gets marks the copy as a 3DS game.
        bool listed = false;
        const Json state = l.state(); // kept: a range over a temporary's member would dangle
        for (const auto &g : state["games"].as_array()) listed |= g["discId"].as_string() == "CTR-P-BFGP" && g["platform"].as_string() == "3ds";
        CHECK(listed);

        // The game's update: a copy says whether it has it, and starts with the update's own code and file. The files
        // here are not the real update, so what is accepted is written as the launcher would.
        const auto copy_of = [&](const std::string &disc_id) {
            const Json now = l.state();
            for (const auto &g : now["games"].as_array()) {
                if (g["discId"].as_string() == disc_id) return g;
            }
            return Json();
        };
        CHECK(!copy_of("CTR-P-BFGP")["update"].is_string()); // not offered without its code

        // Mods of a 3DS game: the one on top is written last, so it goes over the others.
        {
            const std::string disc = "CTR-P-BFGP";
            const auto text = [](const fs::path &file, const std::string &what) {
                fs::create_directories(file.parent_path());
                std::ofstream(file, std::ios::binary) << what;
            };
            const auto list = [&] {
                const auto args = l.plan_launch("mh4u").args;
                const auto flag = std::find(args.begin(), args.end(), "--mods");
                if (flag == args.end()) return std::string();
                std::ifstream in(fs::path(std::u8string((flag + 1)->begin(), (flag + 1)->end())), std::ios::binary);
                return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            };
            CHECK(l.select_game(disc));
            CHECK(l.state()["mods"]["supported"].as_bool() && list().empty());
            text(base / "mods/under/romfs/a.bin", "1");
            text(base / "mods/under/romfs/b.bin", "1");
            text(base / "mods/over/0004000000126100/romfs/a.bin", "2");
            CHECK(l.import_mods(disc, base / "mods/under").added.size() == 1 && l.import_mods(disc, base / "mods/over").added.size() == 1);
            std::string both = list();
            std::replace(both.begin(), both.end(), '\\', '/');
            const std::size_t under = both.find("under/romfs"), over = both.find("over/romfs");
            CHECK(under != std::string::npos && over != std::string::npos && under < over);
            const Json mods = l.state()["mods"];
            CHECK(mods["on"].as_number() == 2 && mods["items"].as_array().at(0)["name"].as_string() == "over");
            CHECK(mods["items"].as_array().at(0)["conflicts"].as_array().empty() && mods["items"].as_array().at(1)["conflicts"].as_array().size() == 1);
            l.set_mod(disc, "over", false);
            l.set_mod(disc, "under", false);
            CHECK(list().empty());
        }
        const std::string update_library = "0004000E00126100" + fs::path(library).extension().string();
        std::ofstream(base / update_library) << "code";
        CHECK(copy_of("CTR-P-BFGP")["update"].as_string() == "none" && copy_of("CTR-P-BFGP")["updateVersion"].as_string() == "1.1");
        CHECK(copy_of("CTR-P-BFGP")["version"].as_string() == "1.0");
        CHECK(!copy_of("CTR-P-BFGJ")["update"].is_string()); // 4G's update is not one MHForever runs
        const auto cia = [&](const char *name, std::uint64_t title_id, bool encrypted) { // a title with an empty ExeFS
            std::string header(0x2040, '\0');
            header[0] = 0x20, header[1] = 0x20;
            std::string title(0xC00, encrypted ? 'x' : '\0');
            if (!encrypted) {
                title.replace(0x100, 4, "NCCH");
                for (int i = 0; i < 8; ++i) title[static_cast<std::size_t>(0x118 + i)] = static_cast<char>((title_id >> (8 * i)) & 0xFF);
                title[0x181] = 0x04; // the ExHeader's size, 0x400
                title[0x18F] = 0x04; // not encrypted
                title[0x1A0] = 0x03; // the ExeFS, after the ExHeader
                title[0x1A4] = 0x02;
            }
            std::ofstream(base / name, std::ios::binary) << header << title;
            return base / name;
        };
        const auto says = [](const std::string &text, const char *what) { return text.find(what) != std::string::npos; };
        const fs::path eu_update = cia("eu.cia", 0x0004000E00126100ull, false);
        CHECK(says(l.set_game_update("CTR-P-BFGP", eu_update), "not a game update MHForever can read")); // no executable in it
        CHECK(says(l.set_game_update("CTR-P-BFGP", cia("us.cia", 0x0004000E00126300ull, false)), "your copy is 4 Ultimate (Europe)"));
        CHECK(says(l.set_game_update("CTR-P-BFGP", cia("encrypted.cia", 0, true)), "encrypted"));
        CHECK(says(l.set_game_update("CTR-P-BFGP", image), "not a game update"));
        CHECK(says(l.set_game_update("CTR-P-BFGP", cia("other.cia", 0x0004000E00030000ull, false)), "another game"));
        CHECK(says(l.set_game_update("CTR-P-BFGJ", eu_update), "no update"));
        CHECK(says(l.add_game(base / "encrypted.cia", {}).error, "encrypted"));
        CHECK(says(l.add_game(base / "other.cia", {}).error, "0004000E00030000"));
        l.remove_game("CTR-P-BFGE");
        CHECK(says(l.add_game(base / "us.cia", {}).error, "Add your copy of the game first"));
        CHECK(copy_of("CTR-P-BFGP")["update"].as_string() == "none"); // none of it changed the copy
        CHECK(l.set_game_update("CTR-P-BFGP", {}).empty());            // nothing to take away
        fs::remove(base / update_library);
    }
    {
        // A release brings the update's code as its difference from the game's: offered with both there, rebuilt in the
        // copy's folder when it is first needed, again when another release brings another, and gone with the update.
        const fs::path base = dir / "cartridge", data = base / "data", code = base / "code";
#if defined(_WIN32)
        const std::string suffix = ".dll";
#elif defined(__APPLE__)
        const std::string suffix = ".dylib";
#else
        const std::string suffix = ".so";
#endif
        const auto write = [](const fs::path &file, const std::string &text) { std::ofstream(file, std::ios::binary) << text; };
        const auto text = [](const fs::path &file) {
            std::ifstream in(file, std::ios::binary);
            std::stringstream s;
            s << in.rdbuf();
            return s.str();
        };
        const auto release = [&](const std::string &updated) {
            write(base / "updated", updated);
            CHECK(mhf::ctr::code_patch::make(code / ("0004000000126100" + suffix), base / "updated", code / "0004000E00126100.patch").empty());
        };
        const auto mark = [&](const char *state) {
            Json j = *Json::parse(text(data / "launcher.json"));
            for (auto &g : j["games"].array()) {
                if (g["discId"].as_string() == "CTR-P-BFGP") g["update"] = state;
            }
            write(data / "launcher.json", j.dump());
        };
        const auto offered = [](Launcher &l) {
            const Json now = l.state();
            for (const auto &g : now["games"].as_array()) {
                if (g["discId"].as_string() == "CTR-P-BFGP") return g["update"].is_string();
            }
            return false;
        };
        fs::create_directories(code);
        const fs::path patch = code / "0004000E00126100.patch", made = data / "games" / "CTR-P-BFGP" / "code";
        {
            Launcher l(base, data);
            write(patch, "not a patch");
            CHECK(!offered(l));
            write(code / ("0004000000126100" + suffix), std::string(50000, 'a') + "the game's code");
            release(std::string(50000, 'a') + "the updated game's code");
            CHECK(offered(l));
            CHECK(!fs::exists(made)); // nothing is made for who does not use it
        }
        mark("included");
        {
            Launcher l(base, data);
            CHECK(l.select_game("CTR-P-BFGP"));
            CHECK(l.state()["executable"]["found"].as_bool()); // Play is there although its code is still to prepare
            auto plan = l.plan_launch("mh4u");
            CHECK(plan.error.empty() && plan.args.size() > 2);
            const fs::path first = plan.args[2];
            CHECK(first.parent_path() == made && text(first) == text(base / "updated"));
            const auto time = fs::last_write_time(first);
            CHECK(l.plan_launch("mh4u").args[2] == plan.args[2] && fs::last_write_time(first) == time); // not made again
            release(std::string(40000, 'a') + "a later release's");
            plan = l.plan_launch("mh4u");
            CHECK(plan.error.empty() && fs::path(plan.args[2]) != first && !fs::exists(first));
            CHECK(text(plan.args[2]) == text(base / "updated"));
            // Cut short by whatever happened: made again.
            write(plan.args[2], "half");
            CHECK(l.plan_launch("mh4u").error.empty() && text(plan.args[2]) == text(base / "updated"));
            // A release whose two files are not each other's says so, and the game does not start with the wrong code.
            write(code / ("0004000000126100" + suffix), "another");
            fs::remove_all(made);
            CHECK(l.plan_launch("mh4u").error.find("could not be prepared") != std::string::npos && !fs::exists(made / fs::path(plan.args[2]).filename()));
            write(code / ("0004000000126100" + suffix), std::string(50000, 'a') + "the game's code");
            CHECK(l.plan_launch("mh4u").error.empty() && fs::exists(made));
        }
        mark("added");
        {
            Launcher l(base, data);
            CHECK(l.set_game_update("CTR-P-BFGP", {}).empty());
            CHECK(!fs::exists(made)); // with the update, what was made for it
        }
        fs::remove_all(code);
    }
    {
        const fs::path base = dir / "cartridge", data = base / "data";
        const auto edit = [&](const char *state) {
            std::ifstream in(data / "launcher.json", std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            in.close();
            Json j = *Json::parse(text.str());
            for (auto &g : j["games"].array()) {
                if (g["discId"].as_string() == "CTR-P-BFGP") g["update"] = state;
            }
            std::ofstream(data / "launcher.json", std::ios::binary) << j.dump();
        };
#if defined(_WIN32)
        const std::string library = "0004000E00126100.dll";
#elif defined(__APPLE__)
        const std::string library = "0004000E00126100.dylib";
#else
        const std::string library = "0004000E00126100.so";
#endif
        const auto version = [](Launcher &l) {
            const Json now = l.state();
            for (const auto &g : now["games"].as_array()) {
                if (g["discId"].as_string() == "CTR-P-BFGP") return g["version"].as_string();
            }
            return std::string();
        };
        edit("added");
        {
            Launcher l(base, data);
            CHECK(version(l) == "1.1");
            CHECK(l.plan_launch("mh4u").error.find(library) != std::string::npos); // the 1.0's code is not for it
            std::ofstream(base / "elsewhere" / library) << "code";
            CHECK(l.set_executable(base / "elsewhere" / library));
            CHECK(l.plan_launch("mh4u").error.find("no longer there") != std::string::npos);
            const fs::path update = data / "games" / "CTR-P-BFGP" / "update.cia";
            fs::create_directories(update.parent_path());
            std::ofstream(update) << "update";
            const auto plan = l.plan_launch("mh4u");
            CHECK(plan.error.empty());
            const auto at = std::find(plan.args.begin(), plan.args.end(), "--update");
            CHECK(at != plan.args.end() && at + 1 != plan.args.end() && fs::path(*(at + 1)) == update);
            CHECK(plan.args.size() > 2 && fs::path(plan.args[2]).filename() == library);
            // Taken away: the saves are kept, with a copy of them, and the game is the 1.0 again.
            const fs::path saves = data / "saves" / "CTR-P-BFGP";
            fs::create_directories(saves / "savedata" / "0004000000126100");
            std::ofstream(saves / "savedata" / "0004000000126100" / "user1") << "hunter";
            CHECK(l.set_game_update("CTR-P-BFGP", {}).empty());
            CHECK(version(l) == "1.0" && !fs::exists(update));
            CHECK(fs::is_regular_file(saves / "savedata" / "0004000000126100" / "user1"));
            int backups = 0;
            for (const auto &b : fs::directory_iterator(saves / "backups")) backups += fs::is_regular_file(b.path() / "savedata" / "0004000000126100" / "user1");
            CHECK(backups == 1);
            CHECK(l.plan_launch("mh4u").error.empty());
        }
        edit("included");
        Launcher l(base, data);
        CHECK(version(l) == "1.1");
        const auto plan = l.plan_launch("mh4u");
        CHECK(plan.error.empty() && std::find(plan.args.begin(), plan.args.end(), "--update") == plan.args.end());
        CHECK(plan.args.size() > 2 && fs::path(plan.args[2]).filename() == library);
        CHECK(l.set_game_update("CTR-P-BFGP", {}).find("already has the update") != std::string::npos);
    }

    // SteamGridDB game IDs and regional artwork languages in the catalog.
    {
        const auto entry_of = [](std::string_view disc_id) -> const CatalogEntry * {
            for (const auto &e : catalog()) {
                if (disc_id == e.disc_id) return &e;
            }
            return nullptr;
        };
        const auto *mhf1_eu = entry_of("ULES00318");
        const auto *mhf1_us = entry_of("ULUS10084");
        const auto *mhf1_jp = entry_of("ULJM05066");
        const auto *mhf1_fdx_jp = entry_of("ULJM05066-FDX");
        const auto *mhf1_fdx_en = entry_of("ULJM05066-FDX-EN");
        const auto *mhfu_eu = entry_of("ULES01213");
        const auto *mhfu_jp = entry_of("ULJM05500");
        const auto *mhfu_fuc = entry_of("ULJM05500-FUC");
        const auto *mhf2_eu = entry_of("ULES00851");
        const auto *mhf2_us = entry_of("ULUS10266");
        const auto *mhp3_jp = entry_of("ULJM05800");
        const auto *mhp3_en = entry_of("ULJM05800-EN");
        const auto *mhp3_hd = entry_of("NPJB40001");
        const auto *mhp3_hd_en = entry_of("NPJB40001-EN");
        const auto *mh4u_eu = entry_of("CTR-P-BFGP");
        const auto *mh4u_jp = entry_of("CTR-P-BFGJ");
        const auto *mh3u_eu = entry_of("CTR-P-AMHP");
        const auto *mh3u_us = entry_of("CTR-P-AMHE");
        CHECK(mhf1_eu && mhf1_eu->steamgriddb_id == 38802u && std::string_view(mhf1_eu->artwork_language) == "en");
        CHECK(mhf1_us && mhf1_us->steamgriddb_id == 38802u && std::string_view(mhf1_us->artwork_language) == "en");
        CHECK(mhf1_jp && mhf1_jp->steamgriddb_id == 38802u && std::string_view(mhf1_jp->artwork_language) == "ja");
        CHECK(mhf1_fdx_jp && mhf1_fdx_jp->steamgriddb_id == 38802u && std::string_view(mhf1_fdx_jp->artwork_language) == "ja");
        CHECK(mhf1_fdx_en && mhf1_fdx_en->steamgriddb_id == 38802u && std::string_view(mhf1_fdx_en->artwork_language) == "en");
        CHECK(mhfu_eu && mhfu_eu->steamgriddb_id == 21192u && std::string_view(mhfu_eu->artwork_language) == "en");
        CHECK(mhfu_jp && mhfu_jp->steamgriddb_id == 21192u && std::string_view(mhfu_jp->artwork_language) == "ja");
        CHECK(mhfu_fuc && mhfu_fuc->steamgriddb_id == 5496601u && mhfu_fuc->steamgriddb_fallback_id == 21192u &&
              std::string_view(mhfu_fuc->artwork_language) == "en");
        CHECK(mhf2_eu && mhf2_eu->steamgriddb_id == 5270308u && std::string_view(mhf2_eu->artwork_language) == "en");
        CHECK(mhf2_us && mhf2_us->steamgriddb_id == 5270308u && std::string_view(mhf2_us->artwork_language) == "en");
        CHECK(mhp3_jp && mhp3_jp->steamgriddb_id == 35988u && std::string_view(mhp3_jp->artwork_language) == "ja");
        CHECK(mhp3_en && mhp3_en->steamgriddb_id == 35988u && std::string_view(mhp3_en->artwork_language) == "en");
        CHECK(mhp3_hd && mhp3_hd->steamgriddb_id == 35988u && std::string_view(mhp3_hd->artwork_language) == "ja");
        CHECK(mhp3_hd_en && mhp3_hd_en->steamgriddb_id == 35988u && std::string_view(mhp3_hd_en->artwork_language) == "en");
        CHECK(mh4u_eu && mh4u_eu->steamgriddb_id == 5252764u && std::string_view(mh4u_eu->artwork_language) == "en");
        CHECK(mh4u_jp && mh4u_jp->steamgriddb_id == 5252764u && std::string_view(mh4u_jp->artwork_language) == "ja");
        CHECK(mh3u_eu && mh3u_eu->steamgriddb_id == 36834u && std::string_view(mh3u_eu->artwork_language) == "en");
        CHECK(mh3u_us && mh3u_us->steamgriddb_id == 36834u && std::string_view(mh3u_us->artwork_language) == "en");
        // Every catalog entry must declare a SteamGridDB ID so newly added games never silently skip artwork downloads.
        for (const auto &e : catalog()) CHECK(e.steamgriddb_id != 0u);
    }

    // 3DS cartridge SMDH icon extraction on add and startup backfill (synthetic decrypted .cci, no game data).
    {
        const fs::path base = dir / "cartridge_icon", data = base / "data";
        fs::create_directories(data);
        const auto put_le32 = [](std::vector<std::uint8_t> &buf, std::size_t off, std::uint32_t v) {
            for (std::size_t i = 0; i < 4; ++i) buf[off + i] = static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu);
        };
        const auto put_le64 = [](std::vector<std::uint8_t> &buf, std::size_t off, std::uint64_t v) {
            for (std::size_t i = 0; i < 8; ++i) buf[off + i] = static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu);
        };
        const auto make_cci = [&](const char *name, std::uint64_t title_id, const char *smdh_magic) {
            constexpr std::size_t kNcch = 0x1000;
            constexpr std::size_t kExeFs = kNcch + 0x600;
            constexpr std::size_t kSmdh = kExeFs + 0x200;
            constexpr std::size_t kSmdhSize = 0x36C0;
            std::vector<std::uint8_t> img(kSmdh + 0x3A00, 0);
            std::memcpy(img.data() + 0x100, "NCSD", 4);
            put_le64(img, 0x108, title_id);
            put_le32(img, 0x120, static_cast<std::uint32_t>(kNcch / 0x200));
            std::memcpy(img.data() + kNcch + 0x100, "NCCH", 4);
            put_le64(img, kNcch + 0x118, title_id);
            std::memcpy(img.data() + kNcch + 0x150, "CTR-P-BFGP", 10);
            put_le32(img, kNcch + 0x180, 0x400);
            img[kNcch + 0x18F] = 0x04; // NoCrypto
            put_le32(img, kNcch + 0x1A0, 3);    // ExeFS at +0x600
            put_le32(img, kNcch + 0x1A4, 0x1E); // ExeFS size 0x3C00
            std::memcpy(img.data() + kExeFs, "icon", 4);
            put_le32(img, kExeFs + 8, 0);
            put_le32(img, kExeFs + 12, static_cast<std::uint32_t>(kSmdhSize));
            std::memcpy(img.data() + kSmdh, smdh_magic, 4);

            static constexpr std::uint32_t kMortonX[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
            static constexpr std::uint32_t kMortonY[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
            const auto set_px = [&](std::uint32_t x, std::uint32_t y, std::uint16_t rgb565) {
                const std::uint32_t tile = (y / 8) * 6 + (x / 8);
                const std::size_t off = kSmdh + 0x24C0 + (std::size_t(tile) * 64 + kMortonX[x & 7] + kMortonY[y & 7]) * 2;
                img[off] = static_cast<std::uint8_t>(rgb565 & 0xFFu);
                img[off + 1] = static_cast<std::uint8_t>(rgb565 >> 8);
            };
            set_px(0, 0, 0xF800);                                         // red
            set_px(47, 0, 0x07E0);                                        // green
            set_px(0, 47, 0x001F);                                        // blue
            set_px(47, 47, 0xFFFF);                                       // white
            set_px(9, 13, static_cast<std::uint16_t>((20u << 11) | (40u << 5) | 10u)); // (165, 162, 82)

            const fs::path p = base / name;
            std::ofstream out(p, std::ios::binary);
            out.write(reinterpret_cast<const char *>(img.data()), static_cast<std::streamsize>(img.size()));
            return p;
        };
        const auto decode_b64 = [](std::string_view text) {
            const auto val = [](char c) -> int {
                if (c >= 'A' && c <= 'Z') return c - 'A';
                if (c >= 'a' && c <= 'z') return c - 'a' + 26;
                if (c >= '0' && c <= '9') return c - '0' + 52;
                if (c == '+') return 62;
                if (c == '/') return 63;
                return -1;
            };
            std::vector<std::uint8_t> out;
            std::uint32_t buf = 0;
            int bits = 0;
            for (char c : text) {
                if (c == '=') break;
                const int v = val(c);
                if (v < 0) return std::vector<std::uint8_t>{};
                buf = (buf << 6) | static_cast<std::uint32_t>(v);
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    out.push_back(static_cast<std::uint8_t>((buf >> bits) & 0xFFu));
                }
            }
            return out;
        };

        const fs::path good = make_cci("mh4u_icon.cci", 0x0004000000126100ull, "SMDH");
        std::string first_icon;
        {
            Launcher l(base, data);
            const auto added = l.add_game(good, {});
            CHECK(added.game && (*added.game)["discId"].as_string() == "CTR-P-BFGP");
            const Json st = l.state();
            const auto &games = st["games"].as_array();
            CHECK(games.size() == 1);
            first_icon = games.empty() ? std::string() : games[0]["iconUrl"].as_string();
            constexpr std::string_view kPrefix = "data:image/png;base64,";
            CHECK(first_icon.rfind(kPrefix, 0) == 0);
            if (first_icon.rfind(kPrefix, 0) == 0) {
                const auto png = decode_b64(std::string_view(first_icon).substr(kPrefix.size()));
                int w = 0, h = 0, ch = 0;
                stbi_uc *px = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &ch, 3);
                CHECK(px != nullptr && w == 48 && h == 48);
                if (px && w == 48 && h == 48) {
                    const auto px_is = [&](int x, int y, int r, int g, int b) {
                        const int o = (y * 48 + x) * 3;
                        return px[o] == r && px[o + 1] == g && px[o + 2] == b;
                    };
                    CHECK(px_is(0, 0, 255, 0, 0));
                    CHECK(px_is(47, 0, 0, 255, 0));
                    CHECK(px_is(0, 47, 0, 0, 255));
                    CHECK(px_is(47, 47, 255, 255, 255));
                    CHECK(px_is(9, 13, 165, 162, 82));
                }
                stbi_image_free(px);
            }
        }
        // Existing 3DS copies in launcher.json without iconUrl are backfilled on startup.
        {
            std::ifstream in(data / "launcher.json");
            auto saved = Json::parse(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
            CHECK(saved && saved->is_object() && !(*saved)["games"].as_array().empty());
            if (saved && saved->is_object() && !(*saved)["games"].as_array().empty()) {
                (*saved)["games"].array()[0].object().erase("iconUrl");
                std::ofstream(data / "launcher.json") << saved->dump(true);
            }
            Launcher reloaded(base, data);
            const Json st = reloaded.state();
            const auto &games = st["games"].as_array();
            CHECK(games.size() == 1 && games[0]["iconUrl"].as_string() == first_icon);
        }
        // A malformed icon must never prevent adding a valid 3DS cartridge.
        {
            const fs::path bad = make_cci("mh4u_bad_icon.cci", 0x0004000000126300ull, "NOPE");
            Launcher l(base, data);
            const auto added = l.add_game(bad, {});
            CHECK(added.game && (*added.game)["discId"].as_string() == "CTR-P-BFGE");
            const Json st = l.state();
            const auto &games = st["games"].as_array();
            const auto it = std::find_if(games.begin(), games.end(), [](const Json &g) {
                return g["discId"].as_string() == "CTR-P-BFGE";
            });
            CHECK(it != games.end() && (*it)["iconUrl"].as_string().empty());
        }
    }

    fs::remove_all(dir);
    if (failures == 0) std::printf("launcher tests passed\n");
    return failures == 0 ? 0 : 1;
}
