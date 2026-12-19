#include "loadouts.hpp"

#include "loadout_logic.hpp"
#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

#if defined(MHF_HAS_FRONTEND)
#include "psp_frontend.hpp"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
using psp::Context;
using psp::Runtime;

// GameSys (found 2026-12-18 in the European release; the save's layout is the decompilation's UserData at +0x4A0, the
// hunter rank at +0x44BC and the hunt counters at +0x44CC checked earlier with PPSSPP's debugger).
constexpr std::uint32_t kGameSysName = 0x4A0;            // u8[16]: the hunter's name
constexpr std::uint32_t kGameSysEquipmentBox = 0x548;    // 1000 x 12 bytes
constexpr std::uint32_t kGameSysItemBox = 0x3428;        // 1000 x {u16 item, s16 count}
// The pouch is kept twice: the save's copy, and the one the game works with (the item box's menus, quests), which the
// game copies to the save's at times (0x088D8900, and back at 0x088D893C). The sets read the working one and write both.
constexpr std::uint32_t kGameSysPouch = 0x43C8;          // 24 x {u16 item, s16 count}: the save's
constexpr std::uint32_t kGameSysWorkingPouch = 0x6AEA6;  // the same, as the game works with it (mh_inventory_slot)
constexpr std::uint32_t kGameSysEquipmentSets = 0x47D4;  // 20 x 32 bytes
constexpr std::uint32_t kEquipmentBoxSlots = 1000, kItemBoxSlots = 1000;
constexpr std::uint32_t kItemRecord = 24, kItemStackOffset = 3, kItemCount = 1261;
// The box's top menu (lobby_task's chest object, s2 at mh_box_menu_buttons): +0x34 the hall's Small Item Box.
constexpr std::uint32_t kPadSelect = 0x0001;
// The guide under the box's menu (mh_box_guide_frames: 10 bytes a frame, x, y, width, height, style): the top menu's
// frame holds two lines of 16; a third one makes it 48 high.
constexpr std::uint32_t kGuideFrameHeight = 6, kGuideLineHeight = 16, kGuideTwoLines = 32;
constexpr std::uint32_t kSelectSprite = 0x3A; // START is 0x39, the stick 0x38 (the sprites of the game's menus)
constexpr std::uint32_t kGuideFrameColour = 0x801D3905; // what the box's guide gives mh_guide_box
constexpr std::int64_t kBoxSeenUs = 600'000;  // the box's menu counts as open this long after its last frame

constexpr bool kMapped = region::mh_game_sys && region::mh_wiki_items && region::mh_item_box_size &&
                         region::mh_font_ptr && region::mh_font_print_at && region::mh_cockpit &&
                         region::mh_menu_sprite_draw && region::mh_box_guide_frames && region::mh_box_guide_format &&
                         region::mh_guide_box;

// The text tables of the names (the menu text, games/mhfu/wiki: item names in table 1, weapons 3 and 5, armor 7 to 15).
constexpr std::size_t kItemNames = 1, kBladeNames = 3, kGunNames = 5;
constexpr std::array<std::size_t, 5> kArmorNames = {15, 7, 9, 11, 13}; // by kind: legs, head, chest, arms, waist
constexpr std::array<const char *, 7> kKindNames = {"Legs", "Head", "Chest", "Arms", "Waist", "Weapon", "Weapon"};
// The registration's parts: the weapon, then the armor in the game's kind order (legs, head, chest, arms, waist); shown
// in the order of the game's Equipment Set screen.
constexpr std::array<const char *, kSetParts> kPartNames = {"Weapon", "Legs", "Head", "Chest", "Arms", "Waist"};
constexpr std::array<std::size_t, kSetParts> kPartsShown = {0, 2, 3, 4, 5, 1};

struct State {
    std::atomic<bool> on{false};
    Runtime *rt = nullptr;
    psp::Frontend *frontend = nullptr;
    std::filesystem::path folder;
    MenuTextLoader load_text;
    std::vector<std::vector<std::string>> text;
    bool text_loaded = false;
    std::uint32_t label = 0; // guest copy of the guide line's text
    std::uint64_t box_seen_us = 0;
    bool box_in_hall = false;
    int box_slots = 0;       // the Item Box's open slots, from the game (100 per page)
    std::string hunter;      // the file's name: the hunter's name, as hex
    Loadouts sets;
    bool loaded = false;
    // What the sections show: the list, or one set (its index).
    int item_view = -1, equip_view = -1;
    std::string item_note, equip_note;
};

