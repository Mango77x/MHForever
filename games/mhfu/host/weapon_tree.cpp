#include "weapon_tree.hpp"

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]
#include "weapon_tree_logic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

// Ported from Whetstone's weapon tree: see weapon_tree.hpp. There it is code that runs in the game; here it runs in the
// host and calls the game's routines.

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
using psp::Context;
using psp::Runtime;

constexpr bool kMapped =
    region::mh_game_sys && region::mh_cockpit && region::mh_font_ptr && region::mh_wiki_recipes_blade &&
    region::mh_wiki_recipes_gun && region::mh_wiki_weapon_upgrades && region::mh_wiki_blade_weapons &&
    region::mh_wiki_gun_weapons && region::mh_wiki_weapon_model_classes && region::mh_wiki_attack_multipliers &&
    region::mh_weapon_tree_smithy_task && region::mh_weapon_tree_list && region::mh_weapon_tree_viewer &&
    region::mh_weapon_tree_choose && region::mh_weapon_tree_target && region::mh_weapon_tree_sound &&
    region::mh_weapon_tree_buttons && region::mh_weapon_tree_class && region::mh_weapon_tree_found &&
    region::mh_weapon_tree_rank_open && region::mh_weapon_tree_blade_name && region::mh_weapon_tree_gun_name &&
    region::mh_weapon_tree_item_name && region::mh_weapon_tree_fill && region::mh_weapon_tree_print &&
    region::mh_weapon_tree_box && region::mh_weapon_tree_item_icon && region::mh_weapon_tree_weapon_icon &&
    region::mh_weapon_tree_title_bar && region::mh_weapon_tree_frame && region::mh_weapon_tree_zenny &&
    region::mh_weapon_tree_pages && region::mh_weapon_tree_gauge && region::mh_weapon_tree_slots &&
    region::mh_weapon_tree_rarity_colour && region::mh_weapon_tree_card && region::mh_weapon_tree_card_pages &&
    region::mh_weapon_tree_material && region::mh_weapon_tree_keep && region::mh_weapon_tree_hold &&
    region::mh_weapon_tree_read && region::mh_weapon_tree_scale && region::mh_weapon_tree_restore &&
    region::mh_weapon_tree_keen && region::mh_weapon_tree_special && region::mh_weapon_tree_duals && region::mh_confirm_button;

// GameSys (the save from +0x4A0).
constexpr std::uint32_t kSysName = 0x4A0, kSysEquipment = 0x548, kSysItemBox = 0x3428, kSysPouch = 0x43C8,
                        kSysEquippedWeapon = 0x44C0, kSysZenny = 0x696F0;
constexpr std::uint32_t kBoxSlots = 1000, kEquipmentBytes = 12, kPouchSlots = 24, kItems = 1280;
constexpr std::uint32_t kKindBlade = 5, kKindGun = 6;

// The executable's tables.
constexpr std::uint32_t kBlades = 1150, kGuns = 354, kModels = 553, kDuals = 15, kDualBytes = 10;
constexpr std::uint32_t kBladeCreates = 511, kGunCreates = 305;
constexpr std::uint32_t kBladeBytes = 24, kGunBytes = 28, kUpgradeBytes = 28, kCreateBytes = 26;
constexpr std::uint32_t kClassCount = 11;

// The smithy's object, the town's +0x40.
constexpr std::uint32_t kTownSmithy = 0x40;
constexpr std::uint32_t kList = 0x10, kSlide = 0x18, kSlot = 0x1C, kTask = 0x20, kStep = 0x21, kPage = 0x22, kScreen = 0x23,
                        kMenu1 = 0x24, kMenu2 = 0x25, kClassRow = 0x26, kNo = 0x28, kHidden = 0x29, kViewer = 0x2B,
                        kListPage = 0x32, kListRow = 0x3C, kCursor = 0x40, kCount = 0x48, kFlags = 0x4C, kQuiet = 0x50;
constexpr std::uint32_t kMenuFrom = 0x08, kMenuEnd = 0x52; // its menus' fields
constexpr std::uint8_t kTaskRunning = 2, kTaskIdle = 5, kScreenDecorations = 3, kHiddenAll = 4;
constexpr std::uint8_t kStepMenu2 = 2, kStepList = 6, kStepTargets = 7, kStepAsk = 8;
constexpr std::uint32_t kFlagBox = 4, kFlagAsking = 8, kFlagSkills = 16;
constexpr std::uint32_t kListRowBytes = 16, kListRows = 8;

// The cockpit (the HUD and the menus' drawing) and the text printer.
constexpr std::uint32_t kHudHunter = 0x530, kHudLayer = 0x534;
constexpr std::uint32_t kPrinterGlyphW = 0x12C, kPrinterGlyphH = 0x12D, kPrinterColour = 0x12E, kPrinterLayer = 0x12F;
constexpr std::uint8_t kTreeLayer = 13, kTreeTextLayer = 4; // over the smithy, under the game's cards

constexpr std::uint32_t kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80, kL = 0x100, kR = 0x200, kTriangle = 0x1000,
                        kCircle = 0x2000, kCross = 0x4000, kSquare = 0x8000;
// Cross confirms and Circle goes back in the West, the other way round in Japan.
constexpr bool kCrossConfirms = region::mh_confirm_button.value_or(kCross) == kCross;
constexpr std::uint32_t kConfirm = kCrossConfirms ? kCross : kCircle, kBack = kCrossConfirms ? kCircle : kCross;
constexpr std::uint32_t kSoundConfirm = 0, kSoundCursor = 1, kSoundBack = 3, kSoundRefuse = 7;

// A block of guest memory for what the game's routines read through pointers.
constexpr std::uint32_t kBlockBytes = 0x200;
constexpr std::uint32_t kBlockIdle = 0x00;   // a smithy that does nothing and draws nothing
constexpr std::uint32_t kBlockList = 0x80;   // the list window
constexpr std::uint32_t kBlockFormat = 0xC0; // "%s"
constexpr std::uint32_t kBlockPiece = 0xD0;  // a weapon as a box slot has it
constexpr std::uint32_t kBlockValues = 0xE0; // three s16
constexpr std::uint32_t kBlockLine = 0x100;
constexpr std::size_t kLineBytes = 128;

