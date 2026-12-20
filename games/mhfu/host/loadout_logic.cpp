#include "loadout_logic.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace mhf::mhfu {

namespace {

// Puts `count` of `item` into the box as the game does: on its stacks with room first, then in empty slots. Returns
// what did not fit.
int box_add(std::vector<ItemStack> &box, std::uint16_t item, int count) {
    for (ItemStack &slot : box) {
        if (count <= 0) break;
        if (slot.item != item || slot.count >= kBoxStackMax) continue;
        const int room = std::min<int>(kBoxStackMax - slot.count, count);
        slot.count = static_cast<std::uint16_t>(slot.count + room);
        count -= room;
    }
    for (ItemStack &slot : box) {
        if (count <= 0) break;
        if (slot.item != 0 && slot.count != 0) continue;
        const int room = std::min<int>(kBoxStackMax, count);
        slot = {item, static_cast<std::uint16_t>(room)};
        count -= room;
    }
    return count;
}

// Takes up to `count` of `item` out of the box from its last slots, as the game's own removal does. Returns how many.
int box_take(std::vector<ItemStack> &box, std::uint16_t item, int count) {
    int taken = 0;
    for (auto slot = box.rbegin(); slot != box.rend() && taken < count; ++slot) {
        if (slot->item != item || slot->count == 0) continue;
        const int take = std::min<int>(slot->count, count - taken);
        slot->count = static_cast<std::uint16_t>(slot->count - take);
        if (slot->count == 0) slot->item = 0;
        taken += take;
    }
    return taken;
}

bool in_set(const Pouch &set, std::uint16_t item) {
    return std::any_of(set.begin(), set.end(), [&](const ItemStack &s) { return s.item == item && s.count != 0; });
}

} // namespace

Pouch clean_item_set(const Pouch &pouch, const StackSize &stack) {
    Pouch out{};
    for (std::size_t i = 0; i < kPouchSlots; ++i) {
        const ItemStack s = pouch[i];
        const int limit = s.item != 0 ? stack(s.item) : 0;
        if (s.item == 0 || s.count == 0 || limit <= 0) continue;
        // The same item twice (the game never does it): the first slot has it.
        if (std::any_of(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(i), [&](const ItemStack &o) { return o.item == s.item; })) continue;
        out[i] = {s.item, static_cast<std::uint16_t>(limit == kEndlessStack ? kEndlessStack : std::min<int>(s.count, limit))};
    }
    return out;
}

int item_available(std::uint16_t item, const Pouch &pouch, std::span<const ItemStack> box, const StackSize &stack) {
    if (item == 0) return 0;
    if (stack(item) == kEndlessStack) return kEndlessStack;
    int total = 0;
    for (const ItemStack &s : pouch) {
        if (s.item == item) total += s.count;
    }
    for (const ItemStack &s : box) {
        if (s.item == item) total += s.count;
    }
    return total;
}