State g;

std::uint64_t now_us() { return g.rt != nullptr ? g.rt->now_us() : 0; }

bool box_open() { return g.on && g.box_seen_us != 0 && now_us() - g.box_seen_us < static_cast<std::uint64_t>(kBoxSeenUs); }

std::uint32_t game_sys() {
    if constexpr (kMapped) {
        auto &m = g.rt->memory();
        const std::uint32_t sys = m.load32(*region::mh_game_sys);
        return m.contains(sys, kGameSysWorkingPouch + kPouchSlots * 4) ? sys : 0;
    }
    return 0;
}

int stack_size(std::uint16_t item) {
    if constexpr (kMapped) {
        if (item == 0 || item >= kItemCount) return 0;
        return g.rt->memory().load8(*region::mh_wiki_items + item * kItemRecord + kItemStackOffset);
    }
    return 0;
}

const std::string *text_at(std::size_t table, std::size_t index) {
    if (!g.text_loaded) {
        g.text_loaded = true;
        if (g.load_text) g.text = g.load_text();
    }
    if (table >= g.text.size() || index >= g.text[table].size()) return nullptr;
    return &g.text[table][index];
}

std::string item_name(std::uint16_t item) {
    const std::string *name = text_at(kItemNames, item);
    return name != nullptr && !name->empty() ? *name : "Item " + std::to_string(item);
}

std::string piece_name(const EquipmentEntry &e) {
    if (e[0] == 0) return "Nothing";
    const std::uint16_t id = static_cast<std::uint16_t>(e[2] | (e[3] << 8));
    const std::uint8_t kind = e[1];
    const std::size_t table = kind == 5 ? kBladeNames : kind == 6 ? kGunNames : kind < 5 ? kArmorNames[kind] : 0;
    const std::string *name = table != 0 ? text_at(table, id) : nullptr;
    if (name != nullptr && !name->empty()) return *name;
    return std::string(kind < kKindNames.size() ? kKindNames[kind] : "Piece") + " " + std::to_string(id);
}

// The decorations attached to a box piece (u16 item ids at +6), named.
std::string piece_decorations(const EquipmentEntry &e) {
    std::string out;
    for (std::size_t i = 0; i < 3; ++i) {
        const std::uint16_t item = static_cast<std::uint16_t>(e[6 + i * 2] | (e[7 + i * 2] << 8));
        if (item == 0 || item >= kItemCount) continue;
        out += out.empty() ? "" : ", ";
        out += item_name(item);
    }
    return out;
}

// --- The game's memory ---

Pouch read_pouch(std::uint32_t sys) {
    auto &m = g.rt->memory();
    Pouch p{};
    for (std::uint32_t i = 0; i < kPouchSlots; ++i) {
        const std::uint32_t at = sys + kGameSysWorkingPouch + i * 4;
        const auto count = static_cast<std::int16_t>(m.load16(at + 2));
        p[i] = {m.load16(at), static_cast<std::uint16_t>(std::max<int>(0, count))};
        if (p[i].count == 0) p[i].item = 0;
    }
    return p;
}

std::vector<ItemStack> read_box(std::uint32_t sys) {
    auto &m = g.rt->memory();
    std::vector<ItemStack> box(static_cast<std::size_t>(std::clamp(g.box_slots, 0, static_cast<int>(kItemBoxSlots))));
    for (std::uint32_t i = 0; i < box.size(); ++i) {
        const std::uint32_t at = sys + kGameSysItemBox + i * 4;
        const auto count = static_cast<std::int16_t>(m.load16(at + 2));
        box[i] = {m.load16(at), static_cast<std::uint16_t>(std::max<int>(0, count))};
        if (box[i].count == 0) box[i].item = 0;
    }
    return box;
}

void write_stacks(std::uint32_t at, std::span<const ItemStack> stacks) {
    auto &m = g.rt->memory();
    for (std::uint32_t i = 0; i < stacks.size(); ++i) {
        const ItemStack s = stacks[i].count == 0 ? ItemStack{} : stacks[i];
        m.store16(at + i * 4, s.item);
        m.store16(at + i * 4 + 2, s.count);
    }
}

