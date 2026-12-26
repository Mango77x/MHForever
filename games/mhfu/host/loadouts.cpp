#include "loadouts.hpp"

#include "game_ui.hpp"
#include "loadout_logic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string_view>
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
// The guide under the box's menu (mh_box_guide_frames: 10 bytes a frame, x, y, width, height, style): the top menu's
// frame holds two lines of 16; a third one makes it 48 high.
constexpr std::uint32_t kGuideFrameHeight = 6, kGuideLineHeight = 16, kGuideTwoLines = 32;
constexpr std::uint32_t kSelectSprite = 0x3A; // START is 0x39, the stick 0x38 (the sprites of the game's menus)
constexpr std::uint32_t kGuideFrameColour = 0x801D3905; // what the box's guide gives mh_guide_box
constexpr std::int64_t kBoxSeenUs = 600'000;  // the box's menu counts as open this long after its last frame

constexpr bool kMapped = kGameUiMapped && region::mh_game_sys && region::mh_wiki_items && region::mh_item_box_size &&
                         region::mh_font_ptr && region::mh_font_print_at && region::mh_cockpit &&
                         region::mh_menu_sprite_draw && region::mh_box_guide_frames && region::mh_box_guide_format &&
                         region::mh_guide_box && region::mh_weapon_tree_buttons && region::mh_ui_sound && region::mh_sound_manager;

// The text tables of the names (the menu text, games/mhfu/wiki: item names in table 1, weapons 3 and 5, armor 7 to 15).
constexpr std::size_t kItemNames = 1, kBladeNames = 3, kGunNames = 5;
constexpr std::array<std::size_t, 5> kArmorNames = {15, 7, 9, 11, 13}; // by kind: legs, head, chest, arms, waist
constexpr std::array<const char *, 7> kKindNames = {"Legs", "Head", "Chest", "Arms", "Waist", "Weapon", "Weapon"};
// The registration's parts are the weapon, then the armor in the game's kind order (legs, head, chest, arms, waist);
// shown in the order of the game's Equipment Set screen.
constexpr std::array<std::size_t, kSetParts> kPartsShown = {0, 2, 3, 4, 5, 1};

// The menus' sounds (mh_ui_sound).
constexpr std::uint32_t kSoundPage = 0x11, kSoundConfirm = 0x13, kSoundBack = 0x14, kSoundRefuse = 0x15, kSoundCursor = 0x17;

// A block of guest memory: a box that draws nothing (it reads as open on a list it does not have), then GameUi's.
constexpr std::uint32_t kBlockIdle = 0x00, kBlockUi = 0x80, kBlockLabel = kBlockUi + GameUi::kBlockBytes, kBlockBytes = kBlockLabel + 0x20;
constexpr std::uint32_t kBoxSubmenu = 0x38, kBoxShown = 0x60;

enum class Tab { items, equipment };
enum class Mode { list, replace, remove, name }; // a question, or the name being written, is shown in place of the set

struct State {
    std::atomic<bool> on{false};
    Runtime *rt = nullptr;
    std::filesystem::path folder;
    MenuTextLoader load_text;
    std::vector<std::vector<std::string>> text;
    bool text_loaded = false;
    std::uint32_t block = 0;
    std::uint64_t box_seen_us = 0;
    int box_slots = 0;       // the Item Box's open slots, from the game (100 per page)
    std::string hunter;      // the file's name: the hunter's name, as hex
    Loadouts sets;
    bool loaded = false;
    // The screen.
    bool open = false;
    Tab tab = Tab::items;
    Mode mode = Mode::list;
    std::array<std::size_t, 2> cursor{}, top{}; // by tab
    std::size_t page = 0;                       // the equipment sets' page looked at
    std::string name;                           // being written
    std::size_t key = 0;
    std::string note; // what the last button did
};

State g;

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
        out.close(); // a file this short is still in the stream's buffer: a full disk shows only here
        if (!out) {
            std::fprintf(stderr, "[loadouts] cannot write %s\n", temp.string().c_str());
            std::filesystem::remove(temp, ec);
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
    g.note.clear();
    g.cursor = g.top = {};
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
        g.note = "Not saved last time: page " + std::to_string(*page + 1) + " is back";
    }
    g.page = g.sets.page;
    return true;
}