ItemSetLoad load_item_set(const Pouch &set_in, const Pouch &pouch, std::span<const ItemStack> box_in, const StackSize &stack) {
    const Pouch set = clean_item_set(set_in, stack);
    ItemSetLoad out;
    out.box.assign(box_in.begin(), box_in.end());
    // 1. The pouch goes into the box. What the box cannot take, and endless items, stay where they are.
    for (std::size_t i = 0; i < kPouchSlots; ++i) {
        const ItemStack s = pouch[i];
        if (s.item == 0 || s.count == 0) continue;
        if (stack(s.item) == kEndlessStack) {
            if (!in_set(set, s.item)) {
                out.pouch[i] = s;
                out.kept.push_back(s);
            }
            continue;
        }
        const int left = box_add(out.box, s.item, s.count);
        if (left > 0) {
            out.pouch[i] = {s.item, static_cast<std::uint16_t>(left)};
            out.kept.push_back(out.pouch[i]);
        }
    }
    // 2. Each slot of the set takes what the box has, in its own slot, else in the first free one.
    for (std::size_t i = 0; i < kPouchSlots; ++i) {
        const ItemStack want = set[i];
        if (want.item == 0) continue;
        const bool endless = stack(want.item) == kEndlessStack;
        std::size_t slot = i;
        // A kept stack of the same item (the box was full) is where more of it goes.
        for (std::size_t j = 0; j < kPouchSlots; ++j) {
            if (out.pouch[j].item == want.item) slot = j;
        }
        if (out.pouch[slot].item != 0 && out.pouch[slot].item != want.item) {
            const auto free = std::find_if(out.pouch.begin(), out.pouch.end(), [](const ItemStack &s) { return s.item == 0; });
            if (free == out.pouch.end()) {
                out.missing.push_back(want);
                continue;
            }
            slot = static_cast<std::size_t>(free - out.pouch.begin());
        }
        if (endless) {
            out.pouch[slot] = {want.item, static_cast<std::uint16_t>(kEndlessStack)};
            continue;
        }
        const int have = out.pouch[slot].item == want.item ? out.pouch[slot].count : 0;
        const int need = std::max(0, static_cast<int>(want.count) - have);
        const int taken = box_take(out.box, want.item, need);
        if (have + taken > 0) out.pouch[slot] = {want.item, static_cast<std::uint16_t>(have + taken)};
        if (taken < need) out.missing.push_back({want.item, static_cast<std::uint16_t>(need - taken)});
    }
    // The kept stacks that are in the set after all are not "kept" any more.
    std::erase_if(out.kept, [&](const ItemStack &k) { return in_set(set, k.item); });
    return out;
}

bool ItemSet::empty() const {
    return std::all_of(items.begin(), items.end(), [](const ItemStack &s) { return s.item == 0 || s.count == 0; });
}

std::uint16_t registration_index(const SetRegistration &set, std::size_t part) {
    return static_cast<std::uint16_t>(set[part * 2] | (set[part * 2 + 1] << 8));
}

void set_registration_index(SetRegistration &set, std::size_t part, std::uint16_t index) {
    set[part * 2] = static_cast<std::uint8_t>(index & 0xFF);
    set[part * 2 + 1] = static_cast<std::uint8_t>(index >> 8);
}

bool registration_empty(const SetRegistration &set) {
    for (std::size_t part = 0; part < kSetParts; ++part) {
        if (registration_index(set, part) != kNoBoxIndex) return false;
    }
    return true;
}

StoredSet store_set(const SetRegistration &set, std::span<const EquipmentEntry> box) {
    StoredSet out;
    out.registration = set;
    for (std::size_t part = 0; part < kSetParts; ++part) {
        const std::uint16_t index = registration_index(set, part);
        if (index < box.size()) out.pieces[part] = box[index];
    }
    return out;
}

SetRegistration restore_set(const StoredSet &set, std::span<const EquipmentEntry> box, int *lost) {
    SetRegistration out = set.registration;
    int missing = 0;
    for (std::size_t part = 0; part < kSetParts; ++part) {
        const std::uint16_t index = registration_index(set.registration, part);
        if (index == kNoBoxIndex) continue;
        const EquipmentEntry &piece = set.pieces[part];
        if (piece[0] == 0) { // nothing was stored for it: leave the game's index as it was
            continue;
        }
        if (index < box.size() && box[index] == piece) continue;
        const auto found = std::find(box.begin(), box.end(), piece);
        if (found != box.end()) {
            set_registration_index(out, part, static_cast<std::uint16_t>(found - box.begin()));
        } else {
            set_registration_index(out, part, kNoBoxIndex);
            ++missing;
        }
    }
    if (lost) *lost = missing;
    return out;
}

std::string clean_set_name(const std::string &name, std::size_t limit) {
    std::string out;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) <= 0x7E) out.push_back(c);
    }
    const auto first = out.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    out = out.substr(first, out.find_last_not_of(' ') - first + 1);
    if (out.size() > limit) out.resize(limit);
    return out;
}

namespace {

std::string hex(std::span<const std::uint8_t> bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 15]);
    }
    return out;
}