std::vector<EquipmentEntry> read_equipment_box(std::uint32_t sys) {
    auto &m = g.rt->memory();
    std::vector<EquipmentEntry> box(kEquipmentBoxSlots);
    for (std::uint32_t i = 0; i < kEquipmentBoxSlots; ++i)
        for (std::uint32_t b = 0; b < 12; ++b) box[i][b] = m.load8(sys + kGameSysEquipmentBox + i * 12 + b);
    return box;
}

SetRegistration read_registration(std::uint32_t sys, std::size_t set) {
    SetRegistration r{};
    for (std::uint32_t b = 0; b < r.size(); ++b) r[b] = g.rt->memory().load8(sys + kGameSysEquipmentSets + static_cast<std::uint32_t>(set) * 32 + b);
    return r;
}

void write_registration(std::uint32_t sys, std::size_t set, const SetRegistration &r) {
    for (std::uint32_t b = 0; b < r.size(); ++b) g.rt->memory().store8(sys + kGameSysEquipmentSets + static_cast<std::uint32_t>(set) * 32 + b, r[b]);
}

// --- The file ---

std::string hunter_key(std::uint32_t sys) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string key;
    for (std::uint32_t i = 0; i < 16; ++i) {
        const std::uint8_t b = g.rt->memory().load8(sys + kGameSysName + i);
        key.push_back(digits[b >> 4]);
        key.push_back(digits[b & 15]);
    }
    return key;
}

std::filesystem::path file_path() { return g.folder / ("hunter-" + g.hunter + ".txt"); }

void save_file() {
    std::error_code ec;
    std::filesystem::create_directories(g.folder, ec);
    const std::filesystem::path path = file_path(), temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << format_loadouts(g.sets);
        if (!out) {
            std::fprintf(stderr, "[loadouts] cannot write %s\n", temp.string().c_str());
            return;
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) std::fprintf(stderr, "[loadouts] cannot save %s: %s\n", path.string().c_str(), ec.message().c_str());
}

