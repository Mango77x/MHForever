// Synthetic EU tables and an uncompressed ARC. No game data.
#include "wiki.hpp"
#include "check.hpp"

#include <algorithm>
#include <stdexcept>

using namespace mhf::mh3u::wiki;

namespace {
void put(Bytes &bytes, std::size_t offset, std::uint32_t value, unsigned size = 2) {
    for (unsigned i = 0; i < size; ++i) bytes.at(offset + i) = static_cast<std::uint8_t>(value >> (8 * i));
}

Bytes messages() {
    Bytes arc(12 + 80 * 6);
    put(arc, 0, 0x435241, 4);
    put(arc, 4, 0x10);
    put(arc, 6, 6);
    std::size_t entry = 12;
    for (const std::string table : {"Item00", "ItemDetail", "Skill_Type", "Skill_Type_Exp", "Skill", "Skill_Exp"}) {
        const auto name = "GUI\\font\\" + table + "_eng";
        std::copy(name.begin(), name.end(), arc.begin() + entry);
        std::string pool;
        const unsigned count = table.starts_with("Item") ? 1551 : 7;
        for (unsigned i = 0; i < count; ++i) {
            if (i >= 7 && i < 1533) {
                pool += '\0';
                continue;
            }
            const bool placeholder = (table == "Skill_Type_Exp" && i == 2) || (table == "Item00" && i == 6);
            pool += (placeholder ? "DUMMY" : table + std::to_string(i)) + '\0';
        }
        const auto start = arc.size();
        const auto size = static_cast<std::uint32_t>(pool.size());
        put(arc, entry + 64, kTypeText, 4);
        put(arc, entry + 68, 32 + size, 4);
        put(arc, entry + 72, 32 + size, 4);
        put(arc, entry + 76, static_cast<std::uint32_t>(start), 4);
        arc.resize(start + 32);
        put(arc, start, 0x444d47, 4);
        put(arc, start + 4, 0x10201, 4);
        put(arc, start + 16, count, 4);
        put(arc, start + 24, size, 4);
        arc.insert(arc.end(), pool.begin(), pool.end());
        entry += 80;
    }
    return arc;
}

std::string render(const Bytes &code) {
    Input input;
    input.code = code;
    input.file = [](const std::string &path) { return path == "/arc/ID/ID_lb_eng.arc" ? messages() : Bytes{}; };
    Source source(input, {{"en", "eng"}});
    Json json;
    write_items(json.begin_object(), source);
    return json.end_object().str();
}
} // namespace

int main() {
    Bytes code(0xae9e7c);
    const auto item = 0xa92a78 + 2 * 20;
    code[item] = 1;
    code[item + 1] = 4;
    put(code, item + 12, 70000, 4);
    put(code, item + 16, 37, 4);
    // Two negative thresholds give the same skill; the one nearest zero wins.
    put(code, 0xaa468c, 2);
    for (int i = 0; i < 2; ++i) {
        code[0xaa468e + i * 4] = static_cast<std::uint8_t>(-20 + 5 * i);
        put(code, 0xaa4690 + i * 4, 3);
    }
    put(code, 0xa92100, 2);
    put(code, 0xa92102, 4);
    code[0xa92108] = 2;
    code[0xa92109] = 255;
    for (int i = 0; i < 2; ++i) {
        put(code, 0xae885e + 24 * i, 4);
        put(code, 0xae8860 + 24 * i, 2 + i);
        put(code, 0xae8862 + 24 * i, 5);
    }
    // Combination list and ingredient group use opposite orders.
    put(code, 0xa91e2e, 3);
    put(code, 0xa91e30, 2);
    put(code, 0xa91ce2, 2);
    code[0xa91ce4] = 1;
    put(code, 0xa91762, 3);
    put(code, 0xa91764, 5);
    code[0xa9170e] = 82;
    put(code, 0xa91720, kCodeBase + 100, 4);
    code[100] = 2;
    code[0xa9174c] = 4;
    put(code, 0xaa22b8, 2);
    put(code, 0xaa22be, 3);
    put(code, 0xaa22c0, 7);
    put(code, 0xaa22c4, 4);
    code[0xaa22c8] = 1;
    put(code, 0xaa2750, 5);
    // Both EU messages change but the gameplay ID and its rarity stay put.
    code[0xa92a78 + 1096 * 20 + 1] = 6;
    const auto text = render(code);
    MHF_CHECK(text.find(R"("id":1096,"name":{"en":"Item001536"},"description":{"en":"ItemDetail1536"},"rarity":7)") != std::string::npos);
    MHF_CHECK(text.find(R"("id":1365,"name":{"en":"Item001550"})") != std::string::npos);
    MHF_CHECK(text.find("DUMMY") == std::string::npos);
    MHF_CHECK(text.find("Item002") != std::string::npos);
    MHF_CHECK(text.find("Item001\"") == std::string::npos);
    MHF_CHECK(text.find(R"("rarity":5)") != std::string::npos);
    MHF_CHECK(text.find(R"("type":2)") != std::string::npos);
    MHF_CHECK(text.find(R"("buy":70000,"sell":37)") != std::string::npos);
    MHF_CHECK(text.find(R"("points":-15,"skill":3)") != std::string::npos);
    MHF_CHECK(text.find(R"("points":-20)") == std::string::npos);
    MHF_CHECK(text.find("Skill_Exp3") != std::string::npos);
    MHF_CHECK(text.find(R"("item":4,"slots":2,"skills":[{"tree":2,"points":-1})") != std::string::npos);
    MHF_CHECK(text.find(R"("create":[[{"item":2,"quantity":5}],[{"item":3,"quantity":5}]])") != std::string::npos);
    MHF_CHECK(text.find(R"("number":1,"a":3,"b":2,"result":5,"rate":82,"min":2,"max":4)") != std::string::npos);
    MHF_CHECK(text.find(R"("id":"village","stock":[[2],[2,3]],"special":[4])") != std::string::npos);
    MHF_CHECK(text.find(R"("id":"merchant","stock":[[5])") != std::string::npos);
    code[0xa91ce5] = 255;
    try {
        render(code);
        MHF_CHECK(false);
    } catch (const std::runtime_error &) {
    }
    return mhf::test::finish("mh3u wiki items");
}