// --- Item sets ---

std::string item_set_name(std::size_t i) {
    const ItemSet &set = g.sets.item_sets[i];
    return !set.name.empty() ? set.name : set.empty() ? std::string() : "Item Set " + std::to_string(i + 1);
}

int used_slots(const Pouch &pouch) {
    return static_cast<int>(std::count_if(pouch.begin(), pouch.end(), [](const ItemStack &s) { return s.item != 0; }));
}

std::string count_of(std::size_t n, const char *one, const char *many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

void save_pouch(std::uint32_t sys, std::size_t i) {
    ItemSet &set = g.sets.item_sets[i];
    set.items = clean_item_set(read_pouch(sys), stack_size);
    if (set.name.empty()) set.name = "Item Set " + std::to_string(i + 1);
    save_file();
    g.note = "The pouch is saved here";
    std::fprintf(stderr, "[loadouts] item set %zu saved: %d items\n", i + 1, used_slots(set.items));
}

void load_set(std::uint32_t sys, std::size_t i) {
    const ItemSetLoad r = load_item_set(g.sets.item_sets[i].items, read_pouch(sys), read_box(sys), stack_size);
    write_stacks(sys + kGameSysItemBox, r.box);
    write_stacks(sys + kGameSysPouch, r.pouch);
    write_stacks(sys + kGameSysWorkingPouch, r.pouch);
    g.note = "In the pouch";
    if (!r.missing.empty()) g.note += ", " + count_of(r.missing.size(), "item", "items") + " short";
    if (!r.kept.empty()) g.note += ", " + count_of(r.kept.size(), "other item", "other items") + " kept";
    std::fprintf(stderr, "[loadouts] item set %zu loaded: %d items, %zu short, %zu kept\n", i + 1, used_slots(r.pouch), r.missing.size(), r.kept.size());
}

// --- Equipment set pages ---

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

void change_page(std::uint32_t sys, std::size_t page) {
    if (page >= kEquipmentPages || page == g.sets.page) return;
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
    g.note = lost > 0 ? count_of(static_cast<std::size_t>(lost), "piece is", "pieces are") + " no longer in the box" : "Save the game to keep this page";
}

// --- The screen ---

// The layout (480 x 272): the sets on the left, the one under the cursor on the right.
constexpr int kListX = 8, kListW = 168, kPanelX = kListX + kListW, kPanelW = 472 - kPanelX, kTopY = 24, kPanelH = 232;
constexpr int kIn = kPanelX + 10, kInRight = kPanelX + kPanelW - 10, kTitleY = kTopY + 8, kRowsY = 48, kHelpY = 258;
constexpr int kNoteY = kTopY + kPanelH - 16;
constexpr std::size_t kRows = 12;
constexpr int kColumnW = (kInRight - kIn) / 2;
// What a name is written with, a row of the screen's keys each kKeyColumns; the last one is the space.
constexpr std::string_view kKeys = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-='\".,:;!?&/() ";
constexpr std::size_t kKeyColumns = 13, kNameMax = 20;
static_assert(kKeys.size() % kKeyColumns == 0);
constexpr int kKeyStep = 20, kKeysY = 104;

class Screen : GameUi {
public:
    using GameUi::kSelect;

    Screen(Runtime &rt, const Context &ctx, std::uint32_t sys) : GameUi(rt, ctx, g.block + kBlockUi), sys_(sys) {}

    void input(std::uint32_t pressed);
    void draw();
    void sound(std::uint32_t id) {
        if constexpr (kMapped) call(*region::mh_ui_sound, {m_.load32(*region::mh_sound_manager), 0, id});
    }

private:
    [[nodiscard]] static bool items() { return g.tab == Tab::items; }
    [[nodiscard]] static std::size_t tab() { return items() ? 0 : 1; }
    [[nodiscard]] static std::size_t at() { return g.cursor[tab()]; }
    [[nodiscard]] static std::string &set_name() { return items() ? g.sets.item_sets[at()].name : g.sets.set_names[g.page][at()]; }
    [[nodiscard]] static std::string heading();
    void name_input(std::uint32_t pressed);
    void question_input(std::uint32_t pressed);
    void move(std::uint32_t pressed);
    void item_input(std::uint32_t pressed);
    void equipment_input(std::uint32_t pressed);
    void draw_list();
    void draw_items();
    void draw_equipment();
    void draw_question();
    void draw_name();
    void draw_help();

    std::uint32_t sys_ = 0;
};

// "~" starts one of the game's printing codes.
std::string printable(std::string s) {
    std::replace(s.begin(), s.end(), '~', '-');
    return s;
}

std::string Screen::heading() {
    const std::string name = items() ? item_set_name(at()) : set_name();
    const std::size_t number = items() ? at() + 1 : g.page * kSetsPerPage + at() + 1;
    return (items() ? "" : "Set ") + std::to_string(number) + (items() ? ". " : "  ") + printable(name);
}

void Screen::name_input(std::uint32_t b) {
    const std::size_t rows = kKeys.size() / kKeyColumns, row = g.key / kKeyColumns, column = g.key % kKeyColumns;
    if (b & kBack) {
        g.mode = Mode::list;
        sound(kSoundBack);
    } else if (b & kStart) {
        set_name() = clean_set_name(g.name);
        save_file();
        g.mode = Mode::list;
        sound(kSoundConfirm);
    } else if (b & kSquare) {
        sound(g.name.empty() ? kSoundRefuse : kSoundBack);
        if (!g.name.empty()) g.name.pop_back();
    } else if (b & kConfirm) {
        const bool room = g.name.size() < kNameMax;
        if (room) g.name.push_back(kKeys[g.key]);
        sound(room ? kSoundConfirm : kSoundRefuse);
    } else if (b & (kUp | kDown | kLeft | kRight)) {
        const std::size_t r = b & kUp ? (row + rows - 1) % rows : b & kDown ? (row + 1) % rows : row;
        const std::size_t c = b & (kUp | kDown) ? column : (column + (b & kLeft ? kKeyColumns - 1 : 1)) % kKeyColumns;
        g.key = r * kKeyColumns + c;
        sound(kSoundCursor);
    }
}

void Screen::question_input(std::uint32_t b) {
    if (b & kConfirm) {
        if (g.mode == Mode::replace) {
            save_pouch(sys_, at());
        } else {
            g.sets.item_sets[at()] = {};
            save_file();
            g.note = "Deleted";
        }
        sound(kSoundConfirm);
        g.mode = Mode::list;
    } else if (b & kBack) {
        sound(kSoundBack);
        g.mode = Mode::list;
    }
}

void Screen::move(std::uint32_t b) {
    const std::size_t count = items() ? kItemSets : kSetsPerPage;
    std::size_t &cursor = g.cursor[tab()];
    if (b & kUp) cursor = (cursor + count - 1) % count;
    else cursor = (cursor + 1) % count;
    sound(kSoundCursor);
}

void Screen::item_input(std::uint32_t b) {
    const ItemSet &set = g.sets.item_sets[at()];
    if (b & (kLeft | kRight)) { // a screen of rows at a time
        std::size_t &cursor = g.cursor[0];
        cursor = b & kRight ? std::min(cursor + kRows, kItemSets - 1) : cursor - std::min(cursor, kRows);
        sound(kSoundPage);
    } else if (b & kConfirm) {
        sound(kSoundConfirm);
        if (set.empty()) save_pouch(sys_, at());
        else load_set(sys_, at());
    } else if (b & kSquare) {
        sound(kSoundConfirm);
        if (set.empty()) save_pouch(sys_, at());
        else g.mode = Mode::replace;
    } else if (b & kSelect) {
        const bool none = set.empty() && set.name.empty();
        sound(none ? kSoundRefuse : kSoundConfirm);
        if (!none) g.mode = Mode::remove;
    }
}

void Screen::equipment_input(std::uint32_t b) {
    if (b & (kLeft | kRight)) {
        g.page = (g.page + (b & kRight ? 1 : kEquipmentPages - 1)) % kEquipmentPages;
        sound(kSoundPage);
    } else if (b & kConfirm) {
        sound(g.page == g.sets.page ? kSoundRefuse : kSoundConfirm);
        change_page(sys_, g.page);
    }
}

void Screen::input(std::uint32_t b) {
    if (b == 0) return;
    if (g.mode == Mode::name) return name_input(b);
    if (g.mode != Mode::list) return question_input(b);
    g.note.clear();
    if (b & kBack) {
        g.open = false;
        sound(kSoundBack);
    } else if (b & (kL | kR)) {
        g.tab = items() ? Tab::equipment : Tab::items;
        sound(kSoundPage);
    } else if (b & kTriangle) {
        g.mode = Mode::name;
        g.name.clear();
        g.key = 0;
        sound(kSoundConfirm);
    } else if (b & (kUp | kDown)) {
        move(b);
    } else if (items()) {
        item_input(b);
    } else {
        equipment_input(b);
    }
}

void Screen::draw_list() {
    const std::size_t count = items() ? kItemSets : kSetsPerPage;
    std::size_t &top = g.top[tab()];
    keep_shown(top, at(), kRows, count);
    list_window(kListX, kTopY, kListW, kPanelH, kRowsY, items() ? "Pouches" : "Equipment", static_cast<int>(at() - top),
                static_cast<std::uint32_t>(g.page), items() ? 1 : static_cast<std::uint32_t>(kEquipmentPages));
    for (std::size_t n = 0; n < kRows && top + n < count; ++n) {
        const std::size_t i = top + n;
        const bool empty = items() ? g.sets.item_sets[i].empty()
                           : g.page == g.sets.page ? registration_empty(read_registration(sys_, i)) : !g.sets.stored[g.page][i].has_value();
        std::string name = items() ? item_set_name(i) : g.sets.set_names[g.page][i];
        if (name.empty()) name = empty ? "-----" : "Set " + std::to_string(g.page * kSetsPerPage + i + 1);
        const std::size_t number = items() ? i + 1 : g.page * kSetsPerPage + i + 1;
        const int y = kRowsY + static_cast<int>(n) * kRowH, digits = items() ? 2 : 3;
        print_right(std::to_string(number), kListX + 10 + digits * kAdvance, y, kGrey);
        print(cut_text(printable(name), (kListW - 26) / kAdvance - digits - 1), kListX + 10 + (digits + 1) * kAdvance, y, empty ? kGrey : kWhite);
    }
    scroll_bar(kListX + kListW - 7, kRowsY - 2, static_cast<int>(kRows), top, count);
}

void Screen::draw_items() {
    const ItemSet &set = g.sets.item_sets[at()];
    if (set.empty()) {
        print("Nothing saved here yet.", kIn, kRowsY, kGrey);
        print(std::string(kConfirmIcon) + " keeps what your pouch holds now.", kIn, kRowsY + kRowH, kGrey);
        return;
    }
    print_right(std::to_string(used_slots(set.items)) + "/" + std::to_string(kPouchSlots), kInRight, kTitleY, kWhite);
    const Pouch pouch = read_pouch(sys_);
    const std::vector<ItemStack> box = read_box(sys_);
    for (std::size_t k = 0; k < kPouchSlots; ++k) { // where they go in the pouch, down then across
        const ItemStack &s = set.items[k];
        if (s.item == 0) continue;
        const int x = kIn + static_cast<int>(k / kRows) * kColumnW, y = kRowsY + static_cast<int>(k % kRows) * kRowH;
        item_icon(s.item, x, y - 1);
        const std::string count = s.count == kEndlessStack ? "" : std::to_string(s.count);
        const bool enough = item_available(s.item, pouch, box, stack_size) >= s.count;
        const int count_x = x + kColumnW - 8 - static_cast<int>(count.size()) * kSmallAdvance;
        print(cut_text(item_name(s.item), (count_x - x - kIcon - 4) / kSmallAdvance), x + kIcon + 2, y + 1, enough ? kWhite : kRed, kSmallGlyph);
        print(count, count_x, y + 1, enough ? kYellow : kRed, kSmallGlyph);
    }
}

void Screen::draw_equipment() {
    const std::vector<EquipmentEntry> box = read_equipment_box(sys_);
    const SetRegistration set = page_set(sys_, g.page, at(), box);
    if (registration_empty(set)) {
        print("Nothing registered here yet.", kIn, kRowsY, kGrey);
        print("Change Equipment > Reg Curr Equip", kIn, kRowsY + kRowH, kGrey);
    } else {
        int y = kRowsY;
        for (const std::size_t part : kPartsShown) {
            const std::uint16_t index = registration_index(set, part);
            if (index < box.size() && box[index][0] != 0) {
                const EquipmentEntry &piece = box[index];
                piece_icon(piece[1], static_cast<std::uint16_t>(piece[2] | (piece[3] << 8)), kIn, y - 1, kIcon, false);
                print(": " + cut_text(piece_name(piece), (kInRight - kIn - kIcon) / kAdvance - 3), kIn + kIcon + 2, y, kWhite);
                print(cut_text(piece_decorations(piece), (kInRight - kIn - kIcon) / kSmallAdvance - 4), kIn + kIcon + 2 + 2 * kAdvance, y + 14, kGrey, kSmallGlyph);
            } else {
                print(": Nothing equipped", kIn + kIcon + 2, y, kGrey);
            }
            y += 28;
        }
    }
    if (g.note.empty())
        print(g.page == g.sets.page ? "The game shows this page" : "The game shows another page", kIn, kNoteY, kGrey, kSmallGlyph);
}

void Screen::draw_question() {
    const bool replace = g.mode == Mode::replace;
    print(replace ? "Replace this set with your pouch?" : "Delete this set?", kIn, kRowsY + 2 * kRowH, kWhite);
    print(std::string(kConfirmIcon) + " Yes    " + kBackIcon + " No", kIn, kRowsY + 4 * kRowH, kWhite);
}

void Screen::draw_name() {
    print("Name", kIn, kRowsY + 8, kYellow);
    print(g.name + (g.name.size() < kNameMax ? "_" : ""), kIn + 6 * kAdvance, kRowsY + 8, kWhite);
    for (std::size_t k = 0; k < kKeys.size(); ++k) {
        const int x = kIn + 4 + static_cast<int>(k % kKeyColumns) * kKeyStep, y = kKeysY + static_cast<int>(k / kKeyColumns) * kKeyStep;
        if (k == g.key) fill(x - 5, y - 2, 17, 18, 0x1F8A3C);
        print(kKeys[k] == ' ' ? "_" : std::string(1, kKeys[k]), x, y, kWhite);
    }
}

void Screen::draw_help() {
    const std::string confirm = kConfirmIcon, back = std::string("  ") + kBackIcon + " ";
    std::string s;
    if (g.mode == Mode::name) {
        s = "~B09 Move  " + confirm + " Write  ~B03 Erase  START Done" + back + "Cancel";
    } else if (g.mode == Mode::list && items()) {
        const bool empty = g.sets.item_sets[at()].empty();
        s = "~B04~B05 Equipment  " + confirm + (empty ? " Save pouch" : " Load  ~B03 Save pouch") + "  ~B02 Name" + (empty ? "" : "  SELECT Delete") + back + "Back";
    } else if (g.mode == Mode::list) {
        s = "~B04~B05 Items  ~B09 Page" + (g.page == g.sets.page ? "" : "  " + confirm + " Use this page") + "  ~B02 Name" + back + "Back";
    }
    print(s, kListX, kHelpY, kWhite, kSmallGlyph);
}

void Screen::draw() {
    if (!begin_drawing()) return;
    title(items() ? "Item Sets" : "Equipment Sets");
    draw_list();
    frame(kPanelX, kTopY, kPanelW, kPanelH);
    print(cut_text(heading(), (kInRight - kIn) / kAdvance - 6), kIn, kTitleY, kYellow);
    if (g.mode == Mode::name) draw_name();
    else if (g.mode != Mode::list) draw_question();
    else if (items()) draw_items();
    else draw_equipment();
    if (g.mode == Mode::list && !g.note.empty()) print(g.note, kIn, kNoteY, kGreen, kSmallGlyph);
    draw_help();
    end_drawing();
}

// --- Hooks ---

// The box has read the buttons (v0), before anything uses them: with the sets shown they are the screen's, and the menu
// under it sees none.
void on_box_buttons(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        const std::uint64_t now = rt.now_us();
        const bool kept_open = g.box_seen_us != 0 && now - g.box_seen_us < static_cast<std::uint64_t>(kBoxSeenUs);
        g.box_seen_us = now;
        if (!g.open) return;
        const std::uint32_t sys = game_sys();
        if (!g.on || !kept_open || sys == 0) { // the box was closed under the screen (the hall was left)
            g.open = false;
            return;
        }
        Screen(rt, ctx, sys).input(ctx.gpr[2] & 0xFFFF);
        ctx.gpr[2] = 0;
    }
}