// The hunter's file, once per hunter (another character may be loaded later on).
bool ensure_loaded() {
    const std::uint32_t sys = game_sys();
    if (sys == 0) return false;
    const std::string key = hunter_key(sys);
    if (g.loaded && key == g.hunter) return true;
    g.hunter = key;
    g.loaded = true;
    g.item_view = g.equip_view = -1;
    g.item_note.clear();
    g.equip_note.clear();
    std::ifstream in(file_path(), std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    g.sets = parse_loadouts(text.str());
    std::fprintf(stderr, "[loadouts] hunter %s: page %zu\n", g.hunter.substr(0, 16).c_str(), g.sets.page + 1);
    // The game was not saved after the page last changed: its sets are still the page before. Go back to that page,
    // so the next change keeps those sets as theirs (and not as the page the file names).
    const std::vector<EquipmentEntry> box = read_equipment_box(sys);
    PageSets current{};
    for (std::size_t s = 0; s < kSetsPerPage; ++s) {
        const SetRegistration r = read_registration(sys, s);
        if (!registration_empty(r)) current[s] = store_set(r, box);
    }
    if (const auto page = unsaved_page(g.sets, current)) {
        std::fprintf(stderr, "[loadouts] the save still shows page %zu (not saved after the page changed)\n", *page + 1);
        g.sets.page = *page;
        save_file();
        g.equip_note = "The game was not saved after the page last changed: the Equipment Set menus show page " +
                       std::to_string(*page + 1) + " again.";
    }
    return true;
}

// --- Item sets ---

std::string item_summary(const Pouch &items) {
    std::string out;
    int shown = 0, count = 0;
    for (const ItemStack &s : items) {
        if (s.item == 0) continue;
        ++count;
        if (shown < 4) {
            out += (shown ? ", " : "") + item_name(s.item) + (s.count == kEndlessStack ? "" : " x" + std::to_string(s.count));
            ++shown;
        }
    }
    if (count == 0) return "Empty";
    if (count > shown) out += ", +" + std::to_string(count - shown) + " more";
    return out;
}

std::string item_set_title(std::size_t i) {
    const ItemSet &set = g.sets.item_sets[i];
    return std::to_string(i + 1) + ". " + (set.name.empty() ? (set.empty() ? std::string("Empty set") : "Item Set " + std::to_string(i + 1)) : set.name);
}

void save_pouch(std::size_t i) {
    const std::uint32_t sys = game_sys();
    if (sys == 0) return;
    ItemSet &set = g.sets.item_sets[i];
    set.items = clean_item_set(read_pouch(sys), stack_size);
    if (set.name.empty()) set.name = "Item Set " + std::to_string(i + 1);
    save_file();
    int n = 0;
    for (const ItemStack &s : set.items) n += s.item != 0;
    g.item_note = "Saved the pouch (" + std::to_string(n) + (n == 1 ? " item" : " items") + ") as " + set.name + ".";
    std::fprintf(stderr, "[loadouts] item set %zu saved: %d items\n", i + 1, n);
}

void load_set(std::size_t i) {
    const std::uint32_t sys = game_sys();
    if (sys == 0 || !box_open() || g.box_slots <= 0) {
        g.item_note = "Open an item box to load a set.";
        return;
    }
    const ItemSet &set = g.sets.item_sets[i];
    const ItemSetLoad r = load_item_set(set.items, read_pouch(sys), read_box(sys), stack_size);
    write_stacks(sys + kGameSysItemBox, r.box);
    write_stacks(sys + kGameSysPouch, r.pouch);
    write_stacks(sys + kGameSysWorkingPouch, r.pouch);
    int n = 0;
    for (const ItemStack &s : r.pouch) n += s.item != 0;
    std::string note = "Loaded " + (set.name.empty() ? item_set_title(i) : set.name) + ": " + std::to_string(n) + (n == 1 ? " item" : " items") + " in the pouch.";
    if (!r.missing.empty()) {
        note += " Not enough in the box:";
        for (std::size_t k = 0; k < r.missing.size(); ++k)
            note += (k ? ", " : " ") + item_name(r.missing[k].item) + " x" + std::to_string(r.missing[k].count);
        note += ".";
    }
    if (!r.kept.empty()) {
        note += " Kept in the pouch:";
        for (std::size_t k = 0; k < r.kept.size(); ++k) note += (k ? ", " : " ") + item_name(r.kept[k].item);
        note += stack_size(r.kept.front().item) == kEndlessStack ? " (it never goes in the box)." : " (the box is full).";
    }
    g.item_note = note;
    std::fprintf(stderr, "[loadouts] item set %zu loaded: %d items, %zu short, %zu kept\n", i + 1, n, r.missing.size(), r.kept.size());
}

#if defined(MHF_HAS_FRONTEND)
using overlay::MenuItem;

MenuItem row(MenuItem::Kind kind, int id, std::string label, std::string detail = {}) {
    MenuItem m;
    m.kind = kind;
    m.id = id;
    m.label = std::move(label);
    m.detail = std::move(detail);
    return m;
}

// Row ids: 0-99 the sets of the list; 100 and up one set's buttons.
enum : int { kLoad = 100, kSave, kName, kDelete, kBack, kPage, kEquipName };

std::vector<MenuItem> item_rows() {
    std::vector<MenuItem> rows;
    if (!ensure_loaded()) {
        rows.push_back(row(MenuItem::Kind::Info, 0, "The sets show once a hunter is loaded."));
        return rows;
    }
    const std::uint32_t sys = game_sys();
    const Pouch pouch = read_pouch(sys);
    if (!g.item_note.empty()) rows.push_back(row(MenuItem::Kind::Info, 0, g.item_note));
    if (g.item_view < 0) {
        int used = 0;
        for (const ItemStack &s : pouch) used += s.item != 0;
        rows.push_back(row(MenuItem::Kind::Info, 0,
                           "Pouch: " + std::to_string(used) + " of 24 slots used. Choose a set to see it, load it or save the pouch in it."));
        for (std::size_t i = 0; i < kItemSets; ++i)
            rows.push_back(row(MenuItem::Kind::Button, static_cast<int>(i), item_set_title(i), item_summary(g.sets.item_sets[i].items)));
        return rows;
    }
    const auto i = static_cast<std::size_t>(g.item_view);
    const ItemSet &set = g.sets.item_sets[i];
    const std::vector<ItemStack> box = read_box(sys);
    rows.push_back(row(MenuItem::Kind::Heading, 0, item_set_title(i)));
    MenuItem load = row(MenuItem::Kind::Button, kLoad, "Load into the pouch",
                        "Puts the pouch away in the Item Box, then takes this set's items out of it.");
    load.enabled = !set.empty() && box_open();
    rows.push_back(load);
    rows.push_back(row(MenuItem::Kind::Button, kSave, set.empty() ? "Save the pouch here" : "Replace with the pouch",
                       "Keeps what the pouch holds now as this set."));
    MenuItem name = row(MenuItem::Kind::Text, kName, "Name");
    name.text = set.name;
    name.actions = {"Save"};
    rows.push_back(name);
    rows.push_back(row(MenuItem::Kind::Heading, 0, set.empty() ? "Nothing in this set yet" : "In this set"));
    for (const ItemStack &s : set.items) {
        if (s.item == 0) continue;
        const int have = item_available(s.item, pouch, box, stack_size);
        std::string line = item_name(s.item);
        if (s.count != kEndlessStack) {
            line += "  x" + std::to_string(s.count);
            line += have >= s.count ? "   (" + std::to_string(have) + " in the box and pouch)" : "   (only " + std::to_string(have) + " in the box and pouch)";
        }
        rows.push_back(row(MenuItem::Kind::Info, 0, line));
    }
    if (!set.empty() || !set.name.empty()) {
        MenuItem del = row(MenuItem::Kind::Button, kDelete, "Delete this set");
        del.danger = true;
        rows.push_back(del);
    }
    rows.push_back(row(MenuItem::Kind::Button, kBack, "Back to the sets"));
    return rows;
}

void item_activated(int id, int) {
    if (!ensure_loaded()) return;
    if (g.item_view < 0) {
        if (id >= 0 && id < static_cast<int>(kItemSets)) {
            g.item_view = id;
            g.item_note.clear();
        }
        return;
    }
    const auto i = static_cast<std::size_t>(g.item_view);
    switch (id) {
    case kLoad: load_set(i); break;
    case kSave: save_pouch(i); break;
    case kDelete:
        g.sets.item_sets[i] = {};
        save_file();
        g.item_note = "Deleted set " + std::to_string(i + 1) + ".";
        g.item_view = -1;
        break;
    case kBack:
        g.item_view = -1;
        g.item_note.clear();
        break;
    default: break;
    }
}

void item_typed(int id, const std::string &text) {
    if (id != kName || g.item_view < 0 || !ensure_loaded()) return;
    g.sets.item_sets[static_cast<std::size_t>(g.item_view)].name = clean_set_name(text);
    save_file();
}

bool item_back() {
    if (g.item_view < 0) return false;
    g.item_view = -1;
    g.item_note.clear();
    return true;
}

// --- Equipment set pages ---

std::string set_title(std::size_t page, std::size_t set) {
    const std::string &name = g.sets.set_names[page][set];
    return "Set " + std::to_string(page * kSetsPerPage + set + 1) + (name.empty() ? "" : "  " + name);
}

std::string set_summary(const SetRegistration &r, std::span<const EquipmentEntry> box) {
    if (registration_empty(r)) return "Empty";
    std::string out;
    const std::uint16_t weapon = registration_index(r, 0);
    out = weapon < box.size() ? piece_name(box[weapon]) : "No weapon";
    int armor = 0;
    for (std::size_t part = 1; part < kSetParts; ++part) armor += registration_index(r, part) < box.size();
    return out + ", " + std::to_string(armor) + " armor " + (armor == 1 ? "piece" : "pieces");
}

// The page's sets as they are now: the game's own for the page shown, else the stored ones.
SetRegistration page_set(std::uint32_t sys, std::size_t page, std::size_t set, std::span<const EquipmentEntry> box) {
    if (page == g.sets.page) return read_registration(sys, set);
    const auto &stored = g.sets.stored[page][set];
    if (!stored) {
        SetRegistration empty{};
        for (std::size_t part = 0; part < kSetParts; ++part) set_registration_index(empty, part, kNoBoxIndex);
        return empty;
    }
    return restore_set(*stored, box);
}

void change_page(std::size_t page) {
    const std::uint32_t sys = game_sys();
    if (sys == 0 || page >= kEquipmentPages || page == g.sets.page) return;
    if (!box_open()) {
        g.equip_note = "Open an item box to change the page.";
        return;
    }
    const std::vector<EquipmentEntry> box = read_equipment_box(sys);
    // The game's sets go away with the box entries they name; the new page's come back where their pieces are now.
    for (std::size_t s = 0; s < kSetsPerPage; ++s) {
        const SetRegistration r = read_registration(sys, s);
        g.sets.stored[g.sets.page][s] = registration_empty(r) ? std::nullopt : std::optional<StoredSet>(store_set(r, box));
    }
    int lost = 0;
    for (std::size_t s = 0; s < kSetsPerPage; ++s) {
        int missing = 0;
        const SetRegistration r = page_set(sys, page, s, box);
        write_registration(sys, s, r);
        (void)restore_set(g.sets.stored[page][s].value_or(StoredSet{}), box, &missing);
        lost += g.sets.stored[page][s] ? missing : 0;
        g.sets.stored[page][s] = registration_empty(r) ? std::nullopt : std::optional<StoredSet>(store_set(r, box));
    }
    std::fprintf(stderr, "[loadouts] equipment set page %zu -> %zu (%d pieces no longer in the box)\n", g.sets.page + 1, page + 1, lost);
    g.sets.page = page;
    save_file();
    g.equip_note = "The game's Equipment Set menus now show sets " + std::to_string(page * kSetsPerPage + 1) + " to " +
                   std::to_string(page * kSetsPerPage + kSetsPerPage) + ". Save the game to keep this page in the save." +
                   (lost > 0 ? " " + std::to_string(lost) + " pieces are no longer in the box: their parts are empty." : "");
}

std::vector<MenuItem> equip_rows() {
    std::vector<MenuItem> rows;
    if (!ensure_loaded()) {
        rows.push_back(row(MenuItem::Kind::Info, 0, "The sets show once a hunter is loaded."));
        return rows;
    }
    const std::uint32_t sys = game_sys();
    const std::vector<EquipmentEntry> box = read_equipment_box(sys);
    if (!g.equip_note.empty()) rows.push_back(row(MenuItem::Kind::Info, 0, g.equip_note));
    if (g.equip_view < 0) {
        MenuItem page = row(MenuItem::Kind::Choice, kPage, "Page");
        for (std::size_t p = 0; p < kEquipmentPages; ++p)
            page.options.push_back(std::to_string(p * kSetsPerPage + 1) + "-" + std::to_string(p * kSetsPerPage + kSetsPerPage));
        page.value = static_cast<int>(g.sets.page);
        page.detail = "The page the game's Equipment Set menus show (Change Equipment in the item box).";
        page.enabled = box_open();
        rows.push_back(page);
        for (std::size_t s = 0; s < kSetsPerPage; ++s)
            rows.push_back(row(MenuItem::Kind::Button, static_cast<int>(s), set_title(g.sets.page, s),
                               set_summary(read_registration(sys, s), box)));
        return rows;
    }
    const auto s = static_cast<std::size_t>(g.equip_view);
    const SetRegistration r = read_registration(sys, s);
    rows.push_back(row(MenuItem::Kind::Heading, 0, set_title(g.sets.page, s)));
    MenuItem name = row(MenuItem::Kind::Text, kEquipName, "Name");
    name.text = g.sets.set_names[g.sets.page][s];
    name.actions = {"Save"};
    rows.push_back(name);
    if (registration_empty(r)) {
        rows.push_back(row(MenuItem::Kind::Info, 0, "Empty. Register a set with Change Equipment > Reg Curr Equip or EditEquipmentSet."));
    } else {
        for (const std::size_t part : kPartsShown) {
            const std::uint16_t index = registration_index(r, part);
            std::string line = std::string(kPartNames[part]) + ": " + (index < box.size() ? piece_name(box[index]) : "Nothing");
            if (index < box.size()) {
                const std::string decorations = piece_decorations(box[index]);
                if (!decorations.empty()) line += "  (" + decorations + ")";
            }
            rows.push_back(row(MenuItem::Kind::Info, 0, line));
        }
        rows.push_back(row(MenuItem::Kind::Info, 0, "Its stats and skills: Change Equipment > Equipment Set, which equips it with X."));
    }
    rows.push_back(row(MenuItem::Kind::Button, kBack, "Back to the sets"));
    return rows;
}

void equip_activated(int id, int) {
    if (!ensure_loaded()) return;
    if (g.equip_view < 0) {
        if (id >= 0 && id < static_cast<int>(kSetsPerPage)) {
            g.equip_view = id;
            g.equip_note.clear();
        }
        return;
    }
    if (id == kBack) {
        g.equip_view = -1;
        g.equip_note.clear();
    }
}

void equip_changed(int id, int value) {
    if (id == kPage && ensure_loaded() && value >= 0) change_page(static_cast<std::size_t>(value));
}

void equip_typed(int id, const std::string &text) {
    if (id != kEquipName || g.equip_view < 0 || !ensure_loaded()) return;
    g.sets.set_names[g.sets.page][static_cast<std::size_t>(g.equip_view)] = clean_set_name(text);
    save_file();
}

bool equip_back() {
    if (g.equip_view < 0) return false;
    g.equip_view = -1;
    g.equip_note.clear();
    return true;
}
#endif

// --- Hooks ---

// The box's top menu has moved its cursor (s0 the buttons pressed this frame, s2 the box): SELECT opens the sets.
void on_box_menu_buttons(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        if (!g.on) return;
        g.box_seen_us = rt.now_us();
        g.box_in_hall = rt.memory().load8(ctx.gpr[18] + 0x34) != 0;
        Context call = ctx;
        call.gpr[4] = rt.memory().load32(*region::mh_game_sys);
        rt.call(call, *region::mh_item_box_size);
        g.box_slots = static_cast<std::int16_t>(call.gpr[2]);
#if defined(MHF_HAS_FRONTEND)
        if ((ctx.gpr[16] & kPadSelect) != 0 && g.frontend != nullptr) {
            std::fprintf(stderr, "[loadouts] SELECT in the %s box: %d slots open\n", g.box_in_hall ? "hall's" : "home", g.box_slots);
            g.item_view = -1;
            g.item_note.clear();
            g.frontend->open_game_section("Item Sets");
        }
#endif
    }
}

