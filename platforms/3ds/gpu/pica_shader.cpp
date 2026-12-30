// The PICA200's shader units: 512 instructions over 16 inputs, 16 temporaries, 96 float uniforms and 16 outputs.

#include "pica.hpp"

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

#if (defined(__aarch64__) || defined(MHF_VECTOR4_PORTABLE)) && (defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 12))
#define MHF_SHADER_VECTOR 1
#define MHF_SSSE3
#include "vector4.hpp"
#elif defined(_M_X64) || defined(__x86_64__)
#define MHF_SHADER_VECTOR 1
#define MHF_SHADER_SSE 1
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MHF_SSSE3
#else
#include <cpuid.h>
#define MHF_SSSE3 __attribute__((target("ssse3")))
#endif
#include <immintrin.h>
#endif

namespace mhf::ctr {

namespace {

constexpr std::size_t kProgramWords = 512; // a unit's program memory

#if defined(MHF_SHADER_SSE)
bool has_ssse3() {
#if defined(_MSC_VER) && !defined(__clang__)
    int info[4]{};
    __cpuid(info, 1);
    return (info[2] >> 9 & 1) != 0;
#else
    unsigned a = 0, b = 0, c = 0, d = 0;
    return __get_cpuid(1, &a, &b, &c, &d) != 0 && (c >> 9 & 1) != 0;
#endif
}
const bool kVector = has_ssse3() && std::getenv("MHF_SHADER_SCALAR") == nullptr;

// A swizzle: each lane's four bytes taken from where `mask` says.
MHF_SSSE3 __m128 shuffle_bytes(__m128 v, const std::uint8_t* mask) {
    return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v), _mm_loadu_si128(reinterpret_cast<const __m128i*>(mask))));
}

inline void transpose4(__m128& a, __m128& b, __m128& c, __m128& d) { _MM_TRANSPOSE4_PS(a, b, c, d); }
#elif defined(MHF_SHADER_VECTOR)
const bool kVector = std::getenv("MHF_SHADER_SCALAR") == nullptr;
#endif

#if defined(MHF_SHADER_VECTOR)

// The shader's multiply: zero, not NaN, for zero times infinity.
inline __m128 multiply4(__m128 a, __m128 b) {
    const __m128 p = _mm_mul_ps(a, b);
    const __m128 made_nan = _mm_andnot_ps(_mm_or_ps(_mm_cmpunord_ps(a, a), _mm_cmpunord_ps(b, b)), _mm_cmpunord_ps(p, p));
    return _mm_andnot_ps(made_nan, p);
}
#endif

} // namespace

namespace {

using Vec4 = Pica::Vec4;

struct Block {
    std::uint32_t end;
    std::uint32_t return_address;
    std::uint32_t repeat;
    std::int32_t increment;
    std::uint32_t start;
    bool is_loop;
};

// The temporaries a program starts with: a vertex's are fresh every time, and the geometry unit's are the ones its last
// run left, outputs too.
std::array<Vec4, 16>& first_registers(Pica::Emitter* emitter, std::array<Vec4, 16>& own, std::array<Vec4, 16>& output) {
    if (emitter != nullptr) {
        return emitter->temporaries;
    }
    own.fill({0, 0, 0, 1});
    output.fill({0, 0, 0, 0});
    return own;
}

// The shader's multiply gives zero, not NaN, for zero times infinity.
float multiply(float a, float b) {
    const float product = a * b;
    return std::isnan(product) && !std::isnan(a) && !std::isnan(b) ? 0.0f : product;
}

float dot(const Vec4& a, const Vec4& b, int count) {
    float sum = 0;
    for (int i = 0; i < count; ++i) {
        sum += multiply(a[static_cast<std::size_t>(i)], b[static_cast<std::size_t>(i)]);
    }
    return sum;
}

// The whole part, and the lowest integer for what does not fit in one, as x86's conversion gives.
std::int32_t whole(float v) {
    return v >= -2147483648.0f && v < 2147483648.0f ? static_cast<std::int32_t>(v) : INT32_MIN;
}

bool compare(std::uint32_t mode, float a, float b) {
    switch (mode) {
    case 0: return a == b;
    case 1: return a != b;
    case 2: return a < b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a >= b;
    default: return true;
    }
}

} // namespace

float Pica::float24(std::uint32_t raw) {
    raw &= 0xFFFFFF;
    const std::uint32_t sign = raw >> 23 & 1;
    const std::uint32_t exponent = raw >> 16 & 0x7F;
    const std::uint32_t mantissa = raw & 0xFFFF;
    if (exponent == 0) {
        return sign != 0 ? -0.0f : 0.0f;
    }
    if (exponent == 0x7F) {
        return std::bit_cast<float>(sign << 31 | 0x7F800000u);
    }
    return std::bit_cast<float>(sign << 31 | (exponent + 64) << 23 | mantissa << 7);
}

void Pica::ShaderUnit::upload_float(std::uint32_t word) {
    if (float_words < 4) {
        float_staging[float_words] = word;
    }
    ++float_words;
    if (float_words < (float_wide ? 4u : 3u)) {
        return;
    }
    float_words = 0;
    const auto& s = float_staging;
    Vec4 value{};
    if (float_wide) {
        value = {std::bit_cast<float>(s[3]), std::bit_cast<float>(s[2]), std::bit_cast<float>(s[1]), std::bit_cast<float>(s[0])};
    } else { // four 24-bit floats in three words, w first
        value = {float24(s[2] & 0xFFFFFF), float24((s[1] & 0xFFFF) << 8 | s[2] >> 24), float24((s[0] & 0xFF) << 16 | s[1] >> 16),
                 float24(s[0] >> 8)};
    }
    if (float_index < floats.size()) {
        floats[float_index] = value;
    }
    ++float_index;
}