bool unhex(const std::string &text, std::span<std::uint8_t> out) {
    if (text.size() != out.size() * 2) return false;
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = digit(text[i * 2]), lo = digit(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return true;
}

// The rest of the line after `fields` words (a name, which may hold spaces).
std::string rest_of_line(const std::string &line, int fields) {
    std::size_t at = 0;
    for (int i = 0; i < fields; ++i) {
        at = line.find(' ', at);
        if (at == std::string::npos) return {};
        ++at;
    }
    return line.substr(at);
}

} // namespace

std::optional<std::size_t> unsaved_page(const Loadouts &loadouts, const PageSets &current) {
    if (std::ranges::none_of(current, [](const auto &s) { return s.has_value(); })) return std::nullopt;
    if (loadouts.stored[loadouts.page] == current) return std::nullopt;
    for (std::size_t p = 0; p < kEquipmentPages; ++p)
        if (p != loadouts.page && loadouts.stored[p] == current) return p;
    return std::nullopt;
}

std::string format_loadouts(const Loadouts &l) {
    std::ostringstream out;
    out << "mhforever-loadouts 1\n";
    for (std::size_t i = 0; i < kItemSets; ++i) {
        const ItemSet &set = l.item_sets[i];
        if (set.empty() && set.name.empty()) continue;
        out << "item " << i << ' ' << set.name << '\n';
        for (std::size_t s = 0; s < kPouchSlots; ++s) {
            if (set.items[s].item == 0) continue;
            out << "itemslot " << i << ' ' << s << ' ' << set.items[s].item << ' ' << set.items[s].count << '\n';
        }
    }
    for (std::size_t p = 0; p < kEquipmentPages; ++p) {
        for (std::size_t s = 0; s < kSetsPerPage; ++s) {
            if (!l.set_names[p][s].empty()) out << "equip " << p << ' ' << s << ' ' << l.set_names[p][s] << '\n';
            if (const auto &stored = l.stored[p][s]) {
                std::array<std::uint8_t, kSetParts * 12> pieces{};
                for (std::size_t part = 0; part < kSetParts; ++part)
                    std::copy(stored->pieces[part].begin(), stored->pieces[part].end(), pieces.begin() + static_cast<std::ptrdiff_t>(part * 12));
                out << "stored " << p << ' ' << s << ' ' << hex(stored->registration) << ' ' << hex(pieces) << '\n';
            }
        }
    }
    out << "page " << l.page << '\n';
    return out.str();
}

Loadouts parse_loadouts(const std::string &text) {
    Loadouts l;
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line.rfind("mhforever-loadouts ", 0) != 0) return l;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream words(line);
        std::string kind;
        words >> kind;
        if (kind == "item") {
            std::size_t i = kItemSets;
            words >> i;
            if (words && i < kItemSets) l.item_sets[i].name = clean_set_name(rest_of_line(line, 2));
        } else if (kind == "itemslot") {
            std::size_t i = kItemSets, s = kPouchSlots;
            unsigned item = 0, count = 0;
            words >> i >> s >> item >> count;
            if (words && i < kItemSets && s < kPouchSlots && item > 0 && item < 0x10000 && count > 0 && count <= 255)
                l.item_sets[i].items[s] = {static_cast<std::uint16_t>(item), static_cast<std::uint16_t>(count)};
        } else if (kind == "equip") {
            std::size_t p = kEquipmentPages, s = kSetsPerPage;
            words >> p >> s;
            if (words && p < kEquipmentPages && s < kSetsPerPage) l.set_names[p][s] = clean_set_name(rest_of_line(line, 3));
        } else if (kind == "stored") {
            std::size_t p = kEquipmentPages, s = kSetsPerPage;
            std::string reg, pieces;
            words >> p >> s >> reg >> pieces;
            StoredSet stored;
            std::array<std::uint8_t, kSetParts * 12> bytes{};
            if (words && p < kEquipmentPages && s < kSetsPerPage && unhex(reg, stored.registration) && unhex(pieces, bytes)) {
                for (std::size_t part = 0; part < kSetParts; ++part)
                    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(part * 12), 12, stored.pieces[part].begin());
                l.stored[p][s] = stored;
            }
        } else if (kind == "page") {
            std::size_t p = 0;
            words >> p;
            if (words && p < kEquipmentPages) l.page = p;
        }
    }
    return l;
}

} // namespace mhf::mhfu