// The box's guide is about to draw its frame (s1 the guide: 0 the top menu's): a third line needs it 48 high.
void on_box_guide_frame(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        if (ctx.gpr[17] != 0) return;
        auto &m = rt.memory();
        const std::uint32_t height = *region::mh_box_guide_frames + kGuideFrameHeight;
        if (m.contains(height, 2)) m.store16(height, g.on ? kGuideTwoLines + kGuideLineHeight : kGuideTwoLines);
    }
}

// "SELECT: Item Sets", a guide line whose frame's top left is at (x, y): the button 10 in, the text after it.
void draw_select_line(Runtime &rt, const Context &ctx, std::int32_t x, std::int32_t y) {
    if constexpr (kMapped) {
        auto &m = rt.memory();
        const std::uint32_t font = m.load32(*region::mh_font_ptr), cockpit = m.load32(*region::mh_cockpit);
        if (font == 0 || cockpit == 0 || g.label == 0) return;
        Context call = ctx;
        call.gpr[4] = font;
        call.gpr[5] = static_cast<std::uint32_t>(x + 0x20);
        call.gpr[6] = static_cast<std::uint32_t>(y + 1);
        call.gpr[7] = *region::mh_box_guide_format;
        call.gpr[8] = g.label;
        rt.call(call, *region::mh_font_print_at);
        call = ctx;
        call.gpr[4] = cockpit;
        call.gpr[5] = static_cast<std::uint32_t>(x + 0xA) & 0xFFFF;
        call.gpr[6] = static_cast<std::uint32_t>(y) & 0xFFFF;
        call.gpr[7] = kSelectSprite;
        rt.call(call, *region::mh_menu_sprite_draw);
    }
}