void Pica::ShaderUnit::configure(std::uint32_t offset, std::uint32_t value) {
    if (offset == 0x00) {
        bools = static_cast<std::uint16_t>(value);
    } else if (offset >= 0x01 && offset <= 0x04) {
        for (std::size_t i = 0; i < 4; ++i) {
            integers[offset - 1][i] = static_cast<std::uint8_t>(value >> (i * 8));
        }
    } else if (offset == 0x0A) {
        entry = value & 0x1FF;
    } else if (offset == 0x10) {
        float_index = value & 0x7F;
        float_words = 0;
        float_wide = (value >> 31) != 0;
    } else if (offset >= 0x11 && offset <= 0x18) {
        upload_float(value);
    } else if (offset == 0x1B) {
        program_index = value & 0x1FF;
    } else if (offset >= 0x1C && offset <= 0x23) {
        if (program[program_index & 0x1FF] != value) {
            program[program_index & 0x1FF] = value;
            decoded.reset();
        }
        ++program_index;
    } else if (offset == 0x25) {
        descriptor_index = value & 0x7F;
    } else if (offset >= 0x26 && offset <= 0x2D) {
        if (descriptors[descriptor_index & 0x7F] != value) {
            descriptors[descriptor_index & 0x7F] = value;
            decoded.reset();
        }
        ++descriptor_index;
    }
}

namespace {

Pica::Operand operand_of(std::uint32_t reg, std::uint32_t index, std::uint32_t descriptor, std::uint32_t shift) {
    Pica::Operand o;
    o.file = reg < 0x10 ? 0 : reg < 0x20 ? 1 : 2;
    o.index = static_cast<std::uint8_t>(reg < 0x10 ? reg : reg < 0x20 ? reg - 0x10 : reg - 0x20);
    o.relative = o.file == 2 ? static_cast<std::uint8_t>(index) : 0;
    const std::uint32_t pattern = descriptor >> shift & 0xFF;
    for (std::uint32_t i = 0; i < 4; ++i) {
        o.swizzle[i] = static_cast<std::uint8_t>(pattern >> (6 - i * 2) & 3);
    }
    o.negate = (descriptor >> (shift - 1) & 1) != 0;
    o.plain = !o.negate && pattern == 0x1B;
    for (std::uint32_t i = 0; i < 4; ++i) {
        for (std::uint32_t byte = 0; byte < 4; ++byte) {
            o.shuffle[i * 4 + byte] = static_cast<std::uint8_t>(o.swizzle[i] * 4 + byte);
        }
    }
    o.sign = o.negate ? 0x80000000u : 0u;
    return o;
}

} // namespace

void Pica::ShaderUnit::copy_for_run(const ShaderUnit& from) {
    floats = from.floats;
    integers = from.integers;
    bools = from.bools;
    entry = from.entry;
    decoded = from.decoded;
}

void Pica::ShaderUnit::decode() {
    if (decoded != nullptr) {
        return;
    }
    // Titles load the same few programs over and over.
    static thread_local std::unordered_map<std::uint64_t, std::shared_ptr<const std::vector<Decoded>>> known;
    const std::uint64_t key = XXH3_64bits(program.data(), sizeof program) ^ XXH3_64bits(descriptors.data(), sizeof descriptors) * 0x9E3779B97F4A7C15ull;
    if (const auto found = known.find(key); found != known.end()) {
        decoded = found->second;
        return;
    }
    auto table = std::make_shared<std::vector<Decoded>>(program.size());
    for (std::size_t pc = 0; pc < program.size(); ++pc) {
        const std::uint32_t word = program[pc];
        const std::uint32_t op = word >> 26;
        Decoded& out = (*table)[pc];
        out.word = word;
        if (op >= 0x30) { // mad: the third source is the wide one in the inverted form
            const bool inverted = op < 0x38;
            const std::uint32_t d = descriptors[word & 0x1F];
            const std::uint32_t index = word >> 22 & 3;
            const std::uint32_t r1 = word >> 17 & 0x1F;
            const std::uint32_t r2 = inverted ? word >> 12 & 0x1F : word >> 10 & 0x7F;
            const std::uint32_t r3 = inverted ? word >> 5 & 0x7F : word >> 5 & 0x1F;
            out.a = operand_of(r1, 0, d, 5);
            out.b = operand_of(r2, inverted ? 0 : index, d, 14);
            out.c = operand_of(r3, inverted ? index : 0, d, 23);
            out.dest = static_cast<std::uint8_t>(word >> 24 & 0x1F);
            out.mask = static_cast<std::uint8_t>(d & 0xF);
        } else if (op < 0x20 || op == 0x2E || op == 0x2F) {
            const bool inverted = op >= 0x18 && op <= 0x1B;
            const std::uint32_t d = descriptors[word & 0x7F];
            const std::uint32_t index = word >> 19 & 3;
            const std::uint32_t r1 = inverted ? word >> 14 & 0x1F : word >> 12 & 0x7F;
            const std::uint32_t r2 = inverted ? word >> 7 & 0x7F : word >> 7 & 0x1F;
            out.a = operand_of(r1, inverted ? 0 : index, d, 5);
            out.b = operand_of(r2, inverted ? index : 0, d, 14);
            out.dest = static_cast<std::uint8_t>(word >> 21 & 0x1F);
            out.mask = static_cast<std::uint8_t>(d & 0xF);
        }
    }
    known.emplace(key, table);
    decoded = std::move(table);
}


