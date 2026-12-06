#pragma once

#include <cstdint>
#include <ios>
#include <span>

namespace mhf::psp::hle::savedata {

// Keep the stream status through close: a buffered write can fail after write() returns.
template <typename Stream>
bool write_and_close(Stream &stream, std::span<const std::uint8_t> data) {
    if (!data.empty()) {
        stream.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    stream.flush();
    stream.close();
    return static_cast<bool>(stream);
}

} // namespace mhf::psp::hle::savedata