struct State {
    std::atomic<bool> on{false};
    std::filesystem::path folder;
    std::function<bool()> true_values;
    std::uint32_t block = 0;
    WeaponTree tree;
    std::string hunter; // the file's name: the hunter's name, as hex
    std::array<std::set<std::uint16_t>, 2> saved_seen;
    bool open = false;
    bool making = false, upgrading = false; // the smithy's own steps are making the weapon
    bool info = false;                      // the game's info window is shown, in place of the card
    std::uint32_t page = 0;                 // its page
    std::size_t klass = 0, top = 0;
    const char *note = nullptr; // why X did nothing, until a button is pressed
    std::array<std::uint8_t, kMenuEnd - kMenuFrom> menu{};
};
State g;

// The text colours of the game.
constexpr std::uint8_t kWhite = 0, kElementGreen = 3, kYellow = 5, kGrey = 10, kRed = 19, kGreen = 20;

// The layout (480 x 272) is the Create screen's, with a wider list for the tree.
constexpr int kTitleX = 220, kTitleW = 140, kTitleH = 24;
constexpr int kListRight = 472, kListY = 24, kListH = 232, kPagesX = 410, kRowsY = 48, kRowH = 16, kRows = 12;
constexpr int kIndent = 10, kIcon = 16, kNameGap = 18, kNameRight = kListRight - 12;
constexpr int kInfoX = 8, kInfoW = 208, kInfoIn = kInfoX + 8, kInfoRight = kInfoX + kInfoW - 8;
constexpr int kCostY = kListY + kListH - 26, kHelpY = 258;
constexpr int kMoreW = 240, kCardH = 126, kTakesH = 104, kTakesY = kListY + kListH - kTakesH;
constexpr std::uint32_t kCardSize = 2; // 240 x 126
constexpr int kAdvance = 7;            // a column of the 14-point font
constexpr std::uint8_t kGlyph = 14, kSmallGlyph = 12;
constexpr std::uint32_t kLineColour = 0x8A7C60, kThumbColour = 0xE8E0D0, kTrackColour = 0x302C26;
constexpr std::uint32_t kEnoughColour = 0x3CC83C, kShortColour = 0xD23C3C;

constexpr std::uint32_t kElements = 8;
constexpr std::array<const char *, kElements> kElementNames = {"Fire", "Water", "Thunder", "Dragon", "Ice", "Poison", "Paralysis", "Sleep"};
constexpr std::array<std::uint16_t, kElements> kElementFlags = {0x10, 0x20, 0x40, 0x100, 0x80, 0x2, 0x4, 0x1};
constexpr std::uint32_t kSpecialAffinity = 8;

// One frame of the smithy, from one of the hooks: the game's memory and its routines.
class Screen {
public:
    Screen(Runtime &rt, const Context &ctx, std::uint32_t object) : rt_(rt), m_(rt.memory()), ctx_(ctx), object_(object) {}

    bool ready();
    void open_tree();
    void input(std::uint32_t pressed);
    void draw();
    void made();
    std::uint32_t buttons() { return call(*region::mh_weapon_tree_buttons, {sys_}) & 0xFFFF; }
    void sound(std::uint32_t id) { call(*region::mh_weapon_tree_sound, {object_ - kTownSmithy, id}); }
    [[nodiscard]] bool running() { return m_.load8(object_ + kTask) == kTaskRunning; }
    // Weaponcraft's menu, where the tree is.
    [[nodiscard]] bool at_weaponcraft() {
        return running() && m_.load8(object_ + kScreen) != kScreenDecorations && m_.load8(object_ + kStep) == kStepMenu2 &&
               m_.load8(object_ + kMenu1) == 0;
    }
    [[nodiscard]] bool on_create() { return m_.load8(object_ + kMenu2) == 0; }
    // The smithy's steps, making a weapon, have gone back to a list (an upgrade's: to the box or the menu).
    [[nodiscard]] bool back_at_list() {
        const std::uint8_t step = m_.load8(object_ + kStep);
        return running() && (step == kStepList || step == (g.upgrading ? kStepMenu2 : kStepTargets));
    }
    void run_smithy() { call(*region::mh_weapon_tree_smithy_task, {object_}); }

private:
    // The game's calls take eight arguments in registers and a ninth on the stack.
    std::uint32_t call(std::uint32_t address, std::initializer_list<std::uint32_t> args) {
        Context c = ctx_;
        std::uint32_t k = 0;
        for (const std::uint32_t a : args) {
            if (k < 8) {
                c.gpr[4 + k] = a;
            } else {
                c.gpr[29] -= 16;
                m_.store32(c.gpr[29], a);
            }
            ++k;
        }
        for (; k < 8; ++k) c.gpr[4 + k] = 0;
        rt_.call(c, address);
        return c.gpr[2];
    }
    static std::uint32_t u(int v) { return static_cast<std::uint32_t>(v); }

    std::string text(std::uint32_t address);
    std::array<TreeTable, 2> read_tables();
    TreeHunter read_hunter();
    void refresh();
    void load_seen();
    void save_seen();

    [[nodiscard]] std::uint32_t kind() const { return g.tree.gunner() ? kKindGun : kKindBlade; }
    std::uint32_t piece(std::uint16_t id);
    std::uint32_t info_pages(std::uint16_t id);
    int slot_of(std::uint16_t id);
    void copy_menu(bool put_back);
    bool point_at(std::uint16_t id, int entry);
    bool ask(int way);

