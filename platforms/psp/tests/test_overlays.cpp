// Which overlay's code answers at an address (Runtime::add_overlay, activate_overlay, lookup), on synthetic programs.
#include "mhf/psp/runtime.hpp"
#include "check.hpp"

#include <array>

namespace {

using mhf::psp::Context;
using mhf::psp::FunctionEntry;
using mhf::psp::Program;
using mhf::psp::Runtime;

void main_function(Runtime &, Context &) {}
void lobby_function(Runtime &, Context &) {}
void lobby_far_function(Runtime &, Context &) {}
void quest_function(Runtime &, Context &) {}
void monster_function(Runtime &, Context &) {}

} // namespace

int main() {
    Runtime rt{{}};
    const std::array<FunctionEntry, 1> main_table{{{0x08804000u, main_function}}};
    const Program main_program{"main", 0, 0, main_table, {}, 0x08804000u, 0x08900000u, -1, {}};
    rt.add_program(main_program);

    // As in Portable 3rd: the lobby's overlay starts where the quest's does, but reaches into the monsters' memory.
    const std::array<FunctionEntry, 2> lobby_table{{{0x09C58000u, lobby_function}, {0x09DC0000u, lobby_far_function}}};
    const std::array<FunctionEntry, 1> quest_table{{{0x09C58000u, quest_function}}};
    const std::array<FunctionEntry, 1> monster_table{{{0x09DC0000u, monster_function}}};
    const Program lobby{"lobby", 0, 0, lobby_table, {}, 0x09C57CC0u, 0x09DCC400u, 1, {}};
    const Program quest{"quest", 0, 0, quest_table, {}, 0x09C57CC0u, 0x09DA9000u, 2, {}};
    const Program monster{"monster", 0, 0, monster_table, {}, 0x09DB3DC0u, 0x09DE0000u, 3, {}};
    for (const Program *p : {&lobby, &quest, &monster}) rt.add_overlay(*p);

    // Nothing loaded: only the executable's functions.
    MHF_CHECK(rt.lookup(0x08804000u) == main_function);
    MHF_CHECK(rt.lookup(0x09C58000u) == nullptr);
    MHF_CHECK(!rt.activate_overlay(99));

    MHF_CHECK(rt.activate_overlay(1));
    MHF_CHECK(rt.lookup(0x09C58000u) == lobby_function);
    MHF_CHECK(rt.lookup(0x09DC0000u) == lobby_far_function);

    // The quest's overlay replaces the lobby's, and a monster's stands next to it.
    MHF_CHECK(rt.activate_overlay(2));
    MHF_CHECK(rt.lookup(0x09C58000u) == quest_function);
    MHF_CHECK(rt.lookup(0x09DC0000u) == nullptr);
    MHF_CHECK(rt.activate_overlay(3));
    MHF_CHECK(rt.lookup(0x09C58000u) == quest_function);
    MHF_CHECK(rt.lookup(0x09DC0000u) == monster_function);
    MHF_CHECK(rt.active_overlay_at(0x09DB0000u) == nullptr);

    // Back to the lobby: both are gone.
    MHF_CHECK(rt.activate_overlay(1));
    MHF_CHECK(rt.lookup(0x09C58000u) == lobby_function);
    MHF_CHECK(rt.lookup(0x09DC0000u) == lobby_far_function);
    MHF_CHECK(rt.lookup(0x08804000u) == main_function);
    return mhf::test::finish("test_overlays");
}
