#pragma once

// The arithmetic of --send-all-to-box, apart from the game: which stacks of the results screen go, and what stays.

#include <cstddef>
#include <cstdint>
#include <span>

namespace mhf::mhfu {

struct ResultStack {
    std::uint16_t item = 0; // 0: an empty slot
    std::int16_t count = 0;
    bool operator==(const ResultStack &) const = default;
};

struct SendAllResult {
    std::size_t sent = 0; // stacks of which something went
    std::size_t left = 0; // stacks still on the screen, whole or in part
};

// The most of an item the game's routine takes at once: it drops what is over.
inline constexpr int kBoxStack = 99;

// Gives each stack to `add` (item, count), which answers how many did not fit, and leaves those on the screen.
template <class Add>
SendAllResult send_all(std::span<ResultStack> stacks, Add &&add) {
    SendAllResult r;
    for (ResultStack &s : stacks) {
        if (s.item == 0) continue;
        if (s.count > 0 && s.count <= kBoxStack) {
            const auto count = static_cast<std::uint32_t>(s.count);
            const std::uint32_t rest = add(s.item, static_cast<std::uint16_t>(count));
            if (rest < count) {
                ++r.sent;
                s = rest == 0 ? ResultStack{} : ResultStack{s.item, static_cast<std::int16_t>(rest)};
            }
        }
        if (s.item != 0) ++r.left;
    }
    return r;
}

} // namespace mhf::mhfu
