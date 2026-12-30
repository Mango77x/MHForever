// Tests the 3 Ultimate wiki's equipment with synthetic tables laid out as the game's (no game data).

#include "wiki.hpp"

#include "check.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace mhf::mh3u::wiki;

namespace {

void put16(Bytes &v, std::size_t o, std::uint32_t x) {
    v.at(o) = static_cast<std::uint8_t>(x);
    v.at(o + 1) = static_cast<std::uint8_t>(x >> 8);
}
void put32(Bytes &v, std::size_t o, std::uint32_t x) {
    put16(v, o, x & 0xFFFF);
    put16(v, o + 2, x >> 16);
}
void put(Bytes &v, std::size_t o, std::initializer_list<int> bytes) {
    for (const int b : bytes) v.at(o++) = static_cast<std::uint8_t>(b);
}

Bytes messages(const std::vector<std::string> &strings) {
    Bytes out(32);
    put(out, 0, {'G', 'M', 'D', 0, 1, 2, 1});
    put32(out, 16, static_cast<unsigned>(strings.size()));
    for (const auto &s : strings) {
        out.insert(out.end(), s.begin(), s.end());
        out.push_back(0);
    }
    put32(out, 24, static_cast<unsigned>(out.size() - 32));
    return out;
}

struct Resource {
    std::string name;
    std::uint32_t type;
    Bytes bytes;
};

Bytes make_archive(const std::vector<Resource> &resources) {
    Bytes out(12 + resources.size() * 80);
    put(out, 0, {'A', 'R', 'C', 0, 0x10, 0});
    put16(out, 6, static_cast<std::uint32_t>(resources.size()));
    for (std::size_t i = 0; i < resources.size(); ++i) {
        const auto &r = resources[i];
        const std::size_t entry = 12 + 80 * i;
        for (std::size_t c = 0; c < r.name.size(); ++c) out[entry + c] = static_cast<std::uint8_t>(r.name[c]);
        put32(out, entry + 64, r.type);
        put32(out, entry + 68, static_cast<std::uint32_t>(r.bytes.size()));
        put32(out, entry + 72, static_cast<std::uint32_t>(r.bytes.size()));
        put32(out, entry + 76, static_cast<std::uint32_t>(out.size()));
        out.insert(out.end(), r.bytes.begin(), r.bytes.end());
    }
    return out;
}

std::string render(const Bytes &code) {
    Input input;
    input.code = code;
    input.file = [](const std::string &path) {
        if (path != "/arc/ID/msg/ID_equipmsg_08_eng.arc") return Bytes{};
        std::vector<std::string> names(137, "DUMMY");
        names[1] = "One";
        names[2] = "Two";
        names[136] = "Alternate";
        return make_archive({{"GUI\\font\\Lsword_eng", kTypeText, messages(names)},
                             {"GUI\\font\\Helm_eng", kTypeText, messages({"", "Hat"})}});
    };
    Source source(input);
    Json json;
    json.begin_object();
    write_equipment(json, source);
    return json.end_object().str();
}

} // namespace

int main() {
    Bytes code(0xB07000);
    put32(code, 0xBA353C - kCodeBase, kCodeBase + 100);
    put32(code, 0xBA2BF8 - kCodeBase, 250);
    put32(code, 0xC06BB4 - kCodeBase, kCodeBase + 5000);
    put32(code, 0xC06B64 - kCodeBase, kCodeBase + 10000);
    put32(code, 0xBC0048 - kCodeBase, kCodeBase + 12000);
    put32(code, 0xC06B5C - kCodeBase, kCodeBase + 22000);
    for (unsigned i = 0; i < 7; ++i) put32(code, 0xBA3C50 - kCodeBase + i * 4, 60 * (i + 1));
    put(code, 128 + 10, {50, 0, 1, 246, 2, 249});
    put(code, 5000 + 28 + 16, {2, 0, 3});
    put(code, 5000 + 56, {18, 0, 4});
    put(code, 10000, {0, 0, 1, 0, 22, 0, 7});
    put16(code, 10020, 1);
    put16(code, 10026, 65535);
    put(code, 12024, {11, 0, 0, 0, 0, 0, 9, 3, 252, 1, 0, 0, 2, 3, 12, 254});
    put16(code, 22002, 65535);
    const auto json = render(code);
    const auto has = [&](std::string_view s) { return json.find(s) != std::string::npos; };
    MHF_CHECK(has(R"("attack":125)"));
    MHF_CHECK(has(R"("affinity":-10)"));
    MHF_CHECK(has(R"("value":70,"awaken":true)"));
    MHF_CHECK(has(R"("upgradeInto":[2])") && has(R"("upgradeFrom":[1])"));
    MHF_CHECK(has(R"("upgradeMaterials":[{"item":18,"quantity":4}])"));
    MHF_CHECK(has(R"("create":[[{"item":22,"quantity":7}]])"));
    MHF_CHECK(!has("DUMMY"));
    MHF_CHECK(has("Alternate") && has("w0-133"));
    MHF_CHECK(has(R"("bar":[60,60,30,0,0,0,0])"));
    MHF_CHECK(has(R"("barPlus1":[60,60,60,20,0,0,0])"));
    MHF_CHECK(has(R"("uid":"head-1")") && has(R"("tree":12,"points":-2)"));
    MHF_CHECK(has(R"("male":true,"female":false,"blademaster":false,"gunner":true)"));
    MHF_CHECK(has(R"("fire":-4)"));
    put32(code, 0xC06BB4 - kCodeBase, 0);
    bool rejected = false;
    try {
        render(code);
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    MHF_CHECK(rejected);
    return mhf::test::finish("mh3u wiki equipment");
}