    void fill(int x, int y, int w, int h, std::uint32_t rgb);
    void print(const std::string &s, int x, int y, std::uint8_t colour, std::uint8_t size = kGlyph);
    void print_right(const std::string &s, int right, int y, std::uint8_t colour) {
        print(s, right - static_cast<int>(s.size()) * kAdvance, y, colour);
    }
    void panel(std::uint32_t what, int x, int y, int w, int h) { call(what, {hud_, u(x), u(y), u(w), u(h), 0xFF}); }
    void weapon_icon(std::uint16_t id, int x, int y, int size, bool dim) {
        call(*region::mh_weapon_tree_weapon_icon, {hud_, kind(), id, u(x), u(y), u(size), u(size), 0xFF, dim ? 1u : 0u});
    }
    void draw_top();
    void draw_list();
    void draw_connectors(std::size_t row, int y);
    void draw_materials(const TreeMaterials &materials);
    void draw_cost(std::uint16_t id, int way, int y);
    void draw_head(std::uint16_t id, int right);
    void draw_attributes(std::uint16_t id, std::uint32_t hunter);
    void draw_attribute(std::uint32_t code, int value);
    void draw_info();
    void draw_more();
    void draw_help();

    Runtime &rt_;
    psprecomp::GuestMemory &m_;
    const Context &ctx_;
    std::uint32_t object_ = 0, sys_ = 0, hud_ = 0, printer_ = 0;
    int list_x_ = 0, card_y_ = 0;
};

bool Screen::ready() {
    if (g.block == 0 || !m_.contains(object_, kMenuEnd)) return false;
    sys_ = m_.load32(*region::mh_game_sys);
    return m_.contains(sys_, kSysZenny + 4);
}

std::string Screen::text(std::uint32_t address) {
    std::string s;
    while (address != 0 && s.size() < 96 && m_.contains(address, 1)) {
        const std::uint8_t c = m_.load8(address++);
        if (c == 0) break;
        s.push_back(static_cast<char>(c));
    }
    return s == "dummy" ? std::string() : s;
}

// The weapons, from the executable's tables and the game's text in its language.
std::array<TreeTable, 2> Screen::read_tables() {
    std::array<TreeTable, 2> tables;
    const auto materials = [&](std::uint32_t at) {
        TreeMaterials out{};
        for (std::uint32_t k = 0; k < out.size(); ++k) out[k] = {m_.load16(at + k * 4), m_.load16(at + k * 4 + 2)};
        return out;
    };
    for (std::uint32_t t = 0; t < 2; ++t) {
        const bool gun = t == 1;
        const std::uint32_t count = gun ? kGuns : kBlades, bytes = gun ? kGunBytes : kBladeBytes;
        const std::uint32_t records = gun ? *region::mh_wiki_gun_weapons : *region::mh_wiki_blade_weapons;
        const std::uint32_t upgrades = *region::mh_wiki_weapon_upgrades + (gun ? kBlades * kUpgradeBytes : 0);
        const std::uint32_t name = gun ? *region::mh_weapon_tree_gun_name : *region::mh_weapon_tree_blade_name;
        tables[t].weapons.resize(count);
        for (std::uint32_t id = 1; id < count; ++id) {
            TreeWeapon &w = tables[t].weapons[id];
            const std::uint32_t record = records + id * bytes, upgrade = upgrades + id * kUpgradeBytes;
            const std::uint16_t model = m_.load16(record);
            if (model < kModels) w.type = m_.load8(*region::mh_wiki_weapon_model_classes + model);
            if (w.type >= kClassCount) w.type = kNoWeaponClass;
            w.rarity = static_cast<std::uint8_t>(m_.load8(record + 2) + 1);
            w.cost = (m_.load32(record + 4) + 1) >> 1;
            w.attack = m_.load16(record + (gun ? 8 : 10));
            w.name = text(call(name, {sys_, id}));
            w.improve = materials(upgrade);
            for (std::uint32_t k = 0; k < w.into.size(); ++k) {
                const std::uint16_t into = m_.load16(upgrade + 16 + k * 2);
                w.into[k] = into < count ? into : std::uint16_t{0};
            }
        }
        const std::uint32_t creates = gun ? *region::mh_wiki_recipes_gun : *region::mh_wiki_recipes_blade;
        tables[t].creates.resize(gun ? kGunCreates : kBladeCreates);
        for (std::uint32_t k = 0; k < tables[t].creates.size(); ++k) {
            TreeCreate &c = tables[t].creates[k];
            const std::uint32_t at = creates + 2 + k * kCreateBytes; // u8 kind, u8 listing, u16 id, the materials, their keys
            c.listing = m_.load8(at + 1);
            c.id = m_.load16(at + 2);
            c.materials = materials(at + 4);
            for (std::uint32_t i = 0; i < c.key.size(); ++i) c.key[i] = m_.load8(at + 20 + i);
            if (c.id < count) continue;
            c.shard_class = static_cast<std::uint8_t>(call(*region::mh_weapon_tree_class, {0, gun ? kKindGun : kKindBlade, c.id}));
            c.shard_name = text(call(*region::mh_weapon_tree_item_name, {sys_, c.materials[0].item})); // the shard itself
        }
    }
    return tables;
}

TreeHunter Screen::read_hunter() {
    TreeHunter h;
    h.zenny = m_.load32(sys_ + kSysZenny);
    h.items.assign(kItems, 0);
    const auto count = [&](std::uint32_t at, std::uint32_t slots) {
        for (std::uint32_t k = 0; k < slots; ++k, at += 4) {
            const std::uint16_t item = m_.load16(at);
            const auto amount = static_cast<std::int16_t>(m_.load16(at + 2));
            if (item != 0 && item < kItems && amount > 0) h.items[item] += static_cast<std::uint32_t>(amount);
        }
    };
    count(sys_ + kSysItemBox, kBoxSlots);
    count(sys_ + kSysPouch, kPouchSlots);
    for (std::uint32_t k = 0; k < kBoxSlots; ++k) {
        const std::uint32_t at = sys_ + kSysEquipment + k * kEquipmentBytes;
        const std::uint8_t piece_kind = m_.load8(at + 1);
        if (m_.load8(at) != 0 && (piece_kind == kKindBlade || piece_kind == kKindGun)) h.weapons[piece_kind - kKindBlade].insert(m_.load16(at + 2));
    }
    // Each item is asked once: the create tables name the same ones again and again.
    h.found = [this, known = std::vector<std::int8_t>(kItems, -1)](std::uint16_t item) mutable {
        if (item >= kItems) return false;
        if (known[item] < 0) known[item] = (call(*region::mh_weapon_tree_found, {0, item}) & 0xFF) == 1 ? 1 : 0;
        return known[item] == 1;
    };
    h.g_rank = (call(*region::mh_weapon_tree_rank_open, {sys_, 14}) & 0xFF) != 0;
    return h;
}

