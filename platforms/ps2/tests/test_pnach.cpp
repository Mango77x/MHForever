// Patches in PCSX2's format (tools/pnach.*): what is read from a file, and what each kind does to the console's memory.

#include "pnach.hpp"

#include "check.hpp"

#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace mhf::ps2;

struct Console {
    std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(0x200000);
    PatchedMemory patched{memory};

    [[nodiscard]] std::uint32_t word(std::uint32_t at) const {
        std::uint32_t v = 0;
        std::memcpy(&v, memory.data() + at, 4);
        return v;
    }
    void set(std::uint32_t at, std::uint32_t v) { std::memcpy(memory.data() + at, &v, 4); }
    void run(const std::string& text, bool start = false) {
        for (const PatchGroup& g : read_pnach(text)) patched.apply(g.patches, start);
    }
    // One frame of lines of `extended`, "address,data" each.
    void codes(const std::vector<std::string>& lines) {
        std::string text;
        for (const std::string& line : lines) text += "patch=1,EE," + line.substr(0, 8) + ",extended," + line.substr(9) + "\n";
        run(text);
    }
};

void test_reading() {
    const auto groups = read_pnach("\xEF\xBB\xBFgametitle=A game (SLPM-00000)\r\n"
                                   "patch=1,EE,00100000,word,1 // a comment\r\n"
                                   "// patch=1,EE,00100004,word,2\r\n"
                                   "[Cheats\\Long day]\r\n"
                                   "author=Someone\r\ndescription=Lasts longer\r\n"
                                   "patch = 0 , ee , 0x00100010 , SHORT , BEEF\r\n"
                                   "patch=2,EE,20100014,beword,78563412\r\n"
                                   "patch=1,IOP,00100000,word,1\r\n"
                                   "patch=1,EE,nothing,word,1\r\n"
                                   "patch=1,EE,00100000,bytes,123\r\n"
                                   "dpatch=0,2,1,0,0040F809,4,0200202D,0,00000000\r\n"
                                   "dpatch=0,2,1,0,0040F809\r\n"
                                   "[Nothing]\r\n"
                                   "gsaspectratio=16:9\r\n");
    MHF_CHECK((groups.size()) == (2u));
    MHF_CHECK(groups[0].name.empty() && groups[0].patches.size() == 1 && groups[0].unused == 0);
    MHF_CHECK(groups[0].patches[0].each_frame && !groups[0].patches[0].at_start);
    const PatchGroup& g = groups[1];
    MHF_CHECK(g.name == "Cheats\\Long day" && g.author == "Someone" && g.description == "Lasts longer");
    MHF_CHECK((g.patches.size()) == (2u));
    MHF_CHECK((g.patterns.size()) == (1u));
    MHF_CHECK((g.lines.size()) == (3u));
    MHF_CHECK((g.unused) == (4u));
    MHF_CHECK(g.patches[0].at_start && !g.patches[0].each_frame && g.patches[1].at_start && g.patches[1].each_frame);

    MHF_CHECK((pnach_crc_in_name("SLPM-66280_0123ABCD.pnach")) == (0x0123ABCDu));
    MHF_CHECK((pnach_crc_in_name("0123abcd.pnach")) == (0x0123ABCDu));
    MHF_CHECK((pnach_crc_in_name("0123ABCD - widescreen.pnach")) == (0x0123ABCDu));
    MHF_CHECK((pnach_crc_in_name("widescreen.pnach")) == (0u));
    const std::vector<std::uint8_t> program{1, 2, 3, 4, 0x10, 0x20, 0x30, 0x40, 9};
    MHF_CHECK((pnach_crc(program)) == (0x44332211u));
}

void test_plain() {
    Console c;
    c.run("patch=1,EE,00100000,byte,12\npatch=1,EE,00100002,short,3456\npatch=1,EE,20100004,word,789ABCDE\n"
          "patch=1,EE,00100008,double,1122334455667788\npatch=1,EE,00100010,beword,78563412\npatch=1,EE,00100014,bytes,48656C6C6F\n"
          "patch=0,EE,0010001C,word,1\npatch=2,EE,00100020,word,2\npatch=1,EE,00FFFFFE,word,1\n");
    MHF_CHECK((c.word(0x100000)) == (0x34560012u));
    MHF_CHECK((c.word(0x100004)) == (0x789ABCDEu));
    MHF_CHECK((c.word(0x100008)) == (0x55667788u));
    MHF_CHECK((c.word(0x10000C)) == (0x11223344u));
    MHF_CHECK((c.word(0x100010)) == (0x12345678u));
    MHF_CHECK(std::memcmp(&c.memory[0x100014], "Hello", 5) == 0);
    MHF_CHECK((c.word(0x10001C)) == (0u));
    MHF_CHECK((c.word(0x100020)) == (2u));
    MHF_CHECK((c.patched.take_changed().size()) == (9u)); // the words that became others, once
    c.run("patch=1,EE,20100004,word,789ABCDE\n");
    MHF_CHECK(c.patched.take_changed().empty());
    c.run("patch=0,EE,0010001C,word,1\npatch=1,EE,00100024,word,1\n", true);
    MHF_CHECK((c.word(0x10001C)) == (1u));
    MHF_CHECK((c.word(0x100024)) == (0u));
}