#if defined(MHF_SHADER_VECTOR)
namespace {

// run_scalar, with each instruction's four lanes at once; the sums of the dot products keep the scalar order, so the
// results are the same to the bit.
void run_vector(const Pica::ShaderUnit& unit, const std::array<Vec4, 16>& input, std::array<Vec4, 16>& output, Pica::Emitter* emitter) {
    std::array<Vec4, 16> own;
    std::array<Vec4, 16>& temp = first_registers(emitter, own, output);
    std::array<std::int32_t, 3> address{};
    bool condition[2] = {false, false};
    Block blocks[16];
    int depth = 0;
    std::uint32_t pc = unit.entry;
    const Pica::Decoded* const code = unit.decoded->data();
    const float* const files[3] = {input[0].data(), temp[0].data(), unit.floats[0].data()};
    const __m128 one = _mm_set1_ps(1.0f);

    const auto operand = [&](const Pica::Operand& o) {
        const float* value = files[o.file] + o.index * 4;
        if (o.relative != 0) {
            const std::int32_t uniform = o.index + address[(o.relative - 1u) % 3];
            if (uniform < 0 || uniform >= 96) {
                return _mm_setzero_ps();
            }
            value = files[2] + uniform * 4;
        }
        const __m128 v = _mm_loadu_ps(value);
        if (o.plain) {
            return v;
        }
        return _mm_xor_ps(shuffle_bytes(v, o.shuffle.data()), _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(o.sign))));
    };
    const auto store = [&](std::uint32_t reg, std::uint32_t mask, __m128 value) {
        float* slot = reg < 0x10 ? output[reg].data() : reg < 0x20 ? temp[reg - 0x10].data() : nullptr;
        if (slot == nullptr) {
            return;
        }
        if (mask == 0xF) {
            _mm_storeu_ps(slot, value);
            return;
        }
        const __m128 keep = _mm_castsi128_ps(_mm_set_epi32(mask & 1 ? -1 : 0, mask & 2 ? -1 : 0, mask & 4 ? -1 : 0, mask & 8 ? -1 : 0));
        _mm_storeu_ps(slot, _mm_or_ps(_mm_and_ps(keep, value), _mm_andnot_ps(keep, _mm_loadu_ps(slot))));
    };
    const auto lanes = [](__m128 v) {
        Vec4 out;
        _mm_storeu_ps(out.data(), v);
        return out;
    };
    const auto enter = [&](std::uint32_t start, std::uint32_t count, std::uint32_t return_address) {
        if (depth < 16) {
            blocks[depth++] = {start + count, return_address, 0, 0, start, false};
        }
        return start;
    };
    const auto flow_condition = [&](std::uint32_t op, std::uint32_t word) {
        const bool bit = (unit.bools >> (word >> 22 & 15) & 1) != 0;
        switch (op) {
        case 0x24: return true;
        case 0x26: case 0x27: return bit;
        case 0x2D: return bit == ((word & 1) == 0);
        default: {
            const bool x = condition[0] == ((word >> 25 & 1) != 0);
            const bool y = condition[1] == ((word >> 24 & 1) != 0);
            switch (word >> 22 & 3) {
            case 0: return x || y;
            case 1: return x && y;
            case 2: return x;
            default: return y;
            }
        }
        }
    };

    for (std::uint32_t budget = 0; budget < 0x10000; ++budget) {
        while (depth > 0 && pc == blocks[depth - 1].end) {
            Block& top = blocks[depth - 1];
            address[2] += top.increment;
            if (top.repeat == 0) {
                pc = top.return_address;
                --depth;
            } else {
                --top.repeat;
                pc = top.start;
            }
        }
        if (pc >= kProgramWords) {
            return;
        }
        const std::uint32_t word = code[pc].word;
        const std::uint32_t op = word >> 26;
        std::uint32_t next = pc + 1;
        if (op >= 0x30) {
            const Pica::Decoded& n = code[pc];
            store(n.dest, n.mask, _mm_add_ps(multiply4(operand(n.a), operand(n.b)), operand(n.c)));
            pc = next;
            continue;
        }
        const std::uint32_t target = word >> 10 & 0xFFF;
        const std::uint32_t count = word & 0xFF;
        switch (op) {
        case 0x20:
        case 0x23:
            if (op == 0x20 || flow_condition(op, word)) {
                while (depth > 0) {
                    const Block block = blocks[--depth];
                    if (block.is_loop) {
                        next = block.return_address;
                        break;
                    }
                }
            }
            break;
        case 0x21: break;
        case 0x22: return;
        case 0x24: case 0x25: case 0x26:
            if (flow_condition(op, word)) {
                next = enter(target, count, pc + 1);
            }
            break;
        case 0x27: case 0x28:
            if (flow_condition(op, word)) {
                next = enter(pc + 1, target - std::min(pc + 1, target), target + count);
            } else {
                next = enter(target, count, target + count);
            }
            break;
        case 0x29: {
            const auto& i = unit.integers[word >> 22 & 3];
            address[2] = i[1];
            if (depth < 16) {
                blocks[depth++] = {target + 1, target + 1, i[0], static_cast<std::int8_t>(i[2]), pc + 1, true};
            }
            break;
        }
        case 0x2A:
            if (emitter != nullptr) {
                emitter->slots[emitter->slot] = output;
                if (emitter->completes) {
                    emitter->triangles.push_back(emitter->slots);
                }
            }
            break;
        case 0x2B:
            if (emitter != nullptr) {
                emitter->slot = std::min<std::uint32_t>(word >> 24 & 3, 2);
                emitter->completes = (word >> 23 & 1) != 0;
            }
            break;
        case 0x2C: case 0x2D:
            if (flow_condition(op, word)) {
                next = target;
            }
            break;
        default: {
            const Pica::Decoded& n = code[pc];
            const __m128 va = operand(n.a);
            const __m128 vb = operand(n.b);
            const std::uint32_t dest = n.dest;
            const std::uint32_t mask = n.mask;
            switch (op) {
            case 0x00: store(dest, mask, _mm_add_ps(va, vb)); break;
            case 0x01: case 0x02: case 0x03: case 0x18: {
                const Vec4 p = lanes(multiply4(va, vb));
                float sum = 0;
                sum += p[0];
                sum += p[1];
                sum += p[2];
                if (op == 0x02) sum += p[3];
                if (op == 0x03 || op == 0x18) sum += lanes(vb)[3];
                store(dest, mask, _mm_set1_ps(sum));
                break;
            }
            case 0x08: store(dest, mask, multiply4(va, vb)); break;
            case 0x09: case 0x1A: store(dest, mask, _mm_and_ps(_mm_cmpge_ps(va, vb), one)); break;
            case 0x0A: case 0x1B: store(dest, mask, _mm_and_ps(_mm_cmplt_ps(va, vb), one)); break;
            case 0x0C: store(dest, mask, _mm_max_ps(va, vb)); break;
            case 0x0D: store(dest, mask, _mm_min_ps(va, vb)); break;
            case 0x13: store(dest, mask, va); break;
            default: {
                const Vec4 a = lanes(va);
                const Vec4 b = lanes(vb);
                const auto all = [](float v) { return _mm_set1_ps(v); };
                switch (op) {
                case 0x04: case 0x19: store(dest, mask, _mm_setr_ps(1.0f, multiply(a[1], b[1]), a[2], b[3])); break;
                case 0x05: store(dest, mask, all(std::exp2(a[0]))); break;
                case 0x06: store(dest, mask, all(std::log2(a[0]))); break;
                case 0x07:
                    condition[0] = a[0] >= 0;
                    condition[1] = a[3] >= 0;
                    store(dest, mask, _mm_setr_ps(std::max(a[0], 0.0f), std::clamp(a[1], -127.9961f, 127.9961f), 0.0f, std::max(a[3], 0.0f)));
                    break;
                case 0x0B: store(dest, mask, _mm_setr_ps(std::floor(a[0]), std::floor(a[1]), std::floor(a[2]), std::floor(a[3]))); break;
                case 0x0E: store(dest, mask, all(1.0f / a[0])); break;
                case 0x0F: store(dest, mask, all(1.0f / std::sqrt(a[0]))); break;
                case 0x12:
                    if (mask & 8) address[0] = whole(a[0]);
                    if (mask & 4) address[1] = whole(a[1]);
                    break;
                case 0x2E: case 0x2F:
                    condition[0] = compare(word >> 24 & 7, a[0], b[0]);
                    condition[1] = compare(word >> 21 & 7, a[1], b[1]);
                    break;
                default: break;
                }
                break;
            }
            }
            break;
        }
        }
        pc = next;
    }
}

} // namespace
#endif


