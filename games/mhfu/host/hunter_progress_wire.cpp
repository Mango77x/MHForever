#include "hunter_progress_wire.hpp"

#include <charconv>
#include <limits>
#include <utility>

namespace mhf::mhfu::progress {
namespace {

constexpr auto u16_max = std::numeric_limits<std::uint16_t>::max();

bool valid(const Update &u) {
    if (!u.sequence) return false;
    if (!u.snapshot) return u.slot == 0 && !u.saved;
    if (u.slot < 1 || u.slot > 3) return false;
    const auto &s = *u.snapshot;
    if (s.awards.size() > award_count || s.quests.size() > quest_count ||
        s.monsters.size() >= monster_slots || s.hunter_rank != hunter_rank_for(s.quests)) return false;
    unsigned previous = 0;
    bool first = true;
    for (const auto id : s.awards) {
        if (id >= award_count || (!first && id <= previous)) return false;
        previous = id;
        first = false;
    }
    previous = 0;
    for (const auto id : s.quests) {
        if (id <= previous || !is_mapped_quest(id)) return false;
        previous = id;
    }
    previous = 0;
    for (const auto &m : s.monsters) {
        if (m.id <= previous || m.id >= monster_slots ||
            !(m.kills || m.captures || m.min_size || m.max_size)) return false;
        previous = m.id;
    }
    return true;
}

class Tokens {
public:
    explicit Tokens(std::string_view text) : rest_(text) {}
    std::string_view next() {
        const auto end = rest_.find(' ');
        const auto token = rest_.substr(0, end);
        rest_ = end == std::string_view::npos ? std::string_view{} : rest_.substr(end + 1);
        return token;
    }
    bool number(std::uint32_t &value) {
        const auto token = next();
        if (token.empty()) return false;
        const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
        return error == std::errc{} && end == token.data() + token.size();
    }
    [[nodiscard]] bool done() const { return rest_.empty(); }
private:
    std::string_view rest_;
};

void append(std::string &line, std::uint32_t n) {
    line += ' ';
    line += std::to_string(n);
}

} // namespace

std::optional<std::string> encode_update(const Update &u) {
    if (!valid(u)) return std::nullopt;
    std::string line = "mhfu-progress 1";
    append(line, u.sequence);
    if (!u.snapshot) return line + " clear";
    line += " snapshot";
    append(line, u.slot);
    append(line, u.saved ? 1u : 0u);
    const auto &s = *u.snapshot;
    append(line, s.hunter_rank);
    append(line, s.play_seconds);
    append(line, static_cast<std::uint32_t>(s.awards.size()));
    for (const auto id : s.awards) append(line, id);
    append(line, static_cast<std::uint32_t>(s.quests.size()));
    for (const auto id : s.quests) append(line, id);
    append(line, static_cast<std::uint32_t>(s.monsters.size()));
    for (const auto &m : s.monsters) {
        append(line, m.id);
        append(line, m.kills);
        append(line, m.captures);
        append(line, m.min_size);
        append(line, m.max_size);
    }
    if (line.size() > max_progress_line) return std::nullopt;
    return line;
}

std::optional<Update> decode_update(std::string_view line) {
    if (line.empty() || line.size() > max_progress_line || line.back() == ' ') return std::nullopt;
    Tokens t(line);
    if (t.next() != "mhfu-progress" || t.next() != "1") return std::nullopt;
    Update u;
    if (!t.number(u.sequence) || !u.sequence) return std::nullopt;
    const auto kind = t.next();
    if (kind == "clear") return t.done() ? std::optional<Update>(u) : std::nullopt;
    if (kind != "snapshot") return std::nullopt;
    std::uint32_t slot{}, saved{}, rank{}, count{};
    Snapshot s;
    if (!t.number(slot) || slot < 1 || slot > 3 || !t.number(saved) || saved > 1 ||
        !t.number(rank) || rank < 1 || rank > 9 || !t.number(s.play_seconds)) return std::nullopt;
    u.slot = static_cast<unsigned>(slot);
    u.saved = saved != 0;
    s.hunter_rank = static_cast<unsigned>(rank);
    if (!t.number(count) || count > award_count) return std::nullopt;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t id{};
        if (!t.number(id) || id >= award_count) return std::nullopt;
        s.awards.push_back(static_cast<unsigned>(id));
    }
    if (!t.number(count) || count > quest_count) return std::nullopt;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t id{};
        if (!t.number(id) || !is_mapped_quest(static_cast<unsigned>(id))) return std::nullopt;
        s.quests.push_back(static_cast<unsigned>(id));
    }
    if (!t.number(count) || count >= monster_slots) return std::nullopt;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t id{}, kills{}, captures{}, min{}, max{};
        if (!t.number(id) || id == 0 || id >= monster_slots ||
            !t.number(kills) || kills > u16_max || !t.number(captures) || captures > u16_max ||
            !t.number(min) || min > u16_max || !t.number(max) || max > u16_max) return std::nullopt;
        s.monsters.push_back({static_cast<unsigned>(id), static_cast<std::uint16_t>(kills),
            static_cast<std::uint16_t>(captures), static_cast<std::uint16_t>(min), static_cast<std::uint16_t>(max)});
    }
    u.snapshot = std::move(s);
    if (!t.done() || !valid(u)) return std::nullopt;
    return u;
}

bool Receiver::accept(std::string_view line) {
    if (closed_ || layout_ != Layout::Eu101Candidate) return false;
    auto u = decode_update(line);
    if (!u || u->sequence <= last_sequence_) return false;
    last_sequence_ = u->sequence;
    if (u->snapshot) current_ = std::move(u);
    else current_.reset();
    return true;
}

void Receiver::close() {
    current_.reset();
    closed_ = true;
}

} // namespace mhf::mhfu::progress