// The top menu's guide has drawn its two lines (s0 its frame record): "SELECT: Item Sets" goes under them.
void on_box_guide_lines(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        auto &m = rt.memory();
        const std::uint32_t frame = ctx.gpr[16];
        if (!g.on || !m.contains(frame, 10)) return;
        const auto x = static_cast<std::int16_t>(m.load16(frame)), y = static_cast<std::int16_t>(m.load16(frame + 2));
        draw_select_line(rt, ctx, x, y + 2 * static_cast<std::int32_t>(kGuideLineHeight));
    }
}

// The top menu is drawn (s0 the box). The hall's Small Item Box draws no guide: its one line gets a frame of its own,
// where the home box's guide is (its first frame of mh_box_guide_frames), drawn as the game draws that one.
void on_box_menu_drawn(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        auto &m = rt.memory();
        const std::uint32_t box = ctx.gpr[16], frame = *region::mh_box_guide_frames, cockpit = m.load32(*region::mh_cockpit);
        if (!g.on || !m.contains(box + 0x34, 1) || m.load8(box + 0x34) == 0 || !m.contains(frame, 10) || cockpit == 0) return;
        if (m.load8(box + 0x38) != 0) return; // a submenu is open
        const auto x = static_cast<std::int16_t>(m.load16(frame)), y = static_cast<std::int16_t>(m.load16(frame + 2));
        Context call = ctx;
        call.gpr[4] = cockpit;
        call.gpr[5] = static_cast<std::uint32_t>(x);
        call.gpr[6] = static_cast<std::uint32_t>(y);
        call.gpr[7] = m.load16(frame + 4);
        call.gpr[8] = kGuideLineHeight;
        call.gpr[9] = kGuideFrameColour;
        call.gpr[10] = m.load8(frame + 8);
        rt.call(call, *region::mh_guide_box);
        draw_select_line(rt, ctx, x, y);
    }
}

} // namespace

