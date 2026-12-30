#include "mod_options.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>

namespace mhf::mhfu {

namespace {

constexpr std::size_t kMostOptions = 32, kMostChoices = 16;
constexpr std::size_t kLabelLetters = 40, kDetailLetters = 160, kUnitLetters = 8;
constexpr int kMostDecimals = 4;
constexpr std::int64_t kLargest = 1'000'000'000;

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> out;
    for (std::size_t start = 0; start <= text.size();) {
        const std::size_t end = std::min(text.find(separator, start), text.size());
        std::string_view part = text.substr(start, end - start);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        out.emplace_back(part);
        start = end + 1;
    }
    return out;
}

// Text for the player: no control characters (the list for the game has a tab between fields), and at most so many letters.
std::string shown(std::string_view text, std::size_t letters) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F) continue;
        if ((byte & 0xC0) != 0x80 && letters-- == 0) break; // a letter starts here
        out.push_back(c);
    }
    return out;
}

bool good_name(std::string_view name) {
    return !name.empty() && name.size() <= 32 &&
           std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) != 0 || c == '_' || c == '-'; });
}

// "-0.25": -25 and two decimals.
struct Decimal {
    std::int64_t digits{};
    int decimals{};
};
std::optional<Decimal> decimal(std::string_view text) {
    const bool negative = text.starts_with('-');
    if (negative) text.remove_prefix(1);
    Decimal out;
    bool point = false, any = false;
    for (const char c : text) {
        if (c == '.' && !point) {
            point = true;
        } else if (c >= '0' && c <= '9') {
            out.digits = out.digits * 10 + (c - '0');
            if (point) ++out.decimals;
            if (out.digits > kLargest || out.decimals > 9) return std::nullopt;
            any = true;
        } else {
            return std::nullopt;
        }
    }
    if (!any) return std::nullopt;
    while (out.decimals > 0 && out.digits % 10 == 0) {
        out.digits /= 10;
        --out.decimals;
    }
    if (negative) out.digits = -out.digits;
    return out;
}

std::optional<int> with_decimals(Decimal number, int decimals) {
    if (number.decimals > decimals) return std::nullopt;
    for (; number.decimals < decimals; ++number.decimals) number.digits *= 10;
    if (std::abs(number.digits) > kLargest) return std::nullopt;
    return static_cast<int>(number.digits);
}

std::optional<int> whole(std::string_view text) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc() || end != text.data() + text.size()) return std::nullopt;
    return value;
}

bool takes(const ModOption &option, int value) { return value >= option.min && value <= option.max; }

// What is wrong with it, or nothing.
std::string read_number(const std::function<std::string(std::string_view)> &key, ModOption &option) {
    const std::string format = lower(key("Format"));
    if (!format.empty() && format != "s32" && format != "f32") return "its Format is unknown";
    option.real = format == "f32";
    const std::string step = key("Step");
    const auto low = decimal(key("Min")), high = decimal(key("Max")), by = decimal(step.empty() ? "1" : step);
    if (!low || !high || !by) return "its Min, Max or Step is not a number";
    const std::string first = key("Default");
    const auto start = first.empty() ? low : decimal(first);
    if (!start) return "its Default is not a number";
    option.decimals = std::max({low->decimals, high->decimals, by->decimals, start->decimals});
    if (option.decimals > (option.real ? kMostDecimals : 0)) return option.real ? "it has too many decimals" : "only Format=\"F32\" has decimals";
    const auto min = with_decimals(*low, option.decimals), max = with_decimals(*high, option.decimals);
    const auto each = with_decimals(*by, option.decimals), value = with_decimals(*start, option.decimals);
    if (!min || !max || !each || !value) return "its numbers are too large";
    option.min = *min;
    option.max = *max;
    option.step = *each;
    option.value = *value;
    if (option.min >= option.max) return "its Max is not above its Min";
    if (option.step <= 0) return "its Step is not above 0";
    return {};
}

std::string read_option(const std::function<std::string(std::string_view)> &key, const std::vector<ModOption> &before, ModOption &option) {
    option.label = shown(key("Label"), kLabelLetters);
    if (option.label.empty()) option.label = option.name;
    option.detail = shown(key("Detail"), kDetailLetters);
    option.unit = shown(key("Unit"), kUnitLetters);
    option.live = key("Live") != "0";
    const std::string type = lower(key("Type"));
    if (type == "number") {
        option.type = ModOption::Type::Number;
        if (std::string problem = read_number(key, option); !problem.empty()) return problem;
    } else if (type == "switch" || type == "choice") {
        option.type = type == "switch" ? ModOption::Type::Switch : ModOption::Type::Choice;
        if (type == "choice") {
            for (const std::string &choice : split(key("Options"), ';')) {
                if (!choice.empty()) option.choices.push_back(shown(choice, kLabelLetters));
            }
            if (option.choices.size() < 2 || option.choices.size() > kMostChoices) return "it needs 2 to 16 Options";
            option.max = static_cast<int>(option.choices.size()) - 1;
        }
        const std::string first = key("Default");
        const auto value = whole(first.empty() ? "0" : first);
        if (!value) return "its Default is not a number";
        option.value = *value;
    } else {
        return "its Type is unknown";
    }
    if (!takes(option, option.value)) return "its Default is outside its limits";
    if (const std::string with = key("ShownWith"); !with.empty()) {
        // One before it: two that show each other would never end.
        const auto above = std::find_if(before.begin(), before.end(), [&](const ModOption &o) { return lower(o.name) == lower(with); });
        if (above == before.end() || above->type != ModOption::Type::Switch) return "its ShownWith is not a switch above it";
        option.shown_with = above->name;
    }
    return {};
}

} // namespace