#if defined(MHF_SHADER_VECTOR)
namespace {

// Four vertices' registers, a vector per component: lane i is vertex i.
struct Soa {
    __m128 c[4];
};

Soa transpose_in(const Pica::ShaderUnit::Registers4& r, std::size_t reg) {
    __m128 a = _mm_loadu_ps(r[0][reg].data());
    __m128 b = _mm_loadu_ps(r[1][reg].data());
    __m128 c = _mm_loadu_ps(r[2][reg].data());
    __m128 d = _mm_loadu_ps(r[3][reg].data());
    transpose4(a, b, c, d);
    return {{a, b, c, d}};
}

void transpose_out(const Soa& s, Pica::ShaderUnit::Registers4& r, std::size_t reg) {
    __m128 a = s.c[0], b = s.c[1], c = s.c[2], d = s.c[3];
    transpose4(a, b, c, d);
    _mm_storeu_ps(r[0][reg].data(), a);
    _mm_storeu_ps(r[1][reg].data(), b);
    _mm_storeu_ps(r[2][reg].data(), c);
    _mm_storeu_ps(r[3][reg].data(), d);
}

// The lanes where `v` is below zero go to zero, as std::max(v, 0.0f) does, NaN and -0 included.
inline __m128 max0(__m128 v) { return _mm_andnot_ps(_mm_cmplt_ps(v, _mm_setzero_ps()), v); }
inline __m128 pick(__m128 mask, __m128 yes, __m128 no) { return _mm_or_ps(_mm_and_ps(mask, yes), _mm_andnot_ps(mask, no)); }

__m128 compare4(std::uint32_t mode, __m128 a, __m128 b) {
    switch (mode) {
    case 0: return _mm_cmpeq_ps(a, b);
    case 1: return _mm_cmpneq_ps(a, b);
    case 2: return _mm_cmplt_ps(a, b);
    case 3: return _mm_cmple_ps(a, b);
    case 4: return _mm_cmpgt_ps(a, b);
    case 5: return _mm_cmpge_ps(a, b);
    default: return _mm_castsi128_ps(_mm_set1_epi32(-1));
    }
}

template <typename F> __m128 per_lane(__m128 v, F f) {
    alignas(16) float x[4];
    _mm_store_ps(x, v);
    return _mm_setr_ps(f(x[0]), f(x[1]), f(x[2]), f(x[3]));
}

} // namespace

