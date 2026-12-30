// The PICA200's fragment lighting and fog (docs/15-mh4u-plan.md, M3). Per pixel, the lights in the lighting registers
// shade the surface whose orientation the vertex shader hands over as a quaternion, and the combiners read the result
// as the fragment's diffuse and specular colors. Fog then mixes a color in by depth, through a table. How each term
// comes out of the lookup tables is what Citra worked out, as Zakuro follows it.

#include "pica.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kLightingEnable = 0x08F;
constexpr std::uint32_t kLights = 0x140;
constexpr std::uint32_t kGlobalAmbient = 0x1C0;
constexpr std::uint32_t kLightCount = 0x1C2;
constexpr std::uint32_t kConfig0 = 0x1C3;
constexpr std::uint32_t kConfig1 = 0x1C4;
constexpr std::uint32_t kDisable = 0x1C6;
constexpr std::uint32_t kTableAbsolute = 0x1D0;
constexpr std::uint32_t kTableInput = 0x1D1;
constexpr std::uint32_t kTableScale = 0x1D2;
constexpr std::uint32_t kLightSlots = 0x1D9;

// The lookup tables, by the number the table index register gives them.
constexpr std::size_t kDistribution0 = 0;
constexpr std::size_t kDistribution1 = 1;
constexpr std::size_t kFresnel = 3;
constexpr std::size_t kReflectBlue = 4;
constexpr std::size_t kReflectGreen = 5;
constexpr std::size_t kReflectRed = 6;
constexpr std::size_t kSpotlight = 8;
constexpr std::size_t kDistance = 16;

using Vec3 = std::array<float, 3>;

// A float of `mantissa` and `exponent` bits with a sign above them.
float small_float(std::uint32_t bits, std::uint32_t mantissa, std::uint32_t exponent) {
    const std::uint32_t width = mantissa + exponent + 1;
    const std::uint32_t sign = (bits >> (mantissa + exponent) & 1) << 31;
    if ((bits & ((1u << (width - 1)) - 1)) == 0) {
        return std::bit_cast<float>(sign);
    }
    std::uint32_t biased = bits >> mantissa & ((1u << exponent) - 1);
    biased = biased == (1u << exponent) - 1 ? 255 : biased + 128 - (1u << (exponent - 1));
    return std::bit_cast<float>(sign | (bits & ((1u << mantissa) - 1)) << (23 - mantissa) | biased << 23);
}

Vec3 light_color(std::uint32_t v) {
    return {static_cast<float>(v >> 20 & 0x3FF) / 255.0f, static_cast<float>(v >> 10 & 0x3FF) / 255.0f, static_cast<float>(v & 0x3FF) / 255.0f};
}

float fixed13(std::uint32_t v) { return static_cast<float>(static_cast<std::int32_t>((v & 0x1FFF) << 19) >> 19) / 2047.0f; }

float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec3 normalized(const Vec3& v) {
    const float length = std::sqrt(dot(v, v));
    return {v[0] / length, v[1] / length, v[2] / length};
}

Vec3 rotate(const Pica::Vec4& q, const Vec3& v) {
    const Vec3 axis = {q[0], q[1], q[2]};
    const Vec3 inner = cross(axis, v);
    const Vec3 turn = cross(axis, {inner[0] + v[0] * q[3], inner[1] + v[1] * q[3], inner[2] + v[2] * q[3]});
    return {v[0] + 2 * turn[0], v[1] + 2 * turn[1], v[2] + 2 * turn[2]};
}

// Which tables a lighting configuration reads.
bool supported(std::uint32_t config, std::size_t table) {
    switch (table) {
    case kDistribution0: return config != 1;
    case kDistribution1: return config != 0 && config != 1 && config != 5;
    case kSpotlight: return config != 2 && config != 3;
    case kFresnel: return config != 0 && config != 2 && config != 4;
    case kReflectRed: return config != 3;
    default: return config == 4 || config == 5 || config == 8;
    }
}

float table_value(const Pica::LightTables& tables, std::size_t table, std::uint32_t entry, float delta) {
    const auto& e = tables.entries[table][entry];
    return e[0] + e[1] * delta;
}

} // namespace

