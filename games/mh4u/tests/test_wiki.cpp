// Tests what the 4 Ultimate wiki reads its tables through (source.hpp, json.hpp) with synthetic files laid out as the
// game's (no game data).

#include "source.hpp"
#include "wiki.hpp"

#include "check.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace mhf::mh4u::wiki;

namespace {

void put16(Bytes &v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>(x));
    v.push_back(static_cast<std::uint8_t>(x >> 8));
}
void put32(Bytes &v, std::uint32_t x) {
    put16(v, x & 0xFFFF);
    put16(v, x >> 16);
}
void set32(Bytes &v, std::size_t o, std::uint32_t x) {
    for (std::size_t i = 0; i < 4; ++i) v[o + i] = static_cast<std::uint8_t>(x >> (8 * i));
}

template <class F> bool throws(F &&f) {
    try {
        f();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

struct Command {
    std::uint32_t code, argument;
};
constexpr std::uint32_t kAppend = 1, kColour = 5, kEnd = 22;

// A text resource: the messages (each its first command), the commands and the texts (UTF-16).
Bytes make_text(const std::vector<std::uint32_t> &messages, const std::vector<Command> &commands,
                const std::vector<std::u16string> &texts) {
    constexpr std::size_t kHeader = 36;
    const std::size_t message_table = kHeader, command_table = message_table + messages.size() * 8,
                      text_table = command_table + commands.size() * 16, strings = text_table + texts.size() * 12;
    Bytes out = {'l', 'm', 'd', 0};
    for (const std::size_t x : {std::size_t{1}, messages.size(), commands.size(), texts.size(), message_table, command_table,
                                text_table, strings})
        put32(out, static_cast<std::uint32_t>(x));
    for (const std::uint32_t first : messages) {
        put32(out, 0x1234);
        put32(out, first | 0xABC00000); // the high bits are something else
    }
    for (const Command &c : commands) {
        put32(out, c.code);
        put32(out, c.argument);
        put32(out, 0);
        put32(out, 0);
    }
    std::size_t at = strings;
    for (const auto &t : texts) {
        put32(out, static_cast<std::uint32_t>(at));
        put32(out, static_cast<std::uint32_t>(t.size()));
        put32(out, static_cast<std::uint32_t>(t.size()));
        at += t.size() * 2;
    }
    for (const auto &t : texts)
        for (const char16_t c : t) put16(out, c);
    return out;
}

// One message per text.
Bytes make_plain_text(const std::vector<std::u16string> &texts) {
    std::vector<std::uint32_t> messages;
    std::vector<Command> commands;
    for (std::uint32_t i = 0; i < texts.size(); ++i) {
        messages.push_back(static_cast<std::uint32_t>(commands.size()));
        commands.push_back({kAppend, i});
        commands.push_back({kEnd, 0});
    }
    return make_text(messages, commands, texts);
}

struct Resource {
    std::string name;
    std::uint32_t type;
    Bytes packed;
    std::uint32_t size; // inflated
};

Bytes make_archive(const std::vector<Resource> &resources) {
    Bytes out = {'A', 'R', 'C', 0};
    put16(out, 0x13);
    put16(out, static_cast<std::uint32_t>(resources.size()));
    put32(out, 0);
    std::size_t at = 12 + resources.size() * 80;
    for (const Resource &r : resources) {
        for (std::size_t n = 0; n < 64; ++n) out.push_back(n < r.name.size() ? static_cast<std::uint8_t>(r.name[n]) : std::uint8_t{0});
        put32(out, r.type);
        put32(out, static_cast<std::uint32_t>(r.packed.size()));
        put32(out, r.size | 0x40000000); // a flag
        put32(out, static_cast<std::uint32_t>(at));
        at += r.packed.size();
    }
    for (const Resource &r : resources) out.insert(out.end(), r.packed.begin(), r.packed.end());
    return out;
}

void test_text() {
    // Two texts with a colour between them; the messages in another order than the texts; the last one without an end.
    const std::vector<Command> commands = {{kAppend, 2}, {kEnd, 0}, {kAppend, 0}, {kColour, 1}, {kAppend, 1}, {kEnd, 0}, {kAppend, 1}, {kAppend, 2}};
    const std::vector<std::u16string> texts = {u"Sharp ", u"blade", u"Herb"};
    const Bytes file = make_text({2, 0, 6}, commands, texts);
    const auto strings = parse_text(file);
    MHF_CHECK((strings == std::vector<std::string>{"Sharp blade", "Herb", "bladeHerb"}));
    // A message whose first command is past the table has nothing.
    MHF_CHECK(parse_text(make_text({9}, commands, texts)) == std::vector<std::string>{""});
    MHF_CHECK(throws([&] { (void)parse_text(make_text({0}, {{kAppend, 3}, {kEnd, 0}}, texts)); }));
    // UTF-16: two and three bytes, a surrogate pair, and a surrogate alone.
    const auto wide = parse_text(make_plain_text({u"\u00E9\u25CE", u"\U0001F409", std::u16string{u'a', char16_t{0xD83D}}}));
    MHF_CHECK((wide == std::vector<std::string>{"\xC3\xA9\xE2\x97\x8E", "\xF0\x9F\x90\x89", "a\xEF\xBF\xBD"}));
    // Cut anywhere, it says so rather than reading past the end.
    bool all = true;
    for (std::size_t n = 0; n < file.size(); ++n) all = all && throws([&] { (void)parse_text(std::span(file).first(n)); });
    MHF_CHECK(all);
    Bytes other = file;
    other[0] = 'x';
    MHF_CHECK(throws([&] { (void)parse_text(other); }));
    Bytes huge = file; // counts that would wrap around
    set32(huge, 8, 0xFFFFFFFF);
    MHF_CHECK(throws([&] { (void)parse_text(huge); }));
}

void test_archive() {
    const Bytes archive = make_archive({{"a\\one", 7, {1, 2, 3}, 3}, {"a\\two", 8, {4}, 5}});
    const auto entries = list_archive(archive);
    MHF_CHECK(entries.size() == 2 && entries[0].name == "a\\one" && entries[0].type == 7 && entries[0].size == 3);
    MHF_CHECK(entries.size() == 2 && entries[1].packed == 1 && entries[1].size == 5 && archive[entries[1].offset] == 4);
    MHF_CHECK(throws([&] { (void)list_archive(std::span(archive).first(archive.size() - 1)); }));
    MHF_CHECK(throws([&] { (void)list_archive(std::span(archive).first(100)); }));
    MHF_CHECK(throws([] { (void)list_archive(Bytes{'A', 'R'}); }));
}

void test_source() {
    const auto texts = [](const char *folder, std::u16string name) {
        const Bytes file = make_plain_text({u"-", std::move(name)});
        return make_archive({{std::string(folder) + "\\msg\\itemName_" + folder, kTypeText, file, static_cast<std::uint32_t>(file.size())}});
    };
    const Bytes english = texts("eng", u"Potion  \n"), french = texts("fre", u"Potion fr");
    const Bytes packed = make_archive({{"icons", kTypeTexture, {9}, 4}, {"damaged", kTypeTexture, {8}, 4}});
    const Bytes code = {1, 2, 3, 4};
    int reads = 0;
    Input input;
    input.code = code;
    input.file = [&](const std::string &path) {
        ++reads;
        return path == "/eng/data/core.arc" ? english : path == "/fre/data/core.arc" ? french : path == "/packed.arc" ? packed : Bytes{};
    };
    input.inflate = [](std::span<const std::uint8_t> data, std::size_t size) { return data[0] == 9 ? Bytes(size, 5) : Bytes{}; };
    Source source(input, {{"en", "eng"}, {"fr", "fre"}, {"de", "ger"}});
    // In the languages the copy has, cleaned, and each archive read once.
    const std::map<std::string, std::string> potion = {{"en", "Potion"}, {"fr", "Potion fr"}};
    MHF_CHECK(source.string("core", "msg\\itemName", 1) == potion);
    MHF_CHECK(source.string("core", "msg\\itemName", 1) == potion && reads == 3);
    MHF_CHECK(source.string("core", "msg\\itemName", 2).empty() && source.string("core", "msg\\other", 0).empty());
    MHF_CHECK(source.archive("/none.arc").empty() && source.archive("/packed.arc").size() == 2);
    MHF_CHECK((source.resource("/packed.arc", "icons", kTypeTexture) == Bytes{5, 5, 5, 5}));
    MHF_CHECK(source.resource("/packed.arc", "icons", kTypeText).empty());
    MHF_CHECK(throws([&] { (void)source.resource("/packed.arc", "damaged", kTypeTexture); }));
    // The executable, by guest address.
    MHF_CHECK(source.code(kCodeBase + 1, 3)[0] == 2 && source.code(kCodeBase + 4, 0).empty());
    MHF_CHECK(throws([&] { (void)source.code(kCodeBase + 1, 4); }) && throws([&] { (void)source.code(kCodeBase - 1, 1); }));
    MHF_CHECK(throws([&] { Source nothing(input, {}); }));
}

void test_strings() {
    MHF_CHECK(clean_text("Two\nlines \r\n") == "Two\nlines" && clean_text("a\n\xE3\x80\x80\n") == "a" && clean_text(" ").empty());
    const auto encoded = [](std::string_view text) { return base64(Bytes(text.begin(), text.end())); };
    MHF_CHECK(encoded("").empty() && encoded("f") == "Zg==" && encoded("fo") == "Zm8=" && encoded("foo") == "Zm9v" && encoded("foob") == "Zm9vYg==");
    MHF_CHECK((base64(Bytes{0xFB, 0xFF, 0xFE}) == "+//+"));
}

void test_json() {
    Json json;
    json.begin_object().value("schema", 1).value("text", "a\"b\\c\nd\x01").value("half", 0.5).value("yes", true).null("none");
    json.begin_array("list").item(1).item(-2).begin_object().end_object().begin_array().end_array().end_array();
    json.text("name", {{"en", "Potion"}, {"fr", "Potion"}}).end_object();
    MHF_CHECK(json.str() == "{\"schema\":1,\"text\":\"a\\\"b\\\\c\\nd\\u0001\",\"half\":0.5,\"yes\":true,\"none\":null,"
                            "\"list\":[1,-2,{},[]],\"name\":{\"en\":\"Potion\",\"fr\":\"Potion\"}}");
}

} // namespace

int main() {
    test_text();
    test_archive();
    test_source();
    test_strings();
    test_json();
    MHF_CHECK(!extract(Input{}, 0x1000)); // a release that is not mapped
    return mhf::test::finish("mh4u wiki");
}