// What the hunter has changed, and with it what the smithy lists. `found` calls the game, so it is only kept while this
// screen lives: the tree asks it again when it is rebuilt, always after a refresh.
void Screen::refresh() {
    g.tree.set_hunter(read_hunter());
    save_seen();
}

void Screen::load_seen() {
    static constexpr char digits[] = "0123456789abcdef";
    std::string key;
    for (std::uint32_t i = 0; i < 16; ++i) {
        const std::uint8_t b = m_.load8(sys_ + kSysName + i);
        key.push_back(digits[b >> 4]);
        key.push_back(digits[b & 15]);
    }
    if (key == g.hunter) return;
    g.hunter = key;
    std::ifstream in(g.folder / ("hunter-" + key + ".txt"));
    g.saved_seen = parse_seen(std::string(std::istreambuf_iterator<char>(in), {}));
    g.tree.set_seen(g.saved_seen);
}

void Screen::save_seen() {
    if (g.tree.seen() == g.saved_seen) return;
    g.saved_seen = g.tree.seen();
    std::error_code ec;
    std::filesystem::create_directories(g.folder, ec);
    std::ofstream out(g.folder / ("hunter-" + g.hunter + ".txt"), std::ios::trunc);
    out << format_seen(g.saved_seen);
    if (!out) std::fprintf(stderr, "[weapon-tree] the weapons seen could not be written in %s\n", g.folder.string().c_str());
}

void Screen::open_tree() {
    g.open = true;
    g.info = false;
    g.note = nullptr;
    g.top = 0;
    g.tree.set_tables(read_tables());
    load_seen();
    refresh();
    g.tree.show_class(g.klass);
}

// --- Making a weapon ---

// A weapon as a box slot has it, with nothing in its slots.
std::uint32_t Screen::piece(std::uint16_t id) {
    const std::uint32_t at = g.block + kBlockPiece;
    for (std::uint32_t i = 0; i < kEquipmentBytes; i += 4) m_.store32(at + i, 0);
    m_.store8(at, 1);
    m_.store8(at + 1, static_cast<std::uint8_t>(kind()));
    m_.store16(at + 2, id);
    return at;
}

std::uint32_t Screen::info_pages(std::uint16_t id) {
    if (g.tree.is_shard(id)) return 1;
    return std::max(1u, call(*region::mh_weapon_tree_card_pages, {hud_, piece(id)}) & 0xFF);
}

// The box slot a weapon is in, or -1: one without decorations first, the equipped one last.
int Screen::slot_of(std::uint16_t id) {
    int found = -1, best = 0;
    const std::uint16_t equipped = m_.load16(sys_ + kSysEquippedWeapon);
    for (std::uint32_t k = 0; k < kBoxSlots; ++k) {
        const std::uint32_t at = sys_ + kSysEquipment + k * kEquipmentBytes;
        if (m_.load8(at) == 0 || m_.load8(at + 1) != kind() || m_.load16(at + 2) != id) continue;
        const bool decorated = m_.load16(at + 6) != 0 || m_.load16(at + 8) != 0 || m_.load16(at + 10) != 0;
        const int worth = k == equipped ? 1 : decorated ? 2 : 3;
        if (worth <= best) continue;
        best = worth;
        found = static_cast<int>(k);
    }
    return found;
}

// Keeps the menus' fields, or puts them back: all but the task's state and the weapon viewer's.
void Screen::copy_menu(bool put_back) {
    for (std::uint32_t k = kMenuFrom; k < kMenuEnd; ++k) {
        if (k == kTask || k == kViewer || k == kViewer + 1) continue;
        if (put_back) m_.store8(object_ + k, g.menu[k - kMenuFrom]);
        else g.menu[k - kMenuFrom] = m_.load8(object_ + k);
    }
}

// Puts the smithy's list on a weapon (of a create entry, if that is 0 or more); false if it cannot be picked.
bool Screen::point_at(std::uint16_t id, int entry) {
    if (entry >= 0 && g.tree.gunner()) entry += static_cast<int>(kBladeCreates); // the game counts them in one table
    const std::uint32_t rows = m_.load32(object_ + kList);
    const auto count = std::min(m_.load32(object_ + kCount), kBoxSlots);
    if (!m_.contains(rows, std::max(1u, count * kListRowBytes))) return false;
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t at = rows + k * kListRowBytes;
        if (m_.load16(at + 10) != kind() || m_.load16(at + 12) != id) continue;
        if (entry >= 0 && m_.load16(at + 14) != entry) continue;
        if (m_.load16(at + 8) != 0) return false; // greyed
        m_.store32(object_ + kCursor, k);
        m_.store16(object_ + kListRow, static_cast<std::uint16_t>(k % kListRows));
        m_.store16(object_ + kListPage, static_cast<std::uint16_t>(k / kListRows));
        return true;
    }
    return false;
}

