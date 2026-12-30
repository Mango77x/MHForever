#pragma once

#include <cstdint>
#include <functional>
#include <map>

namespace mhf::mh4u::wiki {

// Runs a static initialiser that builds a table of colours (4 Ultimate's and 3 Ultimate's are not in the executable's
// data): straight-line ARM code of moves, logic and stores, with loads of its literal pool. Anything else throws
// std::runtime_error. `word` reads the executable. Gives the words it stores, by address.
std::map<std::uint32_t, std::uint32_t> run_initialiser(const std::function<std::uint32_t(std::uint32_t)> &word, std::uint32_t begin,
                                                       std::uint32_t end);

} // namespace mhf::mh4u::wiki