std::vector<ModOption> read_mod_options(const IniReader &get, std::string &problem) {
    problem.clear();
    std::vector<ModOption> out;
    for (const std::string &name : split(get("Settings", "Items"), ';')) {
        if (name.empty()) continue; // a list may end with its separator
        ModOption option;
        option.name = name;
        if (!good_name(name)) {
            problem = "a name has other signs than letters, digits, _ and -";
        } else if (std::any_of(out.begin(), out.end(), [&](const ModOption &o) { return lower(o.name) == lower(name); })) {
            problem = name + " is there twice";
        } else if (out.size() == kMostOptions) {
            problem = "there are more than 32";
        } else if (const std::string wrong = read_option([&](std::string_view key) { return get("Setting " + name, key); }, out, option); !wrong.empty()) {
            problem = name + ": " + wrong;
        }
        if (!problem.empty()) return {};
        out.push_back(std::move(option));
    }
    return out;
}

std::string value_text(const ModOption &option, int value) {
    std::string digits = std::to_string(std::abs(static_cast<std::int64_t>(value)));
    if (option.decimals > 0) {
        const auto after = static_cast<std::size_t>(option.decimals);
        if (digits.size() <= after) digits.insert(0, after + 1 - digits.size(), '0');
        digits.insert(digits.size() - after, ".");
    }
    return (value < 0 ? "-" : "") + digits;
}

std::optional<int> read_value(const ModOption &option, std::string_view text) {
    const auto number = decimal(text);
    const auto value = number ? with_decimals(*number, option.decimals) : std::nullopt;
    return value && takes(option, *value) ? value : std::nullopt;
}

std::uint32_t value_bits(const ModOption &option, int value) {
    if (!option.real) return static_cast<std::uint32_t>(value);
    double real = value;
    for (int i = 0; i < option.decimals; ++i) real /= 10.0;
    return std::bit_cast<std::uint32_t>(static_cast<float>(real));
}

std::string option_line(const ModOption &option) {
    std::string choices;
    for (const std::string &c : option.choices) choices += (choices.empty() ? "" : ";") + c;
    std::string out = option.name;
    for (const int number : {static_cast<int>(option.type), option.real ? 1 : 0, option.live ? 1 : 0, option.decimals, option.value, option.min, option.max, option.step}) {
        out += '\t' + std::to_string(number);
    }
    for (const std::string &text : {option.shown_with, option.label, option.detail, option.unit, choices}) out += '\t' + text;
    return out;
}

std::optional<ModOption> read_option_line(std::string_view line) {
    const std::vector<std::string> fields = split(line, '\t');
    if (fields.size() != 14 || !good_name(fields[0])) return std::nullopt;
    int numbers[8];
    for (std::size_t i = 0; i < std::size(numbers); ++i) {
        const auto value = whole(fields[i + 1]);
        if (!value) return std::nullopt;
        numbers[i] = *value;
    }
    ModOption out;
    out.name = fields[0];
    if (numbers[0] < 0 || numbers[0] > static_cast<int>(ModOption::Type::Choice)) return std::nullopt;
    out.type = static_cast<ModOption::Type>(numbers[0]);
    out.real = numbers[1] != 0;
    out.live = numbers[2] != 0;
    out.decimals = numbers[3];
    out.value = numbers[4];
    out.min = numbers[5];
    out.max = numbers[6];
    out.step = numbers[7];
    out.shown_with = fields[9];
    out.label = fields[10];
    out.detail = fields[11];
    out.unit = fields[12];
    if (!fields[13].empty()) out.choices = split(fields[13], ';');
    const bool list = out.type == ModOption::Type::Choice;
    if (out.decimals < 0 || out.decimals > kMostDecimals || out.min >= out.max || out.step <= 0 || !takes(out, out.value)) return std::nullopt;
    if (list ? out.min != 0 || out.choices.size() != static_cast<std::size_t>(out.max) + 1 : !out.choices.empty()) return std::nullopt;
    return out;
}

namespace {
// Calls `found` with the bytes of each mark.
template <typename Blocks, typename Found>
void each_mark(Blocks &blocks, const Found &found) {
    for (auto &block : blocks) {
        for (std::size_t at = 0; at + kOptionsMarkSize <= block.bytes.size(); at += 4) {
            if (std::memcmp(block.bytes.data() + at, kOptionsMark.data(), kOptionsMark.size()) == 0) found(block.bytes.data() + at);
        }
    }
}
} // namespace

std::size_t count_marks(const std::vector<CodeBlock> &blocks) {
    std::size_t count = 0;
    each_mark(blocks, [&](const std::uint8_t *) { ++count; });
    return count;
}

bool fill_mark(std::vector<CodeBlock> &blocks, std::uint32_t address, std::uint32_t count) {
    if (count_marks(blocks) != 1) return false;
    each_mark(blocks, [&](std::uint8_t *mark) {
        for (int i = 0; i < 4; ++i) {
            mark[8 + i] = static_cast<std::uint8_t>(address >> (8 * i));
            mark[12 + i] = static_cast<std::uint8_t>(count >> (8 * i));
        }
    });
    return true;
}

} // namespace mhf::mhfu