// Has the smithy ask whether to make the weapon: its own steps run from its "make this?" on, set up as if the weapon had
// been picked in its lists. False, with nothing changed, when it would not make it.
bool Screen::ask(int way) {
    static constexpr std::array<std::uint8_t, kClassCount> kClassRows = {0, 4, 2, 3, 1, 4, 1, 0, 2, 3, 4}; // of Create's class list
    const std::uint16_t id = g.tree.current()->id;
    const bool improve = way == WeaponTree::kImprove, upgrade = way == WeaponTree::kUpgrade;
    const int slot = improve ? slot_of(g.tree.parent()) : upgrade ? slot_of(id) : 0;
    if (slot < 0) return false;
    copy_menu(false);
    const auto flag = [&](std::uint32_t off, std::uint32_t on) { m_.store32(object_ + kFlags, (m_.load32(object_ + kFlags) & ~off) | on); };
    const std::uint8_t type = g.tree.is_shard(id) ? g.tree.shown_type() : g.tree.weapon(id).type;
    m_.store8(object_ + kMenu2, improve || upgrade ? std::uint8_t{1} : std::uint8_t{0});
    m_.store8(object_ + kClassRow, kClassRows[type]);
    m_.store8(object_ + kPage, 0);
    m_.store8(object_ + kNo, 0);
    m_.store8(object_ + kQuiet, 1);
    m_.store32(object_ + kSlot, static_cast<std::uint32_t>(slot));
    m_.store32(object_ + kCursor, 0);
    m_.store16(object_ + kListPage, 0);
    flag(kFlagSkills, 0);
    call(*region::mh_weapon_tree_list, {object_});
    call(*region::mh_weapon_tree_viewer, {object_});
    m_.store32(object_ + kSlide, 6);
    if (improve || upgrade) {
        // The list is the box, its cursor on the slot; then what its weapon improves into.
        call(*region::mh_weapon_tree_choose, {object_});
        flag(kFlagBox, 0);
        call(*region::mh_weapon_tree_viewer, {object_});
    }
    if (upgrade) {
        m_.store8(object_ + kStep, kStepTargets);
        g.making = g.upgrading = true;
        return true;
    }
    if (!point_at(id, way)) {
        copy_menu(true);
        return false;
    }
    call(improve ? *region::mh_weapon_tree_target : *region::mh_weapon_tree_choose, {object_});
    flag(0, kFlagAsking);
    m_.store8(object_ + kNo, 0);
    m_.store8(object_ + kStep, kStepAsk);
    g.making = true;
    return true;
}

// The smithy is done with it (made, or No): back to the tree.
void Screen::made() {
    g.making = g.upgrading = false;
    copy_menu(true);
    refresh();
    g.tree.rebuild();
}

void Screen::input(std::uint32_t b) {
    WeaponTree &tree = g.tree;
    if (b != 0) g.note = nullptr;
    if (b & (kBack | (g.info ? kSquare : 0))) {
        sound(kSoundBack);
        if (g.info) g.info = false;
        else g.open = false;
        return;
    }
    if (b & (kL | kR)) {
        refresh();
        g.klass = (g.klass + ((b & kR) ? 1 : kTreeClasses - 1)) % kTreeClasses;
        g.top = 0;
        tree.show_class(g.klass);
        sound(kSoundCursor);
        return;
    }
    const TreeRow *row = tree.current();
    if (row == nullptr) return;
    if (b & kConfirm) {
        const int way = tree.way();
        if (tree.can_make(way) && ask(way)) {
            sound(kSoundConfirm);
            return;
        }
        // With all it takes, the game only refuses what it does not make yet, or for want of a free slot.
        if (tree.held_back(way)) g.note = "Not available yet";
        else if (tree.can_make(way) && way >= 0) g.note = "Your box is full";
        sound(kSoundRefuse);
    } else if (b & kSquare) {
        g.info = true;
        g.page = 0;
        sound(kSoundConfirm);
    } else if (b & kTriangle) {
        if (tree.other_way() == tree.way()) return;
        tree.next_way();
        sound(kSoundCursor);
    } else if (g.info && (b & (kLeft | kRight))) {
        hud_ = m_.load32(*region::mh_cockpit);
        const std::uint32_t pages = info_pages(row->id);
        if (pages < 2) return;
        g.page = (g.page + ((b & kRight) ? 1 : pages - 1)) % pages;
        sound(kSoundCursor);
    } else if (b & (kUp | kDown | kLeft | kRight)) {
        if (b & kUp) tree.move(-1);
        else if (b & kDown) tree.move(1);
        else if (b & kLeft) tree.fold();
        else tree.unfold();
        sound(kSoundCursor);
    }
}

// --- Drawing ---

void Screen::fill(int x, int y, int w, int h, std::uint32_t rgb) {
    if (w > 0 && h > 0) call(*region::mh_weapon_tree_fill, {hud_, u(x), u(y), u(w), u(h), rgb >> 16, (rgb >> 8) & 0xFF, rgb & 0xFF, 0xFF});
}

// The print reads the game's codes: ~C05 a colour, ~B02 a button's icon.
void Screen::print(const std::string &s, int x, int y, std::uint8_t colour, std::uint8_t size) {
    std::string line = s.substr(0, kLineBytes - 6);
    if (line.find("~C") != std::string::npos) line += "~C00";
    for (std::uint32_t i = 0; i <= line.size(); ++i) m_.store8(g.block + kBlockLine + i, i < line.size() ? static_cast<std::uint8_t>(line[i]) : std::uint8_t{0});
    m_.store8(printer_ + kPrinterGlyphW, size);
    m_.store8(printer_ + kPrinterGlyphH, size);
    m_.store8(printer_ + kPrinterColour, colour);
    call(*region::mh_weapon_tree_print, {printer_, u(x), u(y), g.block + kBlockFormat, g.block + kBlockLine});
}

// At most `room` columns of UTF-8 text: a character of three bytes or more is two columns wide.
std::string cut(const std::string &s, int room) {
    std::size_t at = 0;
    while (at < s.size()) {
        const auto c = static_cast<unsigned char>(s[at]);
        const std::size_t bytes = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        room -= bytes < 3 ? 1 : 2;
        if (room < 0 || at + bytes > s.size()) break;
        at += bytes;
    }
    return s.substr(0, at);
}

void Screen::draw_top() {
    panel(*region::mh_weapon_tree_title_bar, kTitleX, 0, kTitleW, kTitleH);
    const std::string title = "Weapon Tree";
    print(title, kTitleX + (kTitleW - static_cast<int>(title.size()) * kAdvance) / 2, 5, kWhite);
    call(*region::mh_weapon_tree_zenny, {hud_});
}

