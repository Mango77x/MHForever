#pragma once

// Monster Hunter 3 Ultimate above the console's rate (docs/24-mh3u.md). The engine tells the game how long each picture
// lasted, in sixtieths of a second (sMain's +0x5c: 2 at 30 pictures a second, 1 at 60), and nearly everything steps by
// it. These few places do the same work in every picture instead, so at 60 they did it twice as fast: blows that carry
// the hunter along and blows that push it back, the camera turned with the pad, the stamina a lance's dash spends, and the
// turns some monsters make within a blow (an Arzuros's spinning swipe went round twice as far, past the hunter).
// One place is the other way round: the turns of the hammer's spin are counted by the picture's time, once a turn, so at
// 60 each was worth half and the swing that needs two of them could hardly be reached. A turn counts as one now.
//
// Each is changed in the executable before it is loaded: it goes through a few instructions of ours, written after the
// code's end (the rest of its last page, which is empty), that for the first ones multiply what comes back by the
// picture's time over the console's. At 30 pictures a second that is 1, and the game is the one on the cartridge.
//
// The fault was reported by players and by fadillzzz's mh3u-patches (MIT), which names four of the places.

#include "addresses.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace mhf::mh3u {

class TimeSteps {
public:
    struct Call {
        std::uint32_t at, to;
    };
    static constexpr std::uint32_t kTurn = 0x00586758, kTurnBy = 0x00586b2c, kTurnAll = 0x00586bb8;
    static constexpr std::array<Call, 14> kMoves{{
        {0x008b75d4, kTurnAll}, {0x008b84cc, kTurn}, {0x008b9124, kTurn}, {0x008b92e0, kTurn}, {0x008b9498, kTurn}, // the hammer's
        {0x008bbab0, kTurn}, {0x008c35cc, kTurn}, {0x008c64ec, kTurn}, {0x008c74f8, kTurn},                         // other weapons'
        {0x00922e74, kTurnBy}, {0x009233d0, kTurnBy}, {0x0092665c, kTurn}, {0x00926b9c, kTurn}, {0x00927228, kTurnBy}, // pushed back
    }};
    static constexpr std::array<std::uint32_t, 3> kStamina{0x008b9ac8, 0x008b9ce0, 0x008ba63c}; // the lance's dash
    // A monster's angle, in r1, about to be written to its work, in r0: the last instruction before the store, or the store.
    static constexpr std::uint32_t kAngle = 0x84, kAngleTrim = 0xe6ff1071, kAngleStore = 0xe5801084; // uxth r1, r1; str r1, [r0, #0x84]
    static constexpr std::array<Call, 19> kMonsterTurns{{
        {0x007c4dd4, kAngleTrim}, {0x007c5d38, kAngleTrim}, {0x007c5d84, kAngleTrim}, // the Arzuros's (uEm042)
        {0x006c6114, kAngleTrim}, {0x006c6144, kAngleTrim}, {0x006c6178, kAngleTrim}, {0x006c61ac, kAngleTrim}, // four other monsters'
        {0x007440c4, kAngleStore},
        {0x00765a54, kAngleTrim}, {0x00765a70, kAngleTrim}, {0x00765a8c, kAngleTrim}, {0x00765aa8, kAngleTrim},
        {0x00765de8, kAngleTrim}, {0x00765e04, kAngleTrim}, {0x00765e20, kAngleTrim}, {0x00765e3c, kAngleTrim},
        {0x007d1c28, kAngleStore}, {0x007d1c78, kAngleStore}, {0x007d2ba0, kAngleStore},
    }}; // `to` is the instruction there
    static constexpr std::uint32_t kMoveR1One = 0xe3a01001, kMoveR1Zero = 0xe3a01000;
    static constexpr std::uint32_t kCamera = 0x00267230, kCameraTurn = 0xee200aa1; // vmul.f32 s0, s1, s3
    static constexpr std::uint32_t kSpin = 0x008b87ec, kSpinStep = 0xedd10a00;      // vldr s1, [r1]: what a turn adds