void Pica::LightTables::write(std::uint32_t& index_register, std::uint32_t value) {
    const std::uint32_t entry = index_register & 0xFF;
    const std::uint32_t table = index_register >> 8 & 0x1F;
    if (table < entries.size()) { // a 0.12 value and the step to the next, an 11-bit magnitude with the sign above it
        const float step = static_cast<float>(value >> 12 & 0x7FF) / 2047.0f;
        const std::array<float, 2> decoded = {static_cast<float>(value & 0xFFF) / 4095.0f, (value >> 23 & 1) != 0 ? -step : step};
        if (entries[table][entry] != decoded) {
            entries[table][entry] = decoded;
            dirty |= 1u << table;
        }
    }
    index_register = (index_register & ~0xFFu) | ((entry + 1) & 0xFF);
}

Pica::Gas Pica::Gas::read(const std::array<std::uint32_t, 0x300>& regs) {
    Gas gas;
    const std::uint32_t mode = regs[0x0E0];
    const std::uint32_t operation = regs[0x100] & 3;
    gas.accumulates = operation == 1;
    if (operation == 0 && (mode & 7) == 7) {
        gas.masks = (regs[0x107] >> 8 & 15) == 8;
        gas.skipped = !gas.masks;
    }
    gas.by_distance = (mode & 8) != 0;
    // The largest density's inverse, a 16-bit float: 5 bits of exponent and 10 of fraction.
    const std::uint32_t largest = regs[0x0E5];
    gas.scale = (largest & 0x7FFF) == 0 ? 0.0f : std::ldexp(1.0f + static_cast<float>(largest & 0x3FF) / 1024.0f, static_cast<int>(largest >> 10 & 31) - 15);
    gas.slope = static_cast<float>(regs[0x126] & 0xFFFFFF) / 256.0f;
    gas.function = regs[0x126] >> 24 & 3;
    return gas;
}

void Pica::FogTable::write(std::uint32_t& index_register, std::uint32_t value) {
    // The factor in 0.11 above the step, 13 bits with the sign on top.
    const auto step = static_cast<float>(static_cast<std::int32_t>((value & 0x1FFF) << 19) >> 19);
    const std::array<float, 2> decoded = {static_cast<float>(value >> 13 & 0x7FF) / 2048.0f, step / 2048.0f};
    auto& entry = entries[index_register % entries.size()];
    if (entry != decoded) {
        entry = decoded;
        dirty = true;
    }
    ++index_register;
}

bool Pica::Lighting::read(const std::array<std::uint32_t, 0x300>& regs) {
    if ((regs[kLightingEnable] & 1) == 0 || (regs[kDisable] & 1) != 0) {
        return false;
    }
    const std::uint32_t config0 = regs[kConfig0];
    const std::uint32_t config1 = regs[kConfig1];
    config = config0 >> 4 & 0xF;
    const std::uint32_t absolute = regs[kTableAbsolute];
    const std::uint32_t inputs = regs[kTableInput];
    const std::uint32_t scales = regs[kTableScale];
    // Each table's input, abs and scale sit four bits apart, abs being a disable bit one above.
    const auto lookup = [&](std::uint32_t field) {
        Lookup l;
        l.on = true;
        l.input = inputs >> (field * 4) & 7;
        l.absolute = (absolute >> (field * 4 + 1) & 1) == 0;
        switch (scales >> (field * 4) & 7) {
        case 0: l.scale = 1; break;
        case 1: l.scale = 2; break;
        case 2: l.scale = 4; break;
        case 3: l.scale = 8; break;
        case 6: l.scale = 0.25f; break;
        case 7: l.scale = 0.5f; break;
        default: l.scale = 0; break;
        }
        return l;
    };
    const auto table = [&](std::size_t which, std::uint32_t disabled, std::uint32_t field) {
        return (config1 >> disabled & 1) == 0 && supported(config, which) ? lookup(field) : Lookup{};
    };

    light_count = (regs[kLightCount] & 7) + 1;
    for (std::uint32_t slot = 0; slot < light_count; ++slot) {
        const std::uint32_t number = regs[kLightSlots] >> (slot * 4) & 7;
        const std::uint32_t* block = &regs[kLights + number * 0x10];
        Light& light = lights[slot];
        const auto half = [](std::uint32_t v) { return small_float(v & 0xFFFF, 10, 5); };
        light.specular0 = light_color(block[0]);
        light.specular1 = light_color(block[1]);
        light.diffuse = light_color(block[2]);
        light.ambient = light_color(block[3]);
        light.position = {half(block[4]), half(block[4] >> 16), half(block[5])};
        light.direction = normalized(light.position);
        light.spot = {fixed13(block[6]), fixed13(block[6] >> 16), fixed13(block[7])};
        light.directional = (block[9] & 1) != 0;
        light.two_sided = (block[9] & 2) != 0;
        light.geometric0 = (block[9] & 4) != 0;
        light.geometric1 = (block[9] & 8) != 0;
        light.distance = (config1 >> (24 + number) & 1) == 0;
        light.distance_bias = small_float(block[10] & 0xFFFFF, 12, 7);
        light.distance_scale = small_float(block[11] & 0xFFFFF, 12, 7);
        light.spotlight = (config1 >> (8 + number) & 1) == 0 && supported(config, kSpotlight);
        light.shadowed = (config1 >> number & 1) == 0;
        light.number = number;
    }

    const std::uint32_t bump_mode = config0 >> 28 & 3;
    bump = bump_mode == 1 || bump_mode == 2 ? bump_mode : 0;
    bump_unit = config0 >> 22 & 3;
    bump_rebuild = (config0 >> 30 & 1) == 0;
    shadow = (config0 & 1) != 0;
    shadow_unit = config0 >> 24 & 3;
    shadow_invert = (config0 >> 18 & 1) != 0;
    shadow_primary = (config0 >> 16 & 1) != 0;
    shadow_secondary = (config0 >> 17 & 1) != 0;
    shadow_alpha = (config0 >> 19 & 1) != 0;

    distribution0 = table(kDistribution0, 16, 0);
    distribution1 = table(kDistribution1, 17, 1);
    fresnel = table(kFresnel, 19, 3);
    reflect = {table(kReflectRed, 20, 6), table(kReflectGreen, 21, 5), table(kReflectBlue, 22, 4)};
    spotlight = lookup(2);
    global_ambient = light_color(regs[kGlobalAmbient]);
    fresnel_primary = (config0 >> 2 & 1) != 0;
    fresnel_secondary = (config0 >> 3 & 1) != 0;
    clamp_highlights = (config0 >> 27 & 1) != 0;
    return true;
}