bool Pica::ShaderUnit::run4(const Registers4& input4, Registers4& output4) const {
    if (!kVector) {
        return false;
    }
    Soa in[16];
    Soa temp[16];
    Soa out[16];
    const __m128 zero = _mm_setzero_ps();
    const __m128 one = _mm_set1_ps(1.0f);
    for (std::size_t r = 0; r < 16; ++r) {
        in[r] = transpose_in(input4, r);
        temp[r] = {{zero, zero, zero, one}};
        out[r] = {{zero, zero, zero, zero}};
    }
    __m128i address01[2] = {_mm_setzero_si128(), _mm_setzero_si128()}; // a0 and a1, per lane
    std::int32_t loop_address = 0;                                     // aL, the same for every lane
    __m128 condition[2] = {zero, zero};                                // per lane
    // A block, as run_scalar's, or the two sides of an if the lanes disagree on: each side runs for its own lanes.
    struct Block4 {
        std::uint32_t end, return_address, repeat;
        std::int32_t increment;
        std::uint32_t start;
        bool is_loop;
        bool masked{};    // an if the lanes disagree on
        bool on_else{};   // its second side is running
        std::uint32_t else_start{}, else_count{};
        __m128 saved{};   // the lanes live before it
        __m128 taken{};   // the lanes that took the first side
    };
    Block4 blocks[16];
    int depth = 0;
    const __m128 every = _mm_castsi128_ps(_mm_set1_epi32(-1));
    __m128 live = every; // the lanes still running: all of them, except inside an if they disagree on
    bool all_live = true;
    std::uint32_t pc = entry;
    const Decoded* const code = decoded->data();

    // An operand's four components; a swizzle only picks which vectors.
    const auto operand = [&](const Operand& o) {
        Soa v;
        if (o.file == 2) {
            const std::uint32_t mode = o.relative;
            if (mode == 0 || mode == 3) { // the same uniform for every lane
                const std::int32_t u = static_cast<std::int32_t>(o.index) + (mode == 3 ? loop_address : 0);
                if (u < 0 || u >= 96) {
                    return Soa{{zero, zero, zero, zero}};
                }
                const Vec4& f = floats[static_cast<std::size_t>(u)];
                for (int k = 0; k < 4; ++k) {
                    v.c[k] = _mm_set1_ps(f[o.swizzle[static_cast<std::size_t>(k)]]);
                }
            } else { // a0 or a1: each vertex its own uniform
                alignas(16) std::int32_t lanes[4];
                _mm_store_si128(reinterpret_cast<__m128i*>(lanes), address01[mode - 1]);
                alignas(16) float g[4][4];
                const float outside = o.negate ? -0.0f : 0.0f; // zero once negated below, as run_scalar has it
                for (int l = 0; l < 4; ++l) {
                    const std::int32_t u = static_cast<std::int32_t>(o.index) + lanes[l];
                    for (int k = 0; k < 4; ++k) {
                        g[k][l] = u < 0 || u >= 96 ? outside : floats[static_cast<std::size_t>(u)][o.swizzle[static_cast<std::size_t>(k)]];
                    }
                }
                for (int k = 0; k < 4; ++k) {
                    v.c[k] = _mm_load_ps(g[k]);
                }
            }
        } else {
            const Soa& s = o.file == 0 ? in[o.index] : temp[o.index];
            for (int k = 0; k < 4; ++k) {
                v.c[k] = s.c[o.swizzle[static_cast<std::size_t>(k)]];
            }
        }
        if (o.negate) {
            const __m128 sign = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)));
            for (auto& c : v.c) {
                c = _mm_xor_ps(c, sign);
            }
        }
        return v;
    };
    const auto store = [&](std::uint32_t reg, std::uint32_t mask, const Soa& value) {
        Soa* slot = reg < 0x10 ? &out[reg] : reg < 0x20 ? &temp[reg - 0x10] : nullptr;
        if (slot == nullptr) {
            return;
        }
        for (int k = 0; k < 4; ++k) {
            if (mask & (8u >> k)) {
                slot->c[k] = all_live ? value.c[k] : pick(live, value.c[k], slot->c[k]);
            }
        }
    };
    const auto all = [](__m128 v) { return Soa{{v, v, v, v}}; };
    const auto enter = [&](std::uint32_t start, std::uint32_t count, std::uint32_t return_address) {
        if (depth < 16) {
            blocks[depth++] = {start + count, return_address, 0, 0, start, false};
        }
        return start;
    };
    // A flow instruction's condition: true or false for all four, or `split` when the lanes disagree.
    bool split = false;
    __m128 last_condition = every;
    const auto flow_condition = [&](std::uint32_t op, std::uint32_t word) {
        const bool bit = (bools >> (word >> 22 & 15) & 1) != 0;
        switch (op) {
        case 0x24: return true;
        case 0x26: case 0x27: return bit;
        case 0x2D: return bit == ((word & 1) == 0);
        default: {
            const __m128 want_x = (word >> 25 & 1) != 0 ? _mm_castsi128_ps(_mm_set1_epi32(-1)) : zero;
            const __m128 want_y = (word >> 24 & 1) != 0 ? _mm_castsi128_ps(_mm_set1_epi32(-1)) : zero;
            const __m128 x = _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_castps_si128(condition[0]), _mm_castps_si128(want_x)));
            const __m128 y = _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_castps_si128(condition[1]), _mm_castps_si128(want_y)));
            __m128 r;
            switch (word >> 22 & 3) {
            case 0: r = _mm_or_ps(x, y); break;
            case 1: r = _mm_and_ps(x, y); break;
            case 2: r = x; break;
            default: r = y; break;
            }
            last_condition = r;
            const int live_lanes = _mm_movemask_ps(live);
            const int lanes = _mm_movemask_ps(r) & live_lanes;
            if (lanes != 0 && lanes != live_lanes) {
                split = true;
            }
            return lanes == live_lanes;
        }
        }
    };

    for (std::uint32_t budget = 0; budget < 0x10000; ++budget) {
        while (depth > 0 && pc == blocks[depth - 1].end) {
            Block4& top = blocks[depth - 1];
            if (top.masked && !top.on_else) {
                top.on_else = true;
                live = _mm_andnot_ps(top.taken, top.saved);
                all_live = false;
                pc = top.else_start;
                top.end = top.else_start + top.else_count;
                continue;
            }
            loop_address += top.increment;
            if (top.masked) {
                live = top.saved;
                all_live = _mm_movemask_ps(live) == 0xF;
                pc = top.return_address;
                --depth;
            } else if (top.repeat == 0) {
                pc = top.return_address;
                --depth;
            } else {
                --top.repeat;
                pc = top.start;
            }
        }
        if (pc >= kProgramWords) {
            break;
        }
        const std::uint32_t word = code[pc].word;
        const std::uint32_t op = word >> 26;
        std::uint32_t next = pc + 1;
        if (op >= 0x30) {
            const Decoded& n = code[pc];
            const Soa a = operand(n.a);
            const Soa b = operand(n.b);
            const Soa c = operand(n.c);
            Soa r;
            for (int k = 0; k < 4; ++k) {
                r.c[k] = _mm_add_ps(multiply4(a.c[k], b.c[k]), c.c[k]);
            }
            store(n.dest, n.mask, r);
            pc = next;
            continue;
        }
        const std::uint32_t target = word >> 10 & 0xFFF;
        const std::uint32_t count = word & 0xFF;
        bool ended = false;
        switch (op) {
        case 0x20:
        case 0x23:
            if (!all_live) return false; // a break would leave its loop for some lanes only
            if (op == 0x20 || flow_condition(op, word)) {
                while (depth > 0) {
                    const Block4 block = blocks[--depth];
                    if (block.is_loop) {
                        next = block.return_address;
                        break;
                    }
                }
            }
            break;
        case 0x21: break;
        case 0x22:
            if (!all_live) return false;
            ended = true;
            break;
        case 0x24: case 0x25: case 0x26:
            if (flow_condition(op, word)) {
                next = enter(target, count, pc + 1);
            }
            break;
        case 0x27: case 0x28:
            if (flow_condition(op, word)) {
                next = enter(pc + 1, target - std::min(pc + 1, target), target + count);
            } else if (split && op == 0x28 && depth < 16) {
                split = false;
                Block4 b{target, target + count, 0, 0, pc + 1, false};
                b.masked = true;
                b.else_start = target;
                b.else_count = count;
                b.saved = live;
                b.taken = _mm_and_ps(last_condition, live);
                blocks[depth++] = b;
                live = b.taken;
                all_live = false;
                next = pc + 1;
            } else {
                next = enter(target, count, target + count);
            }
            break;
        case 0x29: {
            if (!all_live) return false; // aL is one for all lanes: a loop on one side would change it for the other side too
            const auto& i = integers[word >> 22 & 3];
            loop_address = i[1];
            if (depth < 16) {
                blocks[depth++] = {target + 1, target + 1, i[0], static_cast<std::int8_t>(i[2]), pc + 1, true};
            }
            break;
        }
        case 0x2A: case 0x2B: // emit and setemit: a geometry shader's, never run four at a time
            return false;
        case 0x2C: case 0x2D:
            if (flow_condition(op, word)) {
                next = target;
            }
            break;
        default: {
            const Decoded& n = code[pc];
            const Soa a = operand(n.a);
            const Soa b = operand(n.b);
            const std::uint32_t dest = n.dest;
            const std::uint32_t mask = n.mask;
            Soa r{};
            switch (op) {
            case 0x00: for (int k = 0; k < 4; ++k) r.c[k] = _mm_add_ps(a.c[k], b.c[k]); store(dest, mask, r); break;
            case 0x01: case 0x02: case 0x03: case 0x18: {
                __m128 sum = _mm_add_ps(zero, multiply4(a.c[0], b.c[0]));
                sum = _mm_add_ps(sum, multiply4(a.c[1], b.c[1]));
                sum = _mm_add_ps(sum, multiply4(a.c[2], b.c[2]));
                if (op == 0x02) sum = _mm_add_ps(sum, multiply4(a.c[3], b.c[3]));
                if (op == 0x03 || op == 0x18) sum = _mm_add_ps(sum, b.c[3]);
                store(dest, mask, all(sum));
                break;
            }
            case 0x04: case 0x19: store(dest, mask, Soa{{one, multiply4(a.c[1], b.c[1]), a.c[2], b.c[3]}}); break;
            case 0x05: store(dest, mask, all(per_lane(a.c[0], [](float x) { return std::exp2(x); }))); break;
            case 0x06: store(dest, mask, all(per_lane(a.c[0], [](float x) { return std::log2(x); }))); break;
            case 0x07: { // litp
                condition[0] = pick(live, _mm_cmpge_ps(a.c[0], zero), condition[0]);
                condition[1] = pick(live, _mm_cmpge_ps(a.c[3], zero), condition[1]);
                const __m128 lo = _mm_set1_ps(-127.9961f);
                const __m128 hi = _mm_set1_ps(127.9961f);
                const __m128 y = pick(_mm_cmplt_ps(a.c[1], lo), lo, pick(_mm_cmplt_ps(hi, a.c[1]), hi, a.c[1]));
                store(dest, mask, Soa{{max0(a.c[0]), y, zero, max0(a.c[3])}});
                break;
            }
            case 0x08: for (int k = 0; k < 4; ++k) r.c[k] = multiply4(a.c[k], b.c[k]); store(dest, mask, r); break;
            case 0x09: case 0x1A: for (int k = 0; k < 4; ++k) r.c[k] = _mm_and_ps(_mm_cmpge_ps(a.c[k], b.c[k]), one); store(dest, mask, r); break;
            case 0x0A: case 0x1B: for (int k = 0; k < 4; ++k) r.c[k] = _mm_and_ps(_mm_cmplt_ps(a.c[k], b.c[k]), one); store(dest, mask, r); break;
            case 0x0B: for (int k = 0; k < 4; ++k) r.c[k] = per_lane(a.c[k], [](float x) { return std::floor(x); }); store(dest, mask, r); break;
            case 0x0C: for (int k = 0; k < 4; ++k) r.c[k] = _mm_max_ps(a.c[k], b.c[k]); store(dest, mask, r); break;
            case 0x0D: for (int k = 0; k < 4; ++k) r.c[k] = _mm_min_ps(a.c[k], b.c[k]); store(dest, mask, r); break;
            case 0x0E: store(dest, mask, all(_mm_div_ps(one, a.c[0]))); break;
            case 0x0F: store(dest, mask, all(_mm_div_ps(one, _mm_sqrt_ps(a.c[0])))); break;
            case 0x12: { // mova
                const __m128i keep = _mm_castps_si128(live);
                const auto set = [&](__m128i& reg, __m128i value) { reg = _mm_or_si128(_mm_and_si128(keep, value), _mm_andnot_si128(keep, reg)); };
                if (mask & 8) set(address01[0], _mm_cvttps_epi32(a.c[0]));
                if (mask & 4) set(address01[1], _mm_cvttps_epi32(a.c[1]));
                break;
            }
            case 0x13: store(dest, mask, a); break;
            case 0x2E: case 0x2F:
                condition[0] = pick(live, compare4(word >> 24 & 7, a.c[0], b.c[0]), condition[0]);
                condition[1] = pick(live, compare4(word >> 21 & 7, a.c[1], b.c[1]), condition[1]);
                break;
            default: break;
            }
            break;
        }
        }
        if (split) {
            return false;
        }
        if (ended) {
            break;
        }
        pc = next;
    }
    for (std::size_t r = 0; r < 16; ++r) {
        transpose_out(out[r], output4, r);
    }
    return true;
}
#else
bool Pica::ShaderUnit::run4(const Registers4&, Registers4&) const { return false; }
#endif

