#include "host/wishlist.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace mhf::host {
namespace {

constexpr std::string_view kWantedHead = "mhforever-wanted 1", kOwnedHead = "mhforever-owned 1", kEnd = "end";
constexpr int kMostId = 0xFFFF, kMostQuantity = 9999;
constexpr std::size_t kMostNameBytes = 64;

// A name on one line, without the separators.
std::string one_line(std::string_view name) {
    std::string out(name);
    std::ranges::replace_if(out, [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
    return out;
}

std::optional<int> number(std::string_view text, int most) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < 0 || value > most) return std::nullopt;
    return value;
}

using Words = std::array<std::string_view, 4>;

// Calls `line` with the words of each line between the head and the end; false when either is missing.
template <typename F> bool read_lines(std::string_view text, std::string_view head, F &&line) {
    bool first = true;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view row = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (row.ends_with('\r')) row.remove_suffix(1);
        if (first) {
            if (row != head) return false;
            first = false;
            continue;
        }
        if (row == kEnd) return true;
        Words words{};
        for (std::size_t i = 0; i < words.size(); ++i) {
            const std::size_t tab = i + 1 == words.size() ? std::string_view::npos : row.find('\t');
            words[i] = row.substr(0, tab);
            row.remove_prefix(tab == std::string_view::npos ? row.size() : tab + 1);
        }
        line(words);
    }
    return false;
}

} // namespace

std::string hunter_key(std::string_view name) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string key;
    if (name.size() > kMostNameBytes) return key;
    for (const char c : name) {
        const auto b = static_cast<unsigned char>(c);
        if (b < 0x20) return {};
        key += kHex[b >> 4], key += kHex[b & 15];
    }
    return key;
}

std::optional<std::string> hunter_of_key(std::string_view key) {
    if (key.empty() || key.size() % 2 != 0 || key.size() > 2 * kMostNameBytes) return std::nullopt;
    std::string name;
    for (std::size_t i = 0; i < key.size(); i += 2) {
        unsigned byte = 0;
        const auto [end, error] = std::from_chars(key.data() + i, key.data() + i + 2, byte, 16);
        if (error != std::errc{} || end != key.data() + i + 2) return std::nullopt;
        name += static_cast<char>(byte);
    }
    if (hunter_key(name) != key) return std::nullopt; // upper case, control characters
    return name;
}

void Wanted::add_item(int id, int quantity, std::string_view name) {
    if (id <= 0 || id > kMostId || quantity <= 0) return;
    const auto at = std::ranges::find(items, id, &Item::id);
    if (at == items.end()) items.push_back({id, std::min(quantity, kMostQuantity), one_line(name)});
    else at->quantity = std::min(at->quantity + std::min(quantity, kMostQuantity), kMostQuantity);
}

void Wanted::add_piece(std::string_view kind, int id, std::string_view name) {
    if (kind.empty() || id < 0 || id > kMostId) return;
    const std::string clean = one_line(kind);
    if (std::ranges::any_of(pieces, [&](const Piece &p) { return p.kind == clean && p.id == id; })) return;
    pieces.push_back({clean, id, one_line(name)});
}

std::string format_wanted(const Wanted &wanted) {
    std::string out = std::string(kWantedHead) + "\n";
    for (const auto &p : wanted.pieces) out += "piece\t" + one_line(p.kind) + "\t" + std::to_string(p.id) + "\t" + one_line(p.name) + "\n";
    for (const auto &i : wanted.items) out += "item\t" + std::to_string(i.id) + "\t" + std::to_string(i.quantity) + "\t" + one_line(i.name) + "\n";
    return out.append(kEnd).append("\n");
}

std::optional<Wanted> parse_wanted(std::string_view text) {
    Wanted out;
    const bool whole = read_lines(text, kWantedHead, [&](const Words &w) {
        if (w[0] == "item") {
            const auto id = number(w[1], kMostId), quantity = number(w[2], kMostQuantity);
            if (id && quantity) out.add_item(*id, *quantity, w[3]);
        } else if (w[0] == "piece") {
            if (const auto id = number(w[2], kMostId)) out.add_piece(w[1], *id, w[3]);
        }
    });
    return whole ? std::optional(std::move(out)) : std::nullopt;
}

std::string format_owned(const Owned &owned) {
    std::string out = std::string(kOwnedHead) + "\n";
    for (const auto &[id, count] : owned.items) out += "item\t" + std::to_string(id) + "\t" + std::to_string(count) + "\n";
    for (const auto &[piece, count] : owned.pieces) {
        out += "piece\t" + one_line(piece.first) + "\t" + std::to_string(piece.second) + "\t" + std::to_string(count) + "\n";
    }
    return out.append(kEnd).append("\n");
}

std::optional<Owned> parse_owned(std::string_view text) {
    constexpr int kMostOwned = 1'000'000;
    Owned out;
    const bool whole = read_lines(text, kOwnedHead, [&](const Words &w) {
        if (w[0] == "item") {
            const auto id = number(w[1], kMostId), count = number(w[2], kMostOwned);
            if (id && count) out.items[*id] = *count;
        } else if (w[0] == "piece" && !w[1].empty()) {
            const auto id = number(w[2], kMostId), count = number(w[3], kMostOwned);
            if (id && count) out.pieces[{std::string(w[1]), *id}] = *count;
        }
    });
    return whole ? std::optional(std::move(out)) : std::nullopt;
}

std::vector<WishRow> wish_rows(const Wanted &wanted, const Owned &owned) {
    std::vector<WishRow> rows;
    for (const auto &p : wanted.pieces) {
        const auto at = owned.pieces.find({p.kind, p.id});
        rows.push_back({p.name, at != owned.pieces.end() && at->second > 0 ? 1 : 0, 1, true});
    }
    for (const auto &i : wanted.items) {
        const auto at = owned.items.find(i.id);
        rows.push_back({i.name, at != owned.items.end() ? at->second : 0, i.quantity, false});
    }
    std::ranges::stable_partition(rows, [](const WishRow &r) { return !r.done(); });
    return rows;
}

} // namespace mhf::host
