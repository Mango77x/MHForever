#include "initialiser.hpp"

#include <array>
#include <stdexcept>
#include <string>

namespace mhf::mh4u::wiki {
namespace {
[[noreturn]] void unexpected(const char *what) { throw std::runtime_error(std::string(what) + " do not look as expected"); }
} // namespace

std::map<std::uint32_t, std::uint32_t> run_initialiser(const std::function<std::uint32_t(std::uint32_t)> &word, std::uint32_t begin, std::uint32_t end) {
    std::array<std::uint32_t, 16> r{};
    std::map<std::uint32_t, std::uint32_t> stored;
    for (std::uint32_t pc = begin; pc < end; pc += 4) {
        const std::uint32_t w = word(pc), n = w >> 16 & 15, d = w >> 12 & 15;
        if (w >> 28 != 14 || d == 15) unexpected("icon colours");
        if ((w & 0x0F700000) == 0x05100000) { // ldr rd, [pc, #offset]  (or -offset)
            if (n != 15) unexpected("icon colours");
            const std::uint32_t offset = w & 0xFFF;
            r[d] = word(w & 0x00800000 ? pc + 8 + offset : pc + 8 - offset);
        } else if ((w & 0x0FF00000) == 0x05800000) { // str rd, [rn, #offset]
            stored[r[n] + (w & 0xFFF)] = r[d];
        } else if ((w & 0x0C100000) == 0) { // data processing without flags
            std::uint32_t operand = 0;
            if (w & 0x02000000) {
                const std::uint32_t rotate = w >> 7 & 30, value = w & 0xFF;
                operand = rotate ? value >> rotate | value << (32 - rotate) : value;
            } else {
                const std::uint32_t shift = w >> 7 & 31, kind = w >> 5 & 3, value = r[w & 15];
                if ((w & 0x10) || kind > 1 || (kind == 1 && shift == 0)) unexpected("icon colours");
                operand = kind == 0 ? value << shift : value >> shift;
            }
            switch (w >> 21 & 15) {
            case 0: r[d] = r[n] & operand; break;
            case 12: r[d] = r[n] | operand; break;
            case 13: r[d] = operand; break;
            case 14: r[d] = r[n] & ~operand; break;
            default: unexpected("icon colours");
            }
        } else {
            unexpected("icon colours");
        }
    }
    return stored;
}

} // namespace mhf::mh4u::wiki
