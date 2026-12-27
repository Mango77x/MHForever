#include "pnach.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <optional>
#include <utility>

namespace mhf::ps2 {

namespace {

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) text.remove_suffix(1);
    return text;
}

std::string small(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::optional<std::uint64_t> hexadecimal(std::string_view text) {
    text = trimmed(text);
    if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

std::vector<std::string_view> fields_of(std::string_view text) {
    std::vector<std::string_view> out;
    for (;;) {
        const std::size_t comma = text.find(',');
        out.push_back(trimmed(text.substr(0, comma)));
        if (comma == std::string_view::npos) return out;
        text.remove_prefix(comma + 1);
    }
}

bool read_patch(std::string_view text, PatchGroup& group) {
    const std::vector<std::string_view> f = fields_of(text);
    if (f.size() < 5) return false;
    Patch patch;
    const auto when = hexadecimal(f[0]), address = hexadecimal(f[2]);
    if (!when || *when > 3 || small(f[1]) != "ee" || !address || *address > 0xFFFFFFFFu) return false;
    patch.at_start = *when != 1;
    patch.each_frame = *when == 1 || *when == 2;
    patch.address = static_cast<std::uint32_t>(*address);
    const std::string type = small(f[3]);
    if (type == "bytes") {
        const std::string_view digits = f[4];
        if (digits.empty() || digits.size() % 2 != 0) return false;
        for (std::size_t i = 0; i < digits.size(); i += 2) {
            const auto byte = hexadecimal(digits.substr(i, 2));
            if (!byte) return false;
            patch.bytes.push_back(static_cast<std::uint8_t>(*byte));
        }
        group.patches.push_back(std::move(patch));
        return true;
    }
    const auto data = hexadecimal(f[4]);
    if (!data) return false;
    if (type == "extended") {
        if (*data > 0xFFFFFFFFu) return false;
        patch.type = Patch::Type::Extended;
        patch.data = static_cast<std::uint32_t>(*data);
        group.patches.push_back(std::move(patch));
        return true;
    }
    const bool big = type.starts_with("be");
    const std::string_view plain = std::string_view(type).substr(big ? 2 : 0);
    const unsigned size = plain == "byte" && !big ? 1 : plain == "short" ? 2 : plain == "word" ? 4 : plain == "double" ? 8 : 0;
    if (size == 0) return false;
    for (unsigned i = 0; i < size; ++i) patch.bytes.push_back(static_cast<std::uint8_t>(*data >> (8 * i)));
    if (big) std::ranges::reverse(patch.bytes);
    group.patches.push_back(std::move(patch));
    return true;
}

bool read_pattern(std::string_view text, PatchGroup& group) {
    const std::vector<std::string_view> f = fields_of(text);
    std::vector<std::uint32_t> n;
    for (const std::string_view field : f) {
        const auto value = hexadecimal(field);
        if (!value || *value > 0xFFFFFFFFu) return false;
        n.push_back(static_cast<std::uint32_t>(*value));
    }
    if (n.size() < 3 || n[0] != 0 || n[1] == 0 || n[1] > 256 || n[2] > 256 || n.size() != 3 + 2 * (std::size_t{n[1]} + n[2])) return false;
    PatternPatch out;
    for (std::size_t i = 3; i < n.size(); i += 2) {
        if (n[i] % 4 != 0 || n[i] > 0xFFFFu) return false;
        ((i - 3) / 2 < n[1] ? out.pattern : out.change).push_back({n[i], n[i + 1]});
    }
    group.patterns.push_back(std::move(out));
    return true;
}

constexpr std::uint32_t kPhysical = 0x1FFFFFFFu; // the console has its memory at several addresses

} // namespace

std::vector<PatchGroup> read_pnach(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    std::vector<PatchGroup> groups(1);
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view whole = trimmed(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        const std::string_view line = trimmed(whole.substr(0, whole.find("//")));
        if (line.size() > 2 && line.front() == '[' && line.back() == ']') {
            groups.emplace_back().name = trimmed(line.substr(1, line.size() - 2));
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        PatchGroup& group = groups.back();
        const std::string key = small(trimmed(line.substr(0, equals)));
        const std::string_view value = trimmed(line.substr(equals + 1));
        if (key == "author") group.author = value;
        else if (key == "description" || key == "comment") group.description = value;
        else if (key == "patch" || key == "dpatch") {
            const bool good = key == "patch" ? read_patch(value, group) : read_pattern(value, group);
            if (good) group.lines.emplace_back(line);
            else ++group.unused;
        }
    }
    std::erase_if(groups, [](const PatchGroup& g) { return g.empty() && g.unused == 0; });
    return groups;
}

std::uint32_t pnach_crc(std::span<const std::uint8_t> program) {
    std::uint32_t crc = 0;
    for (std::size_t i = 0; i + 4 <= program.size(); i += 4) {
        std::uint32_t word = 0;
        std::memcpy(&word, program.data() + i, 4);
        crc ^= word;
    }
    return crc;
}

std::uint32_t pnach_crc_in_name(std::string_view name) {
    name = name.substr(0, name.rfind('.'));
    // SERIAL_CRC, CRC, or CRC and what its author added.
    std::size_t start = 0;
    while (start <= name.size()) {
        const std::size_t end = std::min(name.find_first_of("_ -.()[]", start), name.size());
        const std::string_view part = name.substr(start, end - start);
        if (part.size() == 8) {
            if (const auto crc = hexadecimal(part)) return static_cast<std::uint32_t>(*crc);
        }
        start = end + 1;
    }
    return 0;
}

bool PatchedMemory::holds(std::uint32_t address, std::uint32_t size) const noexcept {
    return address <= memory_.size() && size <= memory_.size() - address;
}

std::uint32_t PatchedMemory::read(std::uint32_t address, unsigned size) const noexcept {
    address &= kPhysical;
    std::uint32_t value = 0;
    if (holds(address, size)) std::memcpy(&value, memory_.data() + address, size);
    return value;
}

void PatchedMemory::write(std::uint32_t address, std::uint32_t value, unsigned size) {
    std::uint8_t bytes[4];
    std::memcpy(bytes, &value, 4);
    write(address, std::span<const std::uint8_t>(bytes, size));
}

void PatchedMemory::write(std::uint32_t address, std::span<const std::uint8_t> bytes) {
    address &= kPhysical;
    if (!holds(address, static_cast<std::uint32_t>(bytes.size()))) return;
    if (std::memcmp(memory_.data() + address, bytes.data(), bytes.size()) == 0) return;
    std::memcpy(memory_.data() + address, bytes.data(), bytes.size());
    for (std::uint32_t at = address & ~3u; at < address + bytes.size(); at += 4) changed_.push_back(at);
}

std::vector<std::uint32_t> PatchedMemory::take_changed() { return std::exchange(changed_, {}); }

void PatchedMemory::apply(const std::vector<Patch>& patches, bool start) {
    std::vector<const Patch*> lines;
    for (const Patch& p : patches) {
        if (start ? p.at_start : p.each_frame) lines.push_back(&p);
    }
    std::uint32_t skip = 0;
    for (std::size_t i = 0; i < lines.size();) {
        if (lines[i]->type == Patch::Type::Bytes) {
            if (skip != 0) --skip;
            else write(lines[i]->address, lines[i]->bytes);
            ++i;
        } else {
            i += extended(lines, i, skip);
        }
    }
}

std::size_t PatchedMemory::extended(const std::vector<const Patch*>& lines, std::size_t at, std::uint32_t& skip) {
    // Every line is two words, whatever the code calls them.
    const auto word = [&](std::size_t i) -> std::uint32_t {
        if (at + i / 2 >= lines.size()) return 0;
        const Patch& p = *lines[at + i / 2];
        return p.type != Patch::Type::Extended ? 0 : i % 2 == 0 ? p.address : p.data;
    };
    const std::uint32_t a = word(0), d = word(1), code = a >> 28, address = a & 0x0FFFFFFFu;
    std::size_t taken = 1;
    const std::uint32_t kind = (a >> 20) & 0xFu; // of code 3
    const std::uint32_t pointers = word(2) & 0xFFFFu; // of code 6
    if (code == 4 || code == 5 || (code == 3 && kind >= 4)) taken = 2;
    if (code == 6) taken = 2 + pointers / 2;
    if (skip != 0) { // a code of several lines is one command
        --skip;
        return taken;
    }
    if (at + taken > lines.size()) return taken; // cut short

    const auto test = [&](std::uint32_t where, std::uint32_t comparison, bool byte, std::uint32_t value, std::uint32_t count) {
        const std::uint32_t now = read(where, byte ? 1 : 2);
        if (byte) value &= 0xFFu;
        bool yes = false;
        switch (comparison) {
        case 0: yes = now == value; break;
        case 1: yes = now != value; break;
        case 2: yes = now < value; break;
        case 3: yes = now > value; break;
        case 4: yes = (now & value) == 0; break;
        case 5: yes = (now & value) != 0; break;
        case 6: yes = (now | value) == 0; break;
        case 7: yes = (now | value) != 0; break;
        default: break;
        }
        if (!yes) skip = std::max(count, 1u);
    };

    switch (code) {
    case 0x0: write(address, d, 1); break;
    case 0x1: write(address, d, 2); break;
    case 0x2: write(address, d, 4); break;
    case 0x3: {
        const unsigned size = kind < 2 ? 1 : kind < 4 ? 2 : 4;
        const std::uint32_t by = size == 4 ? word(2) : a & (size == 1 ? 0xFFu : 0xFFFFu);
        const std::uint32_t now = read(d, size);
        if (kind <= 5) write(d, (kind & 1u) != 0 ? now - by : now + by, size);
        break;
    }
    case 0x4:
        for (std::uint32_t i = 0; i < d >> 16; ++i) write(address + i * (d & 0xFFFFu) * 4u, word(2) + i * word(3), 4);
        break;
    case 0x5: {
        const std::uint32_t from = address & kPhysical, size = word(2);
        if (!holds(from, size)) break;
        const std::vector<std::uint8_t> copy(memory_.begin() + from, memory_.begin() + from + size);
        if (!copy.empty()) write(d, copy);
        break;
    }
    case 0x6: {
        std::uint32_t pointer = read(address, 4);
        for (std::uint32_t i = 0; i + 1 < pointers && pointer != 0; ++i) pointer = read(pointer + word(3 + i), 4);
        const std::uint32_t size = (word(2) >> 16) & 0xFu;
        if (pointer != 0 && pointers != 0 && size <= 2) write(pointer + word(2 + pointers), d, 1u << size);
        break;
    }
    case 0x7: {
        const std::uint32_t operation = (d >> 20) & 0xFu;
        const unsigned size = (operation & 1u) != 0 ? 2 : 1;
        const std::uint32_t now = read(address, size), value = d & (size == 1 ? 0xFFu : 0xFFFFu);
        if (operation <= 5) write(address, operation < 2 ? now | value : operation < 4 ? now & value : now ^ value, size);
        break;
    }
    case 0xD: test(address, (d >> 20) & 0xFu, ((d >> 16) & 0xFu) != 0, d & 0xFFFFu, d >> 24); break;
    case 0xE: test(d & 0x0FFFFFFFu, d >> 28, ((a >> 24) & 0xFu) != 0, a & 0xFFFFu, (a >> 16) & 0xFFu); break;
    default: break;
    }
    return taken;
}

void PatchedMemory::apply(const PatternPatch& pattern, std::uint32_t first, std::uint32_t last) {
    for (std::uint32_t at = first; at < last; at += 4) {
        if (std::ranges::all_of(pattern.pattern, [&](const PatternPatch::Word& w) { return holds((at + w.offset) & kPhysical, 4) && read(at + w.offset, 4) == w.value; })) {
            for (const PatternPatch::Word& w : pattern.change) write(at + w.offset, w.value, 4);
        }
    }
}

} // namespace mhf::ps2
