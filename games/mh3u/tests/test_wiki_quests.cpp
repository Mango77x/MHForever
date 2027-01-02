// Synthetic QTDS records, archives and executable tables only.
#include "wiki.hpp"
#include "check.hpp"

#include <algorithm>
#include <stdexcept>

using namespace mhf::mh3u::wiki;

namespace {
void put(Bytes &v, std::size_t at, unsigned n, unsigned width = 4) {
    for (unsigned i = 0; i < width; ++i) v.at(at + i) = static_cast<std::uint8_t>(n >> (8 * i));
}

Bytes archive(std::string_view name, unsigned type, const Bytes &data) {
    Bytes file{'A', 'R', 'C', 0, 16, 0, 1, 0};
    file.resize(92);
    std::copy(name.begin(), name.end(), file.begin() + 12);
    put(file, 76, type);
    put(file, 80, static_cast<unsigned>(data.size()));
    put(file, 84, static_cast<unsigned>(data.size()));
    put(file, 88, 92);
    file.insert(file.end(), data.begin(), data.end());
    return file;
}

Bytes quest() {
    Bytes q{'Q', 'T', 'D', 'S', 5, 0, 0, 0};
    auto texts = [&q](char field) {
        for (char lang : std::string_view("EFGIS")) q.insert(q.end(), {2, 0, 0, 0,
            static_cast<std::uint8_t>(field), static_cast<std::uint8_t>(lang)});
    };
    texts('N');
    q.insert(q.end(), {0x78, 0x05});
    texts('G');
    q.insert(q.end(), {4, 3});
    q.resize(q.size() + 20);
    q.insert(q.end(), {42, 0});
    texts('F');
    q.resize(q.size() + 6);
    texts('C');
    texts('D');
    const auto at = q.size();
    q.resize(at + 442);
    q[at + 10] = q[at + 21] = 1;
    q[at + 71] = 7; q[at + 73] = 2;
    q[at + 79] = 8; q[at + 81] = 1; q[at + 82] = 100;
    put(q, at + 327, 90);
    put(q, at + 331, 987);
    q[at + 405] = 1; q[at + 409] = 1; q[at + 411] = 2;
    return q;
}
} // namespace

int main() {
    auto q = quest();
    Input input;
    Bytes code(0xb30000);
    input.code = code;
    code[0xaa338c] = 1;
    code[0xaa338e] = 2;
    put(code, 0xb21d9c, kCodeBase + 0x100);
    put(code, 0x100, 4);
    put(code, 0xb1f620, kCodeBase + 0x200);
    put(code, 0x200, 100 | (123 << 16));
    put(code, 0x204, 0xffff);
    put(code, 0xa0544c, 1, 2);
    put(code, 0xa054f8, 3, 2);
    put(code, 0xb21fa0, kCodeBase + 0x300);
    put(code, 0x300, 234 | (3 << 16) | (100 << 24));
    put(code, 0xb17a1c, kCodeBase + 0x400);
    put(code, 0x404, kCodeBase + 0x200);
    input.file = [&](const std::string &path) {
        if (path == "/arc/quest/eu/quest00.arc") return archive("quest\\eu\\q_01400", 0x1bbfd18e, q);
        if (path == "/arc/ID/ID_stmenu_eng.arc") {
            Bytes names{'G', 'M', 'D', 0, 1, 2, 1, 0};
            names.resize(32);
            names.insert(names.end(), {0, 'T', 'o', 'y', 0});
            put(names, 16, 2);
            put(names, 24, 5);
            return archive("GUI\\font\\Monster_eng", kTypeText, names);
        }
        if (path == "/arc/enemy/em001.arc") {
            Bytes status(0xA0 + 0x10 + 0x20 + 0x10 + 80);
            put(status, 0xB0, 1); // the second table has an entry
            const Bytes part{90, 80, 70, 40, 0, 0, 10, 0, 100, 100};
            std::copy(part.begin(), part.end(), status.begin() + 0xE0);
            return archive("enemy\\em001\\em_status00", kTypeEnemyStatus, status);
        }
        return Bytes{};
    };
    auto run = [&] {
        Source source(input);
        Json json;
        json.begin_object();
        write_quests(json, source);
        return json.end_object().str();
    };
    const auto out = run();
    MHF_CHECK(out.find(R"("id":1400)") != std::string::npos);
    MHF_CHECK(out.find(R"("es":{"name":"NS","goal":"GS")") != std::string::npos);
    MHF_CHECK(out.find(R"("fee":90,"reward":987,"minutes":42,"map":3)") != std::string::npos);
    MHF_CHECK(out.find(R"("target":{"kind":"monster","id":1,"count":2})") != std::string::npos);
    MHF_CHECK(out.find(R"("monsters":[1])") != std::string::npos);
    MHF_CHECK(out.find("[7,100,2],[8,100,1]") != std::string::npos);
    MHF_CHECK(out.find(R"("name":{"en":"Toy"})") != std::string::npos);
    MHF_CHECK(out.find(R"("carve":[[[123,100]],null,null])") != std::string::npos);
    MHF_CHECK(out.find(R"("capture":true,"lists":[[[234,100,3]],null,null])") != std::string::npos);
    MHF_CHECK(out.find(R"("items":[123])") != std::string::npos);
    MHF_CHECK(out.find(R"("weakness":["fire"])") != std::string::npos);
    code[0x200] = 101;
    try {
        run();
        MHF_CHECK(false);
    } catch (const std::runtime_error &) {}
    code[0x200] = 100;
    q.pop_back();
    try {
        run();
        MHF_CHECK(false);
    } catch (const std::runtime_error &) {}
    return mhf::test::finish("mh3u wiki quests");
}