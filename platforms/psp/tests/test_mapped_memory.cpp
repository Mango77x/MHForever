// SPDX-License-Identifier: GPL-3.0-or-later
// The copy out of a mapped buffer: every byte, whatever the size and the addresses, and none past the end.
#include "mapped_memory.hpp"
#include "check.hpp"

#include <algorithm>
#include <vector>

int main() {
    std::vector<std::uint8_t> from(4096 + 64), to(4096 + 64);
    for (std::size_t i = 0; i < from.size(); ++i) from[i] = static_cast<std::uint8_t>(i * 31 + (i >> 8));
    for (const std::size_t bytes : {0u, 1u, 15u, 16u, 63u, 64u, 65u, 1920u, 4096u})
        for (const std::size_t in : {0u, 1u, 8u, 16u})
            for (const std::size_t out : {0u, 3u, 16u}) {
                std::fill(to.begin(), to.end(), std::uint8_t{0xA5});
                mhf::psp::copy_mapped(to.data() + out, from.data() + in, bytes);
                bool same = true;
                for (std::size_t i = 0; i < to.size(); ++i) {
                    const bool copied = i >= out && i < out + bytes;
                    same = same && to[i] == (copied ? from[i - out + in] : std::uint8_t{0xA5});
                }
                MHF_CHECK(same);
            }
    return mhf::test::finish("mapped memory");
}