// A row's lines: down from each parent's icon, across to the row's.
void Screen::draw_connectors(std::size_t r, int y) {
    const TreeRow &row = g.tree.rows()[r];
    if (row.depth == 0) return;
    const int root = list_x_ + 15;
    const std::uint32_t lines = row.depth > 1 ? g.tree.lines_past(r) : 0;
    for (int j = 0; j + 1 < row.depth; ++j)
        if ((lines >> j) & 1) fill(root + j * kIndent, y - 1, 1, kRowH, kLineColour);
    const int x = root + (row.depth - 1) * kIndent;
    fill(x, y - 1, 1, row.last ? 8 : kRowH, kLineColour);
    fill(x + 1, y + 7, kIndent - 2, 1, kLineColour);
}

void Screen::draw_list() {
    const WeaponTree &tree = g.tree;
    const std::size_t count = tree.shown().size(), cursor = tree.cursor();
    if (cursor < g.top) g.top = cursor;
    if (cursor >= g.top + kRows) g.top = cursor - kRows + 1;
    g.top = count <= kRows ? 0 : std::min(g.top, count - kRows);
    // The game's list window: its rectangle, text, rows and names, then where its title and cursor bar go.
    const int width = kListRight - list_x_, title_x = list_x_ + 8, title_y = kListY + 8;
    const std::uint32_t at = g.block + kBlockList;
    const auto half = [&](std::uint32_t offset, int v) { m_.store16(at + offset, static_cast<std::uint16_t>(v)); };
    half(0, list_x_), half(2, kListY), half(4, width), half(6, kListH);
    m_.store8(at + 8, kGlyph), m_.store8(at + 9, kGlyph), m_.store8(at + 10, 0), m_.store8(at + 11, 6);
    half(12, list_x_ + 32), half(14, kRowsY), half(16, kRowH), half(18, 8);
    m_.store32(at + 20, 0), m_.store32(at + 24, 0xCC00C040);
    half(28, list_x_ + 8), half(30, kRowsY - 2), half(32, width - 16), half(34, kRowH + 2);
    half(36, title_x), half(38, title_y);
    call(*region::mh_weapon_tree_box, {hud_, at, 0, count != 0 ? static_cast<std::uint32_t>(cursor - g.top) : 0xFFFFFFFFu, 0xFF});
    print(tree.class_name(), title_x, title_y, kYellow);
    call(*region::mh_weapon_tree_pages, {hud_, u(kPagesX), u(title_y), static_cast<std::uint32_t>(tree.class_index()), kClassCount});
    if (count == 0) {
        print("No weapons", list_x_ + 10, kRowsY, kGrey);
        return;
    }
    for (std::size_t n = 0; n < kRows && g.top + n < count; ++n) {
        const std::size_t r = tree.shown()[g.top + n];
        const TreeRow &row = tree.rows()[r];
        const int y = kRowsY + static_cast<int>(n) * kRowH, x = list_x_ + 10 + row.depth * kIndent;
        draw_connectors(r, y);
        weapon_icon(row.id, x, y - 1, kIcon, row.alias);
        // Green in the box, white when the hunter can make it now, grey otherwise, as the game greys its lists.
        const std::uint8_t colour = row.alias ? kGrey : row.owned ? kGreen : row.can_improve || row.can_create ? kWhite : kGrey;
        const bool folded = tree.folded(row);
        std::string name = cut(tree.name(row.id), (kNameRight - (x + kNameGap)) / kAdvance - (folded ? 2 : 0));
        if (folded) name += " ~C05+";
        print(name, x + kNameGap, y, colour);
    }
    if (count > kRows) {
        const int track = kRows * kRowH, x = kListRight - 7, rows = static_cast<int>(count);
        const int thumb = std::max(8, track * kRows / rows);
        fill(x, kRowsY - 2, 2, track, kTrackColour);
        fill(x, kRowsY - 2 + (track - thumb) * static_cast<int>(g.top) / (rows - kRows), 2, thumb, kThumbColour);
    }
}

// The materials as their icons, each with a mark: green when the pouch and the box hold enough, red when short.
void Screen::draw_materials(const TreeMaterials &materials) {
    int x = kInfoRight - kIcon;
    for (std::size_t k = materials.size(); k-- > 0;) {
        const TreeMaterial &m = materials[k];
        if (m.item == 0) continue;
        call(*region::mh_weapon_tree_item_icon, {hud_, m.item, u(x), u(kCostY - 1), u(kIcon), u(kIcon), 0, 0xFF});
        fill(x, kCostY - 1, 5, 5, 0x101010);
        fill(x + 1, kCostY, 3, 3, g.tree.have(m.item) >= m.amount ? kEnoughColour : kShortColour);
        x -= 22;
    }
}

void Screen::draw_cost(std::uint16_t id, int way, int y) {
    if (way == WeaponTree::kNoWay) print("Not made at the smithy", kInfoIn, y, kGrey);
    else if (way == WeaponTree::kUpgrade) print("Upgrade at the smithy", kInfoIn, y, kWhite);
    else print(std::to_string(g.tree.cost(id)) + "z", kInfoIn, y, g.tree.zenny() >= g.tree.cost(id) ? kWhite : kRed);
}

// The card's icon, name and attack: all there is to a shard's, whose weapon the game draws by lot.
void Screen::draw_head(std::uint16_t id, int right) {
    const bool shard = g.tree.is_shard(id);
    const std::uint32_t rarity = shard ? 5 : g.tree.weapon(id).rarity;
    char tint[8];
    std::snprintf(tint, sizeof tint, "~C%02u", call(*region::mh_weapon_tree_rarity_colour, {hud_, rarity - 1}) % 100u);
    card_y_ = kListY + 8;
    weapon_icon(id, kInfoIn, card_y_, 24, false);
    print(": " + std::string(tint) + cut(shard ? "??????" : g.tree.name(id), (right - kInfoIn - 28) / kAdvance - 2), kInfoIn + 28, card_y_ + 4, kYellow);
    card_y_ += 32;
    print("Attack:", kInfoIn, card_y_, kYellow);
    std::string attack = "???";
    if (!shard) {
        const std::uint32_t percent = m_.load32(*region::mh_wiki_attack_multipliers + g.tree.weapon(id).type * 4u);
        attack = std::to_string((g.tree.weapon(id).attack * percent + 50) / 100);
    }
    print_right(attack, kInfoIn + 12 * kAdvance, card_y_, kWhite);
    card_y_ += kRowH;
}