void Pica::Lighting::shade(const LightTables& tables, const Vec4& orientation, const std::array<float, 3>& view,
                           const std::array<Vec4, 4>& textures, Vec4& diffuse_out, Vec4& specular_out) const {
    const float length = std::sqrt(orientation[0] * orientation[0] + orientation[1] * orientation[1] + orientation[2] * orientation[2] +
                                   orientation[3] * orientation[3]);
    Vec4 q = {0, 0, 0, 1};
    if (length > 0) {
        q = {orientation[0] / length, orientation[1] / length, orientation[2] / length, orientation[3] / length};
    }

    Vec4 shadow_texel = {1, 1, 1, 1};
    if (shadow) {
        shadow_texel = textures[shadow_unit];
        if (shadow_invert) {
            for (float& c : shadow_texel) {
                c = 1 - c;
            }
        }
    }

    Vec3 surface_normal = {0, 0, 1};
    Vec3 surface_tangent = {1, 0, 0};
    if (bump == 1) {
        const Vec4& t = textures[bump_unit];
        surface_normal = {t[0] * 2 - 1, t[1] * 2 - 1, t[2] * 2 - 1};
        if (bump_rebuild) {
            surface_normal[2] = std::sqrt(std::max(1 - (surface_normal[0] * surface_normal[0] + surface_normal[1] * surface_normal[1]), 0.0f));
        }
    } else if (bump == 2) {
        const Vec4& t = textures[bump_unit];
        surface_tangent = {t[0] * 2 - 1, t[1] * 2 - 1, t[2] * 2 - 1};
    }
    const Vec3 normal = rotate(q, surface_normal);
    const Vec3 tangent = config == 8 ? rotate(q, surface_tangent) : surface_tangent; // only the last configuration reads it
    const Vec3 norm_view = normalized(view);

    Vec4 diffuse_sum = {0, 0, 0, 1};
    Vec4 specular_sum = {0, 0, 0, 1};
    for (std::uint32_t slot = 0; slot < light_count; ++slot) {
        const Light& light = lights[slot];
        const Vec3 light_vector = light.directional ? light.direction
                                                    : normalized({light.position[0] + view[0], light.position[1] + view[1], light.position[2] + view[2]});
        const Vec3 half = {norm_view[0] + light_vector[0], norm_view[1] + light_vector[1], norm_view[2] + light_vector[2]};
        const Vec3 half_unit = normalized(half);

        float distance = 1;
        if (light.distance) {
            const Vec3 offset = {-view[0] - light.position[0], -view[1] - light.position[1], -view[2] - light.position[2]};
            const float place = std::clamp(light.distance_scale * std::sqrt(dot(offset, offset)) + light.distance_bias, 0.0f, 1.0f);
            const float entry = std::clamp(std::floor(place * 256), 0.0f, 255.0f);
            distance = table_value(tables, kDistance + light.number, static_cast<std::uint32_t>(entry), place * 256 - entry);
        }

        const auto value = [&](const Lookup& lookup, std::size_t table) {
            float result = 0;
            switch (lookup.input) {
            case 0: result = dot(normal, half_unit); break;
            case 1: result = dot(norm_view, half_unit); break;
            case 2: result = dot(normal, norm_view); break;
            case 3: result = dot(light_vector, normal); break;
            case 4: result = dot(light_vector, light.spot); break;
            case 5:
                if (config == 8) {
                    const float along = dot(normal, half_unit);
                    result = dot({half_unit[0] - normal[0] * along, half_unit[1] - normal[1] * along, half_unit[2] - normal[2] * along}, tangent);
                }
                break;
            default: break;
            }
            if (lookup.absolute) {
                result = light.two_sided ? std::fabs(result) : std::max(result, 0.0f);
                const float entry = std::clamp(std::floor(result * 256), 0.0f, 255.0f);
                return lookup.scale * table_value(tables, table, static_cast<std::uint32_t>(entry), result * 256 - entry);
            }
            // The signed index wraps into the upper half of the table.
            const float entry = std::clamp(std::floor(result * 128), -128.0f, 127.0f);
            return lookup.scale * table_value(tables, table, static_cast<std::uint8_t>(static_cast<std::int8_t>(entry)), result * 128 - entry);
        };

        const float spot = light.spotlight ? value(spotlight, kSpotlight + light.number) : 1.0f;
        const float d0 = distribution0.on ? value(distribution0, kDistribution0) : 1.0f;
        const float d1 = distribution1.on ? value(distribution1, kDistribution1) : 1.0f;
        const float red = reflect[0].on ? value(reflect[0], kReflectRed) : 1.0f;
        const Vec3 reflection = {red, reflect[1].on ? value(reflect[1], kReflectGreen) : red, reflect[2].on ? value(reflect[2], kReflectBlue) : red};
        Vec3 specular0 = {light.specular0[0] * d0, light.specular0[1] * d0, light.specular0[2] * d0};
        Vec3 specular1 = {d1 * reflection[0] * light.specular1[0], d1 * reflection[1] * light.specular1[1], d1 * reflection[2] * light.specular1[2]};

        if (slot == light_count - 1 && fresnel.on) { // only the last light applies fresnel
            const float f = value(fresnel, kFresnel);
            if (fresnel_primary) {
                diffuse_sum[3] = f;
            }
            if (fresnel_secondary) {
                specular_sum[3] = f;
            }
        }

        float facing = dot(light_vector, normal);
        facing = light.two_sided ? std::fabs(facing) : std::max(facing, 0.0f);
        const float highlights = clamp_highlights && facing == 0 ? 0.0f : 1.0f;
        if (light.geometric0 || light.geometric1) {
            const float squared = dot(half, half);
            const float factor = squared == 0 ? 0.0f : std::min(facing / squared, 1.0f);
            for (std::size_t i = 0; i < 3; ++i) {
                specular0[i] *= light.geometric0 ? factor : 1.0f;
                specular1[i] *= light.geometric1 ? factor : 1.0f;
            }
        }

        const bool dark_primary = shadow && shadow_primary && light.shadowed;
        const bool dark_secondary = shadow && shadow_secondary && light.shadowed;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = (light.diffuse[i] * facing + light.ambient[i]) * distance * spot;
            const float s = (specular0[i] + specular1[i]) * highlights * distance * spot;
            diffuse_sum[i] += d * (dark_primary ? shadow_texel[i] : 1.0f);
            specular_sum[i] += s * (dark_secondary ? shadow_texel[i] : 1.0f);
        }
    }

    if (shadow && shadow_alpha) {
        diffuse_sum[3] *= fresnel_primary ? shadow_texel[3] : 1.0f;
        specular_sum[3] *= fresnel_secondary ? shadow_texel[3] : 1.0f;
    }
    for (std::size_t i = 0; i < 3; ++i) {
        diffuse_sum[i] += global_ambient[i];
    }
    // The unit hands the combiners 8-bit colors.
    const auto quantize = [](float c) { return std::floor(std::clamp(c, 0.0f, 1.0f) * 255) / 255; };
    for (std::size_t i = 0; i < 4; ++i) {
        diffuse_out[i] = quantize(diffuse_sum[i]);
        specular_out[i] = quantize(specular_sum[i]);
    }
}

} // namespace mhf::ctr