void Pica::ShaderUnit::run(const std::array<Vec4, 16>& input, std::array<Vec4, 16>& output, Emitter* emitter) const {
#if defined(MHF_SHADER_VECTOR)
    if (kVector) {
        run_vector(*this, input, output, emitter);
        return;
    }
#endif
    run_scalar(input, output, emitter);
}

void Pica::ShaderUnit::run_scalar(const std::array<Vec4, 16>& input, std::array<Vec4, 16>& output, Emitter* emitter) const {
    std::array<Vec4, 16> own;
    std::array<Vec4, 16>& temp = first_registers(emitter, own, output);
    std::array<std::int32_t, 3> address{};
    bool condition[2] = {false, false};
    Block blocks[16];
    int depth = 0;
    std::uint32_t pc = entry;
    const Decoded* const code = decoded->data();

    const Vec4* const files[3] = {input.data(), temp.data(), floats.data()};
    const auto operand = [&](const Operand& o) {
        const Vec4* value = files[o.file] + o.index;
        if (o.relative != 0) {
            const std::int32_t uniform = o.index + address[(o.relative - 1u) % 3];
            if (uniform < 0 || uniform >= 96) {
                return Vec4{0, 0, 0, 0};
            }
            value = files[2] + uniform;
        }
        if (o.plain) {
            return *value;
        }
        const float sign = o.negate ? -1.0f : 1.0f;
        const Vec4& v = *value;
        return Vec4{sign * v[o.swizzle[0]], sign * v[o.swizzle[1]], sign * v[o.swizzle[2]], sign * v[o.swizzle[3]]};
    };
    const auto store = [&](std::uint32_t reg, std::uint32_t mask, const Vec4& value) {
        Vec4* slot = reg < 0x10 ? &output[reg] : reg < 0x20 ? &temp[reg - 0x10] : nullptr;
        if (slot == nullptr) {
            return;
        }
        for (std::uint32_t i = 0; i < 4; ++i) {
            if (mask & (8u >> i)) {
                (*slot)[i] = value[i];
            }
        }
    };
    const auto enter = [&](std::uint32_t start, std::uint32_t count, std::uint32_t return_address) {
        if (depth < 16) {
            blocks[depth++] = {start + count, return_address, 0, 0, start, false};
        }
        return start;
    };
    const auto flow_condition = [&](std::uint32_t op, std::uint32_t word) {
        const bool bit = (bools >> (word >> 22 & 15) & 1) != 0;
        switch (op) {
        case 0x24: return true;                     // call
        case 0x26: case 0x27: return bit;           // callu, ifu
        case 0x2D: return bit == ((word & 1) == 0); // jmpu tests either way
        default: {
            const bool x = condition[0] == ((word >> 25 & 1) != 0);
            const bool y = condition[1] == ((word >> 24 & 1) != 0);
            switch (word >> 22 & 3) {
            case 0: return x || y;
            case 1: return x && y;
            case 2: return x;
            default: return y;
            }
        }
        }
    };

    for (std::uint32_t budget = 0; budget < 0x10000; ++budget) {
        while (depth > 0 && pc == blocks[depth - 1].end) {
            Block& top = blocks[depth - 1];
            address[2] += top.increment;
            if (top.repeat == 0) {
                pc = top.return_address;
                --depth;
            } else {
                --top.repeat;
                pc = top.start;
            }
        }
        if (pc >= kProgramWords) {
            return;
        }
        const std::uint32_t word = code[pc].word;
        const std::uint32_t op = word >> 26;
        std::uint32_t next = pc + 1;
        if (op >= 0x30) { // mad: the third source is the wide one in the inverted form
            const Decoded& n = code[pc];
            const Vec4 a = operand(n.a);
            const Vec4 b = operand(n.b);
            const Vec4 c = operand(n.c);
            store(n.dest, n.mask,
                  {multiply(a[0], b[0]) + c[0], multiply(a[1], b[1]) + c[1], multiply(a[2], b[2]) + c[2], multiply(a[3], b[3]) + c[3]});
            pc = next;
            continue;
        }
        const std::uint32_t target = word >> 10 & 0xFFF;
        const std::uint32_t count = word & 0xFF;
        switch (op) {
        case 0x20: // break
        case 0x23: // breakc
            if (op == 0x20 || flow_condition(op, word)) {
                while (depth > 0) {
                    const Block block = blocks[--depth];
                    if (block.is_loop) {
                        next = block.return_address;
                        break;
                    }
                }
            }
            break;
        case 0x21: break;  // nop
        case 0x22: return; // end
        case 0x24: case 0x25: case 0x26: // call, callc, callu
            if (flow_condition(op, word)) {
                next = enter(target, count, pc + 1);
            }
            break;
        case 0x27: case 0x28: // ifu, ifc
            if (flow_condition(op, word)) {
                next = enter(pc + 1, target - std::min(pc + 1, target), target + count);
            } else {
                next = enter(target, count, target + count);
            }
            break;
        case 0x29: { // loop
            const auto& i = integers[word >> 22 & 3];
            address[2] = i[1];
            if (depth < 16) {
                blocks[depth++] = {target + 1, target + 1, i[0], static_cast<std::int8_t>(i[2]), pc + 1, true};
            }
            break;
        }
        case 0x2A: // emit
            if (emitter != nullptr) {
                emitter->slots[emitter->slot] = output;
                if (emitter->completes) {
                    emitter->triangles.push_back(emitter->slots);
                }
            }
            break;
        case 0x2B: // setemit
            if (emitter != nullptr) {
                emitter->slot = std::min<std::uint32_t>(word >> 24 & 3, 2);
                emitter->completes = (word >> 23 & 1) != 0;
            }
            break;
        case 0x2C: case 0x2D: // jmpc, jmpu
            if (flow_condition(op, word)) {
                next = target;
            }
            break;
        default: {
            const Decoded& n = code[pc];
            const Vec4 a = operand(n.a);
            const Vec4 b = operand(n.b);
            const std::uint32_t dest = n.dest;
            const std::uint32_t mask = n.mask;
            const auto all = [](float v) { return Vec4{v, v, v, v}; };
            const auto each = [&](auto f) { return Vec4{f(a[0], b[0]), f(a[1], b[1]), f(a[2], b[2]), f(a[3], b[3])}; };
            switch (op) {
            case 0x00: store(dest, mask, each([](float x, float y) { return x + y; })); break;
            case 0x01: store(dest, mask, all(dot(a, b, 3))); break;
            case 0x02: store(dest, mask, all(dot(a, b, 4))); break;
            case 0x03: case 0x18: store(dest, mask, all(dot(a, b, 3) + b[3])); break;
            case 0x04: case 0x19: store(dest, mask, {1.0f, multiply(a[1], b[1]), a[2], b[3]}); break;
            case 0x05: store(dest, mask, all(std::exp2(a[0]))); break;
            case 0x06: store(dest, mask, all(std::log2(a[0]))); break;
            case 0x07: // litp
                condition[0] = a[0] >= 0;
                condition[1] = a[3] >= 0;
                store(dest, mask, {std::max(a[0], 0.0f), std::clamp(a[1], -127.9961f, 127.9961f), 0.0f, std::max(a[3], 0.0f)});
                break;
            case 0x08: store(dest, mask, each(multiply)); break;
            case 0x09: case 0x1A: store(dest, mask, each([](float x, float y) { return x >= y ? 1.0f : 0.0f; })); break;
            case 0x0A: case 0x1B: store(dest, mask, each([](float x, float y) { return x < y ? 1.0f : 0.0f; })); break;
            case 0x0B: store(dest, mask, {std::floor(a[0]), std::floor(a[1]), std::floor(a[2]), std::floor(a[3])}); break;
            case 0x0C: store(dest, mask, each([](float x, float y) { return x > y ? x : y; })); break;
            case 0x0D: store(dest, mask, each([](float x, float y) { return x < y ? x : y; })); break;
            case 0x0E: store(dest, mask, all(1.0f / a[0])); break;
            case 0x0F: store(dest, mask, all(1.0f / std::sqrt(a[0]))); break;
            case 0x12: // mova
                if (mask & 8) address[0] = whole(a[0]);
                if (mask & 4) address[1] = whole(a[1]);
                break;
            case 0x13: store(dest, mask, a); break;
            case 0x2E: case 0x2F: // cmp
                condition[0] = compare(word >> 24 & 7, a[0], b[0]);
                condition[1] = compare(word >> 21 & 7, a[1], b[1]);
                break;
            default: break;
            }
            break;
        }
        }
        pc = next;
    }
}

} // namespace mhf::ctr