void Screen::draw_attribute(std::uint32_t code, int value) {
    if (code >= kElements || value <= 0) return;
    const int scale = g.true_values && g.true_values() ? 1 : 10;
    print(std::string(kElementNames[code]) + " Attrib: " + std::to_string(value * scale), kInfoIn, card_y_, kElementGreen);
    card_y_ += kRowH;
}

// Elements, defence and affinity, with the hunter's skills, as the game's card works them out: the hunter holds the
// weapon while they are counted.
void Screen::draw_attributes(std::uint16_t id, std::uint32_t hunter) {
    const std::uint32_t at = piece(id), values = g.block + kBlockValues;
    const auto s16 = [](std::uint32_t v) { return static_cast<int>(static_cast<std::int16_t>(v)); };
    m_.store16(values, 0);
    m_.store16(values + 2, 0xFFFF);
    m_.store16(values + 4, 0);
    call(*region::mh_weapon_tree_keep, {hud_, hunter});
    call(*region::mh_weapon_tree_hold, {hud_, hunter, at});
    call(*region::mh_weapon_tree_read, {hud_, hunter, at, values, values + 2, values + 4});
    std::array<std::pair<std::uint32_t, int>, 2> elements = {{{kElements, 0}, {kElements, 0}}};
    if (s16(m_.load16(values + 2)) >= 0) elements[0] = {m_.load16(values + 2), s16(m_.load16(values))};
    for (std::uint32_t k = 0; !g.tree.gunner() && k < kDuals; ++k) {
        const std::uint32_t dual = *region::mh_weapon_tree_duals + k * kDualBytes;
        if (m_.load16(dual) != id) continue;
        for (std::uint32_t n = 0; n < 2; ++n) {
            const std::uint16_t flag = m_.load16(dual + 2 + n * 4);
            const auto code = std::find(kElementFlags.begin(), kElementFlags.end(), flag) - kElementFlags.begin();
            elements[n] = {static_cast<std::uint32_t>(code), s16(call(*region::mh_weapon_tree_scale, {hunter, flag, m_.load16(dual + 4 + n * 4)}))};
        }
    }
    int affinity = 0;
    if ((call(*region::mh_weapon_tree_keen, {hud_, hunter}) & 0xFF) == 1) affinity = s16(call(*region::mh_weapon_tree_special, {hunter, kSpecialAffinity}));
    call(*region::mh_weapon_tree_restore, {hud_, hunter});
    for (const auto &[code, value] : elements) draw_attribute(code, value);
    if (const int defence = s16(m_.load16(values + 4)); defence != 0) {
        print((defence < 0 ? "Defense-" : "Defense+") + std::to_string(std::abs(defence)), kInfoIn, card_y_, kWhite);
        card_y_ += kRowH;
    }
    print("Affinity:", kInfoIn, card_y_, kYellow);
    print(std::to_string(affinity) + "%", kInfoIn + 10 * kAdvance, card_y_, kWhite);
    card_y_ += kRowH;
}

// The window on the left: the weapon's card, and what X takes at its bottom.
void Screen::draw_info() {
    panel(*region::mh_weapon_tree_frame, kInfoX, kListY, kInfoW, kListH);
    const TreeRow *row = g.tree.current();
    if (row == nullptr) return;
    const std::uint16_t id = row->id;
    const std::uint32_t hunter = m_.load32(hud_ + kHudHunter);
    draw_head(id, kInfoRight);
    if (!g.tree.is_shard(id)) {
        if (hunter != 0) {
            if (!g.tree.gunner()) {
                print("Sharpness:", kInfoIn, card_y_, kYellow);
                call(*region::mh_weapon_tree_gauge, {hud_, hunter, piece(id), u(kInfoRight - 2 * kAdvance - 98), u(card_y_ - 1)});
                card_y_ += kRowH;
            }
            draw_attributes(id, hunter);
        }
        const std::uint32_t rarity = g.tree.weapon(id).rarity;
        print("Rarity:", kInfoIn, card_y_, kYellow);
        print(std::to_string(rarity), kInfoIn + 8 * kAdvance, card_y_,
              static_cast<std::uint8_t>(call(*region::mh_weapon_tree_rarity_colour, {hud_, rarity - 1})));
        if (row->owned) print_right("In your box", kInfoRight, card_y_, kGreen);
        card_y_ += kRowH;
        print("Slots:", kInfoIn, card_y_, kYellow);
        call(*region::mh_weapon_tree_slots, {hud_, piece(id), u(kInfoIn), u(card_y_)});
    }
    const int way = g.tree.way();
    draw_cost(id, way, kCostY);
    draw_materials(g.tree.materials(id, way));
    if (g.note != nullptr) print(g.note, kInfoIn, kCostY - kRowH - 2, kRed);
}

