// The Circle Pad Pro's two settings (circle_pad_pro.hpp), over made-up memory laid out as the game's.

#include "../circle_pad_pro.hpp"

#include "check.hpp"

#include <cstdint>

using namespace mhf;
using mh4u::CirclePadPro;

namespace {

constexpr std::uint32_t kSave = 0x08000000, kPad = 0x08010000, kControl = 0x08020000;

void test_release(const mh4u::Addresses& at) {
    ctr::GuestMemory memory;
    memory.map(0x08000000, 0x30000, true, "heap");
    memory.map(0x00f00000, 0x200000, true, "data");
    const CirclePadPro stick;
    const auto answer = [&] { return memory.read32(kSave + CirclePadPro::kAnswer); };
    const auto option = [&] { return memory.read8(kControl + CirclePadPro::kOption); };

    stick.apply(memory, at); // before the game makes its objects
    memory.write32(at.save, kSave);
    memory.write32(at.pad, kPad);
    memory.write32(at.game_control, kControl);

    // Not asked yet, or answered no: the title connects it without asking.
    stick.apply(memory, at);
    MHF_CHECK(answer() == 2);
    memory.write32(kSave + CirclePadPro::kAnswer, 1);
    stick.apply(memory, at);
    MHF_CHECK(answer() == 2);

    // A hunter's option waits for the connection, and nothing beside it changes.
    MHF_CHECK(option() == 0);
    memory.write8(kPad + CirclePadPro::kConnected, 1);
    stick.apply(memory, at); // turned off a moment ago: still connected, no longer wanted
    MHF_CHECK(option() == 0);
    memory.write32(kPad + CirclePadPro::kWanted, CirclePadPro::kWantedBit);
    stick.apply(memory, at);
    MHF_CHECK(memory.read32(kControl + 0x7c) == 0x00000100);
}

} // namespace

int main() {
    for (const auto* at : {&mh4u::kEurope10, &mh4u::kEurope11, &mh4u::kNorthAmerica10, &mh4u::kNorthAmerica11, &mh4u::kJapanRev1}) {
        test_release(*at);
    }
    ctr::GuestMemory nothing; // no memory there: it does nothing
    CirclePadPro{}.apply(nothing, mh4u::kEurope11);
    return mhf::test::finish("mh4u circle pad pro");
}