void test_codes() {
    Console c;
    c.codes({"00100000,000000AA", "10100002,0000BBCC", "20100004,DDEEFF00"});
    MHF_CHECK((c.word(0x100000)) == (0xBBCC00AAu));
    MHF_CHECK((c.word(0x100004)) == (0xDDEEFF00u));
    c.codes({"30000001,00100000", "30100003,00100000", "30200001,00100002", "30300002,00100002", "30400000,00100004", "00000100,00000000",
             "30500000,00100004", "00000001,00000000"});
    MHF_CHECK((c.word(0x100000)) == (0xBBCB00A8u));
    MHF_CHECK((c.word(0x100004)) == (0xDDEEFFFFu));
    c.codes({"40100010,00030002", "00000007,00000005"});
    MHF_CHECK(c.word(0x100010) == 7 && c.word(0x100018) == 12 && c.word(0x100020) == 17 && c.word(0x100014) == 0);
    c.codes({"50100010,00100030", "00000009,00000000"});
    MHF_CHECK(c.word(0x100030) == 7 && c.word(0x100038) == 12);

    c.set(0x100000, 0x100040); // a chain of pointers, as the documentation's example
    c.set(0x100044, 0x100080);
    c.set(0x100088, 0x100030);
    c.codes({"60100000,12345678", "00020003,00000004", "00000008,0000000C"});
    MHF_CHECK((c.word(0x10003C)) == (0x12345678u));
    c.codes({"60100000,000000EE", "00000001,00000008", "20100050,00000001"}); // one pointer; then another code
    MHF_CHECK(c.word(0x100048) == 0xEE && c.word(0x100050) == 1);
    c.codes({"60100000,000000DD", "00010002,00000004", "0000000C,00000000", "20100050,00000002"});
    MHF_CHECK(c.word(0x10008C) == 0xDD && c.word(0x100050) == 2);
    c.set(0x100000, 0);
    c.codes({"60100000,99999999", "00020001,00000004"});
    MHF_CHECK((c.word(4)) == (0u));

    c.set(0x100060, 0xF0F0F0F0);
    c.codes({"70100060,0000000F", "70100061,0020003C", "70100062,0050FFFF"});
    MHF_CHECK((c.word(0x100060)) == (0x0F0F30FFu));
}

void test_conditions() {
    const auto passes = [](const std::string& condition, std::uint32_t value) {
        Console c;
        c.set(0x100000, value);
        c.codes({condition, "20100010,00000001", "20100014,00000001"});
        MHF_CHECK((c.word(0x100014)) == (1u)); // only the next one depends on it
        return c.word(0x100010) == 1;
    };
    MHF_CHECK(passes("D0100000,00001234", 0x1234) && !passes("D0100000,00001234", 0x1235));
    MHF_CHECK(!passes("D0100000,00101234", 0x1234) && passes("D0100000,00101234", 0x1235));
    MHF_CHECK(passes("D0100000,00201234", 0x1233) && !passes("D0100000,00201234", 0x1234)); // memory < value
    MHF_CHECK(passes("D0100000,00301234", 0x1235) && !passes("D0100000,00301234", 0x1234));
    MHF_CHECK(passes("D0100000,00500004", 0x0006) && !passes("D0100000,00500004", 0x0003));
    MHF_CHECK(passes("D0100000,00010034", 0x1234) && !passes("D0100000,00010034", 0x1235)); // a byte
    MHF_CHECK(passes("E0011234,00100000", 0x1234) && !passes("E0011234,00100000", 0x1235));
    MHF_CHECK(passes("E1010034,10100000", 0x1235) && !passes("E1010034,10100000", 0x1234));

    Console c; // several commands, one of them of two lines
    c.codes({"D0100000,02000001", "40100010,00010001", "00000001,00000000", "20100014,00000001", "20100018,00000001"});
    MHF_CHECK(c.word(0x100010) == 0 && c.word(0x100014) == 0 && c.word(0x100018) == 1);
}

void test_patterns() {
    Console c;
    c.set(0x100100, 0x0040F809);
    c.set(0x100104, 0x0200202D);
    c.set(0x100200, 0x0040F809);
    const auto groups = read_pnach("dpatch=0,2,1,0,0040F809,4,0200202D,0,00000000\n");
    MHF_CHECK((groups.size()) == (1u));
    c.patched.apply(groups[0].patterns[0], 0x100000, 0x101000);
    MHF_CHECK(c.word(0x100100) == 0 && c.word(0x100104) == 0x0200202D && c.word(0x100200) == 0x0040F809);
    MHF_CHECK(c.patched.take_changed() == std::vector<std::uint32_t>{0x100100});
}

} // namespace

int main() {
    test_reading();
    test_plain();
    test_codes();
    test_conditions();
    test_patterns();
    return mhf::test::finish("ps2_pnach");
}
