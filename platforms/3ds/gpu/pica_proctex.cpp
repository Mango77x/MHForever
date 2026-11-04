// The PICA200's procedural texture, texture 3: made up per fragment from its coordinates, a noise and lookup tables
// instead of read from memory. Each step follows what Citra and Zakuro worked out against the hardware.

#include "pica.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kNoiseTable = 0;
constexpr std::uint32_t kColorMapTable = 2;
constexpr std::uint32_t kAlphaMapTable = 3;
constexpr std::uint32_t kColorTable = 4;
constexpr std::uint32_t kColorDiffTable = 5;

float half_to_float(std::uint16_t half) {
    const std::uint32_t sign = static_cast<std::uint32_t>(half >> 15) << 31;
    const std::uint32_t exponent = half >> 10 & 0x1F;
    const std::uint32_t mantissa = half & 0x3FF;
    if (exponent == 0) {
        const float value = static_cast<float>(mantissa) / 1024.0f / 16384.0f;
        return sign != 0 ? -value : value;
    }
    if (exponent == 31) {
        return std::bit_cast<float>(sign | 0x7F800000u | mantissa << 13);
    }
    return std::bit_cast<float>(sign | (exponent + 112) << 23 | mantissa << 13);
}

float random(std::uint32_t x, std::uint32_t y) {
    static constexpr std::uint32_t rows[16] = {0, 4, 10, 8, 4, 9, 7, 12, 5, 15, 13, 14, 11, 15, 2, 11};
    static constexpr std::uint32_t mix[16] = {10, 2, 15, 8, 0, 7, 4, 5, 5, 13, 2, 6, 13, 9, 3, 14};
    const auto one = [](std::uint32_t v) { return (((v % 9 + 2) * 3) & 0xF) ^ rows[(v / 9) & 0xF]; };
    const std::uint32_t u = one(x);
    std::uint32_t v = one(y);
    if ((u & 3) == 1) {
        v += 4;
    }
    v ^= (u & 1) * 6;
    v += 10 + u;
    v &= 0xF;
    v ^= mix[u];
    return -1.0f + static_cast<float>(v) * 2.0f / 15.0f;
}

float shift(float other, std::uint32_t mode, std::uint32_t clamp_mode) {
    const float amount = clamp_mode == 3 ? 1.0f : 0.5f;
    const int value = static_cast<int>(other);
    switch (mode) {
    case 1: return amount * static_cast<float>((value / 2) % 2);       // odd rows
    case 2: return amount * static_cast<float>(((value + 1) / 2) % 2); // even rows
    default: return 0;
    }
}

float clamp_coordinate(float c, std::uint32_t mode) {
    switch (mode) {
    case 0: return c > 1 ? 0 : c;           // to zero
    case 1: return std::min(c, 1.0f);       // to the edge
    case 2: return c - std::floor(c);       // repeat
    case 3: {                               // mirrored repeat
        const int whole = static_cast<int>(c);
        const float part = c - static_cast<float>(whole);
        return whole % 2 == 0 ? part : 1 - part;
    }
    case 4: return c <= 0.5f ? 0.0f : 1.0f; // pulse
    default: return std::clamp(c, 0.0f, 1.0f);
    }
}

float combine(float u, float v, std::uint32_t function) {
    const float length = std::sqrt(u * u + v * v);
    switch (function) {
    case 0: return u;
    case 1: return u * u;
    case 2: return v;
    case 3: return v * v;
    case 4: return (u + v) * 0.5f;
    case 5: return (u * u + v * v) * 0.5f;
    case 6: return std::min(length, 1.0f);
    case 7: return std::min(u, v);
    case 8: return std::max(u, v);
    case 9: return std::min(((u + v) * 0.5f + length) * 0.5f, 1.0f);
    default: return 0;
    }
}

} // namespace

float Pica::ProcTex::half(std::uint16_t bits) { return half_to_float(bits); }