// In place of the card: the game's info window, and under it what X takes, by name with what the hunter has.
void Screen::draw_more() {
    const TreeRow &row = *g.tree.current();
    const std::uint16_t id = row.id;
    if (g.tree.is_shard(id)) {
        panel(*region::mh_weapon_tree_frame, kInfoX, kListY, kMoreW, kCardH);
        draw_head(id, kInfoX + kMoreW - 8);
    } else if (m_.load32(hud_ + kHudHunter) != 0) {
        g.page = std::min(g.page, info_pages(id) - 1);
        call(*region::mh_weapon_tree_card, {hud_, piece(id), u(kInfoX), u(kListY), g.page, 0, kCardSize});
    }
    panel(*region::mh_weapon_tree_frame, kInfoX, kTakesY, kMoreW, kTakesH);
    const int way = g.tree.way(), right = kInfoX + kMoreW - 12;
    int y = kTakesY + 10;
    draw_cost(id, way, y);
    if (g.note != nullptr) print_right(g.note, right, y, kRed);
    else if (row.owned) print_right("In your box", right, y, kGreen);
    y += kRowH + 6;
    for (const TreeMaterial &m : g.tree.materials(id, way)) {
        if (m.item == 0) continue;
        m_.store8(printer_ + kPrinterGlyphW, kGlyph);
        m_.store8(printer_ + kPrinterGlyphH, kGlyph);
        m_.store8(printer_ + kPrinterColour, kWhite);
        call(*region::mh_weapon_tree_material, {hud_, u(kInfoIn), u(y), m.item, m.amount});
        y += kRowH;
    }
}

void Screen::draw_help() {
    const TreeRow *row = g.tree.current();
    std::string s = !g.info || row == nullptr ? "~B09 Move" : info_pages(row->id) > 1 ? "~B09 Page, weapon" : "~B09 Weapon";
    s += std::string("  ~B04~B05 Class  ") + (kCrossConfirms ? "~B01" : "~B00") + " Make";
    if (row != nullptr) {
        const int way = g.tree.way(), next = g.tree.other_way();
        if (next != way)
            s += next == WeaponTree::kImprove ? "  ~B02 Improve" : next == WeaponTree::kUpgrade ? "  ~B02 Upgrade" : way < 0 ? "  ~B02 Create" : "  ~B02 Materials";
    }
    if (!g.info) s += "  ~B03 Info";
    s += std::string("  ") + (kCrossConfirms ? "~B00" : "~B01") + " Back";
    print(s, kInfoX, kHelpY, kWhite, kSmallGlyph);
}

// On the tree's layers of the cockpit and the printer, whose state is put back after.
void Screen::draw() {
    hud_ = m_.load32(*region::mh_cockpit);
    printer_ = m_.load32(*region::mh_font_ptr);
    if (!m_.contains(hud_, kHudLayer + 1) || !m_.contains(printer_, kPrinterLayer + 1)) return;
    const std::uint8_t layer = m_.load8(hud_ + kHudLayer);
    std::array<std::uint8_t, 4> printer{};
    for (std::uint32_t i = 0; i < printer.size(); ++i) printer[i] = m_.load8(printer_ + kPrinterGlyphW + i);
    m_.store8(hud_ + kHudLayer, kTreeLayer);
    m_.store8(printer_ + kPrinterLayer, kTreeTextLayer);
    const bool more = g.info && g.tree.current() != nullptr;
    list_x_ = kInfoX + (more ? kMoreW : kInfoW);
    draw_top();
    draw_list();
    if (more) draw_more();
    else draw_info();
    draw_help();
    m_.store8(hud_ + kHudLayer, layer);
    for (std::uint32_t i = 0; i < printer.size(); ++i) m_.store8(printer_ + kPrinterGlyphW + i, printer[i]);
}

// --- The hooks ---

// The town calls the smithy's task (a0 the smithy), every frame the smithy is open. With the tree shown the task gets
// the idle smithy instead: it runs and draws nothing.
void on_smithy(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        if (!g.on && !g.open) return;
        Screen screen(rt, ctx, ctx.gpr[4]);
        if (!screen.ready()) return;
        if (g.open && g.making) {
            screen.run_smithy();
            ctx.gpr[4] = g.block + kBlockIdle;
            if (!screen.running()) {
                g.open = g.making = g.upgrading = false;
            } else if (screen.back_at_list()) {
                screen.made();
                screen.draw();
            }
            return;
        }
        if (!screen.at_weaponcraft()) {
            g.open = false;
            return;
        }
        if (g.open) {
            screen.input(screen.buttons());
        } else if (screen.on_create() && (screen.buttons() & kConfirm) != 0) {
            screen.sound(kSoundConfirm);
            screen.open_tree();
        } else {
            return;
        }
        // On the frame it closes too: the smithy's menu is back on the next.
        if (!g.making) screen.draw();
        ctx.gpr[4] = g.block + kBlockIdle;
    }
}

// The smithy's steps draw (a0 the smithy): not the list they go back to once a weapon is made, under the tree.
void on_smithy_draw(Runtime &rt, Context &ctx) {
    if constexpr (kMapped) {
        if (!g.open || !g.making) return;
        if (Screen(rt, ctx, ctx.gpr[4]).back_at_list()) ctx.gpr[4] = g.block + kBlockIdle;
    }
}

} // namespace

bool weapon_tree_mapped() { return kMapped; }
void set_weapon_tree(bool on) { g.on = on; }

void attach_weapon_tree(Runtime &rt, std::filesystem::path folder, std::function<bool()> true_values, bool on) {
    g.on = on;
    if constexpr (kMapped) {
        g.folder = std::move(folder);
        g.true_values = std::move(true_values);
        const auto block = rt.allocate_kernel_block("weapon tree", kBlockBytes);
        if (!block) {
            std::fprintf(stderr, "[weapon-tree] no memory for it: off\n");
            return;
        }
        g.block = *block;
        auto &m = rt.memory();
        for (std::uint32_t i = 0; i < kBlockBytes; ++i) m.store8(g.block + i, 0);
        m.store8(g.block + kBlockIdle + kTask, kTaskIdle);
        m.store8(g.block + kBlockIdle + kHidden, kHiddenAll);
        m.store8(g.block + kBlockFormat, '%');
        m.store8(g.block + kBlockFormat + 1, 's');
        rt.register_hook("mh_weapon_tree_smithy", &on_smithy);
        rt.register_hook("mh_weapon_tree_draw", &on_smithy_draw);
        rt.register_hook("mh_weapon_tree_draw_over", &on_smithy_draw);
        if (on) std::fprintf(stderr, "[weapon-tree] on (the smithy's Create Weapon)\n");
    } else {
        (void)rt;
        (void)folder;
        (void)true_values;
    }
}

} // namespace mhf::mhfu
