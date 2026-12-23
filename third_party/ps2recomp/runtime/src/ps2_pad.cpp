#include "runtime/ps2_pad.h"

#include <cstring>

bool PSPadBackend::readState(int /*port*/, int /*slot*/, uint8_t *data, size_t size) const
{
    if (!data || size < 32)
        return false;
    const uint64_t state = m_state.load(std::memory_order_acquire);
    const uint16_t released = static_cast<uint16_t>(~state);
    std::memset(data, 0, 32);
    data[0] = 0x01;
    data[1] = 0x73; // analog mode
    data[2] = static_cast<uint8_t>(released);
    data[3] = static_cast<uint8_t>(released >> 8);
    data[4] = static_cast<uint8_t>(state >> 32);
    data[5] = static_cast<uint8_t>(state >> 40);
    data[6] = static_cast<uint8_t>(state >> 16);
    data[7] = static_cast<uint8_t>(state >> 24);
    return true;
}