    // Changes the executable's code, as CtrImage::code() gives it. False, and nothing changed, when any of the places
    // is not as on the cartridge (a mod's executable).
    static bool apply(std::vector<std::uint8_t>& code) {
        const auto has = [&](std::uint32_t address, std::uint32_t word) { return read(code, address) == word; };
        for (const Call& c : kMoves) {
            if (!has(c.at, branch_link(c.at, c.to))) return false;
        }
        for (const std::uint32_t at : kStamina) {
            if (!has(at, kMoveR1One)) return false;
        }
        for (const Call& c : kMonsterTurns) {
            if (!has(c.at, c.to)) return false;
        }
        if (!has(kCamera, kCameraTurn) || !has(kSpin, kSpinStep)) return false;
        for (std::uint32_t a = kSpare; a < kSpare + kSpareSize; a += 4) {
            if (!has(a, 0)) return false;
        }

        std::uint32_t at = kSpare;
        const auto put = [&](std::uint32_t word) {
            if (at >= kSpare + kSpareSize) throw std::logic_error("no room for the steps by time");
            write(code, at, word);
            at += 4;
        };
        put(kCartridge.main);
        put(0x3f000000); // 0.5: the console's processor has no instruction that loads a number
        // s0 becomes the picture's time over the console's; r0 and s1 are spent.
        const auto put_time = [&] {
            put(0xe51f0000 | (at + 8 - kSpare));         // ldr r0, [pc, #-...]: where sMain's pointer is
            put(0xe5900000);                             // ldr r0, [r0]
            put(0xedd00a17);                             // vldr s1, [r0, #0x5c]
            put(0xed1f0a00 | (at + 8 - kSpare - 4) / 4); // vldr s0, [pc, #-...]: 0.5
            put(0xee200a20);                             // vmul.f32 s0, s0, s1
        };
        // The step a blow takes, once one of the game's three functions for it has turned it to where the hunter looks.
        for (const std::uint32_t turn : {kTurn, kTurnBy, kTurnAll}) {
            for (const Call& c : kMoves) {
                if (c.to == turn) write(code, c.at, branch_link(c.at, at));
            }
            put(0xe92d4010); // push {r4, lr}
            put(0xe1a04000); // mov r4, r0
            put(branch_link(at, turn));
            put_time();
            for (std::uint32_t axis = 0; axis < 3; ++axis) {
                put(0xedd40a00 | axis); // vldr s1, [r4, #4 * axis]
                put(0xee600a80);        // vmul.f32 s1, s1, s0
                put(0xedc40a00 | axis); // vstr s1, [r4, #4 * axis]
            }
            put(0xe8bd8010); // pop {r4, pc}
        }
        // What a monster turned in this picture, by its time. The new angle is left in r1 and written.
        for (const Call& c : kMonsterTurns) write(code, c.at, branch_link(c.at, at));
        put(0xe92d4005);                 // push {r0, r2, lr}
        put(0xe5902000 | kAngle);        // ldr r2, [r0, #0x84]
        put(0xe0411002);                 // sub r1, r1, r2
        put(0xe6bf1071);                 // sxth r1, r1
        put_time();
        put(0xee001a90);                 // vmov s1, r1
        put(0xeef80ae0);                 // vcvt.f32.s32 s1, s1
        put(0xee200a20);                 // vmul.f32 s0, s0, s1
        put(0xeebd0ac0);                 // vcvt.s32.f32 s0, s0
        put(0xee101a10);                 // vmov r1, s0
        put(0xe0811002);                 // add r1, r1, r2
        put(kAngleTrim);
        put(0xe59d0000);                 // ldr r0, [sp]
        put(kAngleStore);
        put(0xe8bd8005);                 // pop {r0, r2, pc}
        // The camera's turn is s1, how far it has gathered speed, by s3, its speed. The registers it keeps in use stay.
        write(code, kCamera, branch_link(kCamera, at));
        put(0xe92d4001); // push {r0, lr}
        put(0xee601aa1); // vmul.f32 s3, s1, s3
        put_time();
        put(0xee200a21); // vmul.f32 s0, s0, s3
        put(0xe8bd8001); // pop {r0, pc}
        // A turn of the hammer's spin adds 1. No register but s1 changes.
        write(code, kSpin, branch(kSpin, at));
        put(0xeddf0a00);            // vldr s1, [pc]: the 1 below
        put(branch(at, kSpin + 4)); // b, back after the load
        put(0x3f800000);            // 1.0
        // Spent by time when r1 is 0, at once when it is 1. By time it is the same at 30 pictures a second.
        for (const std::uint32_t stamina : kStamina) write(code, stamina, kMoveR1Zero);
        return true;
    }

private:
    static constexpr std::uint32_t kBase = 0x00100000, kSpare = 0x00aff600, kSpareSize = 0x200;

    static constexpr std::uint32_t branch_link(std::uint32_t from, std::uint32_t to) {
        return 0xeb000000u | (((to - from - 8) >> 2) & 0x00ffffffu);
    }
    static constexpr std::uint32_t branch(std::uint32_t from, std::uint32_t to) {
        return 0xea000000u | (((to - from - 8) >> 2) & 0x00ffffffu);
    }
    static std::uint32_t read(const std::vector<std::uint8_t>& code, std::uint32_t address) {
        std::uint32_t word = 0xffffffff;
        if (address - kBase + 4 <= code.size()) std::memcpy(&word, &code[address - kBase], 4);
        return word;
    }
    static void write(std::vector<std::uint8_t>& code, std::uint32_t address, std::uint32_t word) {
        std::memcpy(&code[address - kBase], &word, 4);
    }
};

} // namespace mhf::mh3u