bool loadouts_mapped() { return kMapped; }
void set_loadouts(bool on) { g.on = on; }
bool loadouts_on() { return g.on; }

void attach_loadouts(Runtime &rt, psp::Frontend *frontend, std::filesystem::path folder, MenuTextLoader text, bool on) {
    g.on = on;
    if constexpr (kMapped) {
        g.rt = &rt;
        g.frontend = frontend;
        g.folder = std::move(folder);
        g.load_text = std::move(text);
        // The guide line's text, in the language of the game's menus as far as the PSP's language says.
        static constexpr std::array<const char *, 6> kLabels = {"Item Sets", "Item Sets", "Sets d'objets", "Sets de objetos",
                                                                "Item-Sets", "Set di oggetti"};
        const int language = rt.options().system_language;
        const char *label = kLabels[static_cast<std::size_t>(language >= 0 && language < 6 ? language : 1)];
        if (const auto block = rt.allocate_kernel_block("loadouts guide", 32)) {
            g.label = *block;
            for (std::uint32_t i = 0; i < 32; ++i) rt.memory().store8(g.label + i, 0);
            for (std::uint32_t i = 0; label[i] != 0 && i < 31; ++i) rt.memory().store8(g.label + i, static_cast<std::uint8_t>(label[i]));
        }
        rt.register_hook("mh_box_menu_buttons", &on_box_menu_buttons);
        rt.register_hook("mh_box_guide_frame", &on_box_guide_frame);
        rt.register_hook("mh_box_guide_lines", &on_box_guide_lines);
        rt.register_hook("mh_box_menu_drawn", &on_box_menu_drawn);
#if defined(MHF_HAS_FRONTEND)
        if (frontend != nullptr) {
            psp::Frontend::GameSection items;
            items.name = "Item Sets";
            items.subtitle = "Pouches kept for later. From an item box, a set fills the pouch with what the box has.";
            items.shown = [] { return box_open(); };
            items.rows = item_rows;
            items.activated = item_activated;
            items.typed = item_typed;
            items.back = item_back;
            frontend->add_game_section(std::move(items));
            psp::Frontend::GameSection equip;
            equip.name = "Equipment Sets";
            equip.subtitle = "Names and five pages of 20 for the game's own equipment sets.";
            equip.shown = [] { return box_open(); };
            equip.rows = equip_rows;
            equip.activated = equip_activated;
            equip.changed = equip_changed;
            equip.typed = equip_typed;
            equip.back = equip_back;
            frontend->add_game_section(std::move(equip));
        }
#else
        (void)frontend;
#endif
        if (on) std::fprintf(stderr, "[loadouts] item sets and equipment set pages on (SELECT in an item box's menu)\n");
    } else {
        (void)rt;
        (void)frontend;
        (void)folder;
        (void)text;
    }
}

} // namespace mhf::mhfu
