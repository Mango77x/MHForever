#ifndef PS2_PAD_H
#define PS2_PAD_H

#include <atomic>
#include <cstddef>
#include <cstdint>

// The first controller, as the host last gave it.
class PSPadBackend
{
public:
    enum Button : uint16_t
    {
        Select = 0x0001, L3 = 0x0002, R3 = 0x0004, Start = 0x0008, Up = 0x0010, Right = 0x0020, Down = 0x0040, Left = 0x0080,
        L2 = 0x0100, R2 = 0x0200, L1 = 0x0400, R1 = 0x0800, Triangle = 0x1000, Circle = 0x2000, Cross = 0x4000, Square = 0x8000,
    };

    // `held`: Button bits. Sticks from 0 to 255, 128 at rest, right and down positive. Any thread.
    void set(uint16_t held, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) noexcept
    {
        m_state.store(static_cast<uint64_t>(held) | static_cast<uint64_t>(lx) << 16 | static_cast<uint64_t>(ly) << 24 |
                          static_cast<uint64_t>(rx) << 32 | static_cast<uint64_t>(ry) << 40,
                      std::memory_order_release);
    }

    // The DualShock 2's report. False for a port nothing is plugged into.
    bool readState(int port, int slot, uint8_t *data, size_t size) const;

private:
    std::atomic<uint64_t> m_state{0x0000808080800000ull};
};

#endif