// The box's top menu has moved its cursor (s0 the buttons pressed this frame): SELECT opens the sets.
void on_box_menu_buttons(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        if (!g.on || g.open || (ctx.gpr[16] & GameUi::kSelect) == 0 || !ensure_loaded()) return;
        const std::uint32_t sys = game_sys();
        Context call = ctx;
        call.gpr[4] = sys;
        rt.call(call, *region::mh_item_box_size);
        g.box_slots = static_cast<std::int16_t>(call.gpr[2]);
        g.open = true;
        g.mode = Mode::list;
        g.page = g.sets.page;
        Screen(rt, ctx, sys).sound(kSoundConfirm);
    }
}

// The box is about to draw (a0): the sets take its place, and it draws as a box that shows nothing.
void on_box_draw(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        const std::uint32_t sys = game_sys();
        if (!g.open || sys == 0) return;
        Screen(rt, ctx, sys).draw();
        ctx.gpr[4] = g.block + kBlockIdle;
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
        if (font == 0 || cockpit == 0) return;
        Context call = ctx;
        call.gpr[4] = font;
        call.gpr[5] = static_cast<std::uint32_t>(x + 0x20);
        call.gpr[6] = static_cast<std::uint32_t>(y + 1);
        call.gpr[7] = *region::mh_box_guide_format;
        call.gpr[8] = g.block + kBlockLabel;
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

void attach_loadouts(Runtime &rt, std::filesystem::path folder, MenuTextLoader text, bool on) {
    g.on = on;
    if constexpr (kMapped) {
        g.rt = &rt;
        g.folder = std::move(folder);
        g.load_text = std::move(text);
        // The guide line's text, in the language of the game's menus as far as the PSP's language says.
        static constexpr std::array<const char *, 6> kLabels = {"Item Sets", "Item Sets", "Sets d'objets", "Sets de objetos",
                                                                "Item-Sets", "Set di oggetti"};
        const int language = rt.options().system_language;
        const char *label = kLabels[static_cast<std::size_t>(language >= 0 && language < 6 ? language : 1)];
        const auto block = rt.allocate_kernel_block("loadouts", kBlockBytes);
        if (!block) {
            std::fprintf(stderr, "[loadouts] no memory for them: off\n");
            return;
        }
        g.block = *block;
        auto &m = rt.memory();
        for (std::uint32_t i = 0; i < kBlockBytes; ++i) m.store8(g.block + i, 0);
        for (std::uint32_t i = 0; label[i] != 0 && i < 31; ++i) m.store8(g.block + kBlockLabel + i, static_cast<std::uint8_t>(label[i]));
        m.store8(g.block + kBlockIdle + kBoxShown, 1);
        m.store8(g.block + kBlockIdle + kBoxSubmenu, 0xFF); // neither the top menu nor a submenu
        GameUi::set_up(rt, g.block + kBlockUi);
        rt.register_hook("mh_box_buttons", &on_box_buttons);
        rt.register_hook("mh_box_draw", &on_box_draw);
        rt.register_hook("mh_box_menu_buttons", &on_box_menu_buttons);
        rt.register_hook("mh_box_guide_frame", &on_box_guide_frame);
        rt.register_hook("mh_box_guide_lines", &on_box_guide_lines);
        rt.register_hook("mh_box_menu_drawn", &on_box_menu_drawn);
        if (on) std::fprintf(stderr, "[loadouts] item sets and equipment set pages on (SELECT in an item box's menu)\n");
    } else {
        (void)rt;
        (void)folder;
        (void)text;
    }
}

} // namespace mhf::mhfu
