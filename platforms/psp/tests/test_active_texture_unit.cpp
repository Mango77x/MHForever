#include "../frontend/active_texture_unit.hpp"

#include <vector>

int main() {
    mhf::psp::ActiveTextureUnit state;
    std::vector<unsigned> calls;
    const auto record = [&](unsigned unit) { calls.push_back(unit); };
    for (unsigned i = 0; i < 1000; ++i) state.select(0, record);
    for (unsigned unit : {1u, 2u, 2u, 1u, 0u}) state.select(unit, record);
    state = {};
    state.select(0, record);
    return calls == std::vector<unsigned>{0, 1, 2, 1, 0, 0} ? 0 : 1;
}
