#include "active_texture_unit.hpp"

#include "check.hpp"

#include <vector>

int main() {
    mhf::psp::ActiveTextureUnit state;
    std::vector<unsigned> calls;
    const auto record = [&](unsigned unit) { calls.push_back(unit); };
    for (unsigned i = 0; i < 1000; ++i) state.select(0, record);
    for (unsigned unit : {1u, 2u, 2u, 1u, 0u}) state.select(unit, record);
    state = {};
    state.select(0, record);
    const std::vector<unsigned> expected{0, 1, 2, 1, 0, 0};
    MHF_CHECK(calls == expected);
    return mhf::test::finish("active texture unit");
}