void Pica::ProcTex::write(std::uint32_t& index_register, std::uint32_t value) {
    const std::uint32_t entry = index_register & 0xFF;
    const std::uint32_t table = index_register >> 8 & 0xF;
    if ((table == kNoiseTable || table == kColorMapTable || table == kAlphaMapTable) && entry < 128) {
        // A 0.12 value and the step to the next one, 12 bits with the sign on top.
        const int step = static_cast<std::int32_t>((value >> 12 & 0xFFF) << 20) >> 20;
        const std::size_t map = table == kNoiseTable ? 0 : table == kColorMapTable ? 1 : 2;
        maps[map][entry] = {static_cast<float>(value & 0xFFF) / 4095.0f, static_cast<float>(step) / 4095.0f};
        dirty |= 1u << map;
    } else if (table == kColorTable) {
        for (std::size_t i = 0; i < 4; ++i) {
            colors[entry][i] = static_cast<float>(value >> (i * 8) & 0xFF);
        }
        dirty |= 8;
    } else if (table == kColorDiffTable) { // the steps come halved, as signed bytes
        for (std::size_t i = 0; i < 4; ++i) {
            steps[entry][i] = static_cast<float>(static_cast<std::int8_t>(value >> (i * 8))) * 2.0f;
        }
        dirty |= 8;
    }
    index_register = (index_register & ~0xFFu) | ((entry + 1) & 0xFF);
}

float Pica::ProcTex::lookup(std::size_t map, float coordinate) const {
    const float at = coordinate * 128.0f;
    const auto entry = static_cast<std::size_t>(std::clamp(static_cast<int>(std::max(at, 0.0f)), 0, 127));
    return maps[map][entry][0] + (at - static_cast<float>(entry)) * maps[map][entry][1];
}

Pica::Vec4 Pica::ProcTex::sample(float u, float v) const {
    const std::uint32_t clamp_u = config & 7;
    const std::uint32_t clamp_v = config >> 3 & 7;
    u = std::fabs(u);
    v = std::fabs(v);
    // The shifts come from the coordinates before the noise moves them.
    const float shift_u = shift(v, config >> 16 & 3, clamp_u);
    const float shift_v = shift(u, config >> 18 & 3, clamp_v);
    if (config & (1u << 15)) {
        const float phase_u = static_cast<float>(noise_u >> 16) / 4096.0f;
        const float phase_v = static_cast<float>(noise_v >> 16) / 4096.0f;
        const float x = 9.0f * half_to_float(static_cast<std::uint16_t>(frequency)) * std::fabs(u + phase_u);
        const float y = 9.0f * half_to_float(static_cast<std::uint16_t>(frequency >> 16)) * std::fabs(v + phase_v);
        const auto xi = static_cast<std::uint32_t>(x);
        const auto yi = static_cast<std::uint32_t>(y);
        const float xf = x - static_cast<float>(xi);
        const float yf = y - static_cast<float>(yi);
        const float g0 = random(xi, yi) * (xf + yf);
        const float g1 = random(xi + 1, yi) * (xf + yf - 1);
        const float g2 = random(xi, yi + 1) * (xf + yf - 1);
        const float g3 = random(xi + 1, yi + 1) * (xf + yf - 2);
        const float s = lookup(0, xf);
        const float t = lookup(0, yf);
        const float bottom = g0 * (1 - s) + g1 * s;
        const float top = g2 * (1 - s) + g3 * s;
        const float noise = bottom * (1 - t) + top * t;
        const auto amplitude = [](std::uint32_t word) { return static_cast<float>(static_cast<std::int16_t>(word)) / 4095.0f; };
        u = std::fabs(u + noise * amplitude(noise_u));
        v = std::fabs(v + noise * amplitude(noise_v));
    }
    u = clamp_coordinate(u + shift_u, clamp_u);
    v = clamp_coordinate(v + shift_v, clamp_v);

    const float coordinate = lookup(1, combine(u, v, config >> 6 & 0xF));
    const float width = static_cast<float>(lut >> 11 & 0xFF);
    const float at = static_cast<float>(offset & 0xFF) + coordinate * std::max(width - 1, 0.0f);
    Vec4 color;
    const std::uint32_t filter = lut & 7;
    if (filter == 1 || filter == 3 || filter == 5) { // linear, and linear with either kind of mipmap
        const auto entry = static_cast<std::size_t>(std::clamp(static_cast<int>(std::max(at, 0.0f)), 0, 255));
        const float part = at - static_cast<float>(entry);
        for (std::size_t c = 0; c < 4; ++c) {
            color[c] = colors[entry][c] + part * steps[entry][c];
        }
    } else {
        color = colors[static_cast<std::size_t>(std::clamp(static_cast<int>(std::round(std::max(at, 0.0f))), 0, 255))];
    }
    for (float& c : color) {
        c = std::clamp(c / 255.0f, 0.0f, 1.0f);
    }
    if (config & (1u << 14)) { // alpha of its own skips the color table
        color[3] = std::clamp(lookup(2, combine(u, v, config >> 10 & 0xF)), 0.0f, 1.0f);
    }
    return color;
}

} // namespace mhf::ctr
