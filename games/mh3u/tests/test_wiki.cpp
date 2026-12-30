// Synthetic ARC and GMD fixtures only.
#include "../wiki/wiki.hpp"
#include "../addresses.hpp"
#include "check.hpp"

#include <algorithm>
#include <stdexcept>

using namespace mhf::mh3u::wiki;

namespace {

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

Bytes messages() {
    Bytes file{'G', 'M', 'D', 0, 1, 2, 1, 0};
    file.resize(40);
    file.insert(file.end(), {0, 'A', 0xc3, 0xa9, ' ', '\n', 0});
    set32(file, 16, 2);
    set32(file, 24, 7);
    return file;
}

Bytes archive(bool compressed) {
    Bytes file{'A', 'R', 'C', 0, 0x10, 0, 1, 0};
    file.resize(92);
    const std::string name = "dir\\table_eng";
    std::copy(name.begin(), name.end(), file.begin() + 12);
    const Bytes data = messages();
    set32(file, 76, 0x242bb29a);
    set32(file, 80, compressed ? 1 : static_cast<unsigned>(data.size()));
    set32(file, 84, 0x40000000 | static_cast<unsigned>(data.size()));
    set32(file, 88, 92);
    if (compressed) file.push_back(7);
    else file.insert(file.end(), data.begin(), data.end());
    return file;
}

void test_text() {
    auto file = messages();
    const auto strings = parse_text(file);
    MHF_CHECK(strings.size() == 2 && strings[0].empty() && strings[1] == "A\xc3\xa9 \n");
    MHF_CHECK(clean_text("<COLO 05>A</COLO> <COL FFFFFF>B</COL> \n") == "A B");
    MHF_CHECK(clean_text("<SUBS 0> < 1") == "<SUBS 0> < 1");
    file.back() = 'x';
    MHF_CHECK(throws([&] { parse_text(file); }));
    file = messages();
    set32(file, 16, 1);
    MHF_CHECK(throws([&] { parse_text(file); }));
    set32(file, 24, 0xffffffff);
    MHF_CHECK(throws([&] { parse_text(file); }));
    file.resize(20);
    MHF_CHECK(throws([&] { parse_text(file); }));
}

void test_archive() {
    auto file = archive(false);
    const auto entries = list_archive(file);
    MHF_CHECK(entries.size() == 1 && entries[0].type == kTypeText && entries[0].size == messages().size());
    file[4] = 0x13;
    MHF_CHECK(throws([&] { list_archive(file); }));
    file[4] = 0x10;
    file.pop_back();
    MHF_CHECK(throws([&] { list_archive(file); }));
    file.resize(91);
    MHF_CHECK(throws([&] { list_archive(file); }));
}

void test_source() {
    const Bytes code{7, 8};
    Input input;
    input.code = code;
    int reads = 0;
    input.file = [&](const std::string &path) {
        ++reads;
        if (path == "/a_eng.arc") return archive(false);
        if (path == "/b.arc") return archive(true);
        return Bytes{};
    };
    input.inflate = [](std::span<const std::uint8_t> data, std::size_t n) {
        return data.size() == 1 && data.front() == 7 && n == messages().size() ? messages() : Bytes{};
    };
    Source source(input);
    MHF_CHECK(source.languages().size() == 5);
    MHF_CHECK(source.code(kCodeBase + 1, 1).front() == 8);
    MHF_CHECK(throws([&] { (void)source.code(kCodeBase - 1, 1); }));
    MHF_CHECK(throws([&] { (void)source.code(kCodeBase + 1, 2); }));
    const auto names = source.string("/a", "dir\\table", 1);
    MHF_CHECK(names.size() == 1 && names.at("en") == "A\xc3\xa9");
    MHF_CHECK(source.string("/a", "dir\\table", 2).empty());
    MHF_CHECK(source.string("/b.arc", "dir\\table", 1) == names);
    MHF_CHECK(source.resource("/b.arc", "dir\\table_eng", 0).empty());
    MHF_CHECK(reads == 6);
    input.inflate = {};
    MHF_CHECK(throws([&] { (void)Source(input).text("/b.arc", "dir\\table"); }));
}

} // namespace

int main() {
    test_text();
    test_archive();
    test_source();
    Input input;
    input.disc_id = "CTR-P-AMHE";
    MHF_CHECK(!mhf::mh3u::wiki::extract(input, mhf::mh3u::kCartridge.text_size));
    input.disc_id = "CTR-P-AMHP";
    MHF_CHECK(!mhf::mh3u::wiki::extract(input, 0));
    return mhf::test::finish("mh3u wiki");
}
