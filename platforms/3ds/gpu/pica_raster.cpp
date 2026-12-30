// The PICA200's rasterizer (docs/15-mh4u-plan.md, M2): triangles assembled, clipped and filled through the texture
// units, the six combiner stages and the output merger, into tiled buffers in guest memory.

#include "sampler.hpp"
#include "pica.hpp"

#include "guest_memory.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>

namespace mhf::ctr {

namespace {

using Vec4 = Pica::Vec4;
using Vertex = Pica::Vertex;

constexpr std::uint32_t kFaceCulling = 0x040;
constexpr std::uint32_t kViewportWidth = 0x041;
constexpr std::uint32_t kViewportHeight = 0x043;
constexpr std::uint32_t kDepthRange = 0x04D;
constexpr std::uint32_t kDepthNear = 0x04E;
constexpr std::uint32_t kViewportXy = 0x068;
constexpr std::uint32_t kDepthMapEnable = 0x06D;
constexpr std::uint32_t kTextureConfig = 0x080;
constexpr std::uint32_t kColorOperation = 0x100;
constexpr std::uint32_t kBlendFunc = 0x101;
constexpr std::uint32_t kLogicOp = 0x102;
constexpr std::uint32_t kBlendColor = 0x103;
constexpr std::uint32_t kAlphaTest = 0x104;
constexpr std::uint32_t kStencilTest = 0x105;
constexpr std::uint32_t kStencilOp = 0x106;
constexpr std::uint32_t kDepthColorMask = 0x107;
constexpr std::uint32_t kColorWrite = 0x113;
constexpr std::uint32_t kDepthWrite = 0x115;
constexpr std::uint32_t kDepthFormat = 0x116;
constexpr std::uint32_t kColorFormat = 0x117;
constexpr std::uint32_t kDepthAddress = 0x11C;
constexpr std::uint32_t kColorAddress = 0x11D;
constexpr std::uint32_t kDimensions = 0x11E;
constexpr std::uint32_t kPrimitiveConfig = 0x25E;
constexpr std::uint32_t kTevStages[6] = {0x0C0, 0x0C8, 0x0D0, 0x0D8, 0x0F0, 0x0F8};
constexpr std::uint32_t kTevUpdateBuffer = 0x0E0;
constexpr std::uint32_t kFogColor = 0x0E1;
constexpr std::uint32_t kTevBufferColor = 0x0FD;
constexpr std::uint32_t kTextureUnits[3] = {0x081, 0x091, 0x099};

std::uint32_t morton(std::uint32_t x, std::uint32_t y) {
    static constexpr std::uint32_t xs[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
    static constexpr std::uint32_t ys[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
    return xs[x & 7] + ys[y & 7];
}

// A pixel's place in a tiled picture, in pixels.
std::uint32_t tiled(std::uint32_t x, std::uint32_t y, std::uint32_t width) {
    return ((y / 8) * (width / 8) + x / 8) * 64 + morton(x, y);
}

std::uint8_t expand4(std::uint32_t v) { return static_cast<std::uint8_t>(v << 4 | v); }
std::uint8_t expand5(std::uint32_t v) { return static_cast<std::uint8_t>(v << 3 | v >> 2); }
std::uint8_t expand6(std::uint32_t v) { return static_cast<std::uint8_t>(v << 2 | v >> 4); }

struct Texel {
    std::uint8_t r, g, b, a;
};

// Bits per texel of each texture format: RGBA8, RGB8, RGB5A1, RGB565, RGBA4, LA8, HILO8, L8, A8, LA4, L4, A4, ETC1,
// ETC1A4.
constexpr std::uint32_t kTextureBits[14] = {32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8};

constexpr int kEtc1Modifiers[8][4] = {{2, 8, -2, -8},     {5, 17, -5, -17},   {9, 29, -9, -29},    {13, 42, -13, -42},
                                      {18, 60, -18, -60}, {24, 80, -24, -80}, {33, 106, -33, -106}, {47, 183, -47, -183}};

Texel etc1(const std::uint8_t* block, std::uint32_t x, std::uint32_t y) {
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    std::memcpy(&low, block, 4);
    std::memcpy(&high, block + 4, 4);
    const bool flip = (high & 1) != 0;
    const bool diff = (high & 2) != 0;
    const bool first = flip ? y < 2 : x < 2;
    int base[3];
    if (diff) {
        const auto extend3 = [](std::uint32_t v) { return (v & 4) != 0 ? static_cast<int>(v) - 8 : static_cast<int>(v); };
        const std::uint32_t shifts[3] = {27, 19, 11};
        for (int i = 0; i < 3; ++i) {
            int value = static_cast<int>(high >> shifts[i] & 0x1F);
            if (!first) {
                value = std::clamp(value + extend3(high >> (shifts[i] - 3) & 7), 0, 31);
            }
            base[i] = expand5(static_cast<std::uint32_t>(value));
        }
    } else {
        const std::uint32_t shifts[3] = {28, 20, 12};
        for (int i = 0; i < 3; ++i) {
            base[i] = expand4(high >> (shifts[i] - (first ? 0 : 4)) & 0xF);
        }
    }
    const std::uint32_t table = first ? high >> 5 & 7 : high >> 2 & 7;
    const std::uint32_t pixel = x * 4 + y; // the index planes run down the columns
    const std::uint32_t index = (low >> (pixel + 16) & 1) << 1 | (low >> pixel & 1);
    const int delta = kEtc1Modifiers[table][index];
    return {static_cast<std::uint8_t>(std::clamp(base[0] + delta, 0, 255)), static_cast<std::uint8_t>(std::clamp(base[1] + delta, 0, 255)),
            static_cast<std::uint8_t>(std::clamp(base[2] + delta, 0, 255)), 255};
}

Texel read_texel(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t x, std::uint32_t y) {
    if (format >= 12) { // ETC1: 8 x 8 tiles of four 4 x 4 blocks
        const std::uint32_t block_size = format == 13 ? 16 : 8;
        const std::uint32_t tile = (y / 8) * std::max(width / 8, 1u) + x / 8;
        const std::uint32_t sub = (x % 8) / 4 + 2 * ((y % 8) / 4);
        const std::uint8_t* block = data + static_cast<std::size_t>(tile * 4 + sub) * block_size;
        if (format == 12) {
            return etc1(block, x % 4, y % 4);
        }
        Texel t = etc1(block + 8, x % 4, y % 4);
        std::uint64_t alpha = 0;
        std::memcpy(&alpha, block, 8);
        t.a = expand4(static_cast<std::uint32_t>(alpha >> ((x % 4 * 4 + y % 4) * 4)) & 0xF);
        return t;
    }
    const std::uint32_t at = tiled(x, y, width);
    const std::uint32_t bits = kTextureBits[format];
    if (bits == 4) {
        const std::uint8_t byte = data[at / 2];
        const std::uint32_t nibble = (at & 1) != 0 ? byte >> 4 : byte & 0xF;
        const std::uint8_t v = expand4(nibble);
        return format == 10 ? Texel{v, v, v, 255} : Texel{0, 0, 0, v};
    }
    const std::uint8_t* b = data + static_cast<std::size_t>(at) * (bits / 8);
    const std::uint32_t v = b[0] | (bits >= 16 ? b[1] << 8 : 0);
    switch (format) {
    case 0: return {b[3], b[2], b[1], b[0]};
    case 1: return {b[2], b[1], b[0], 255};
    case 2: return {expand5(v >> 11 & 31), expand5(v >> 6 & 31), expand5(v >> 1 & 31), static_cast<std::uint8_t>((v & 1) * 255)};
    case 3: return {expand5(v >> 11 & 31), expand6(v >> 5 & 63), expand5(v & 31), 255};
    case 4: return {expand4(v >> 12 & 15), expand4(v >> 8 & 15), expand4(v >> 4 & 15), expand4(v & 15)};
    case 5: return {b[1], b[1], b[1], b[0]};
    case 6: return {0, b[1], b[0], 255};
    case 7: return {b[0], b[0], b[0], 255};
    case 8: return {0, 0, 0, b[0]};
    default: return {expand4(b[0] >> 4), expand4(b[0] >> 4), expand4(b[0] >> 4), expand4(b[0] & 15)};
    }
}

struct Texture {
    const std::uint8_t* data{};
    std::uint32_t format{};
    std::uint32_t width{};
    std::uint32_t height{};
    bool linear{};
    std::uint32_t wrap_s{};
    std::uint32_t wrap_t{};
    Vec4 border{};
    // The sizes it has, each half the last and after it in memory, and how a unit goes between them.
    std::uint32_t levels{1};
    std::array<std::size_t, 12> level_start{};
    float lod_bias{};
    float lod_min{};
    float lod_max{};
    bool min_linear{};
    bool between{};

    // Wraps: 0 clamp to edge, 1 clamp to border, 2 repeat, 3 mirrored repeat.
    static int wrap(std::uint32_t mode, int c, int size) {
        switch (mode) {
        case 0: case 1: case 4: case 5: return std::clamp(c, 0, size - 1);
        case 3: {
            const int period = ((c % (size * 2)) + size * 2) % (size * 2);
            return period < size ? period : size * 2 - 1 - period;
        }
        default: return ((c % size) + size) % size;
        }
    }

    Vec4 texel(std::uint32_t level, int x, int y) const {
        const int w = static_cast<int>(width >> level);
        const int h = static_cast<int>(height >> level);
        if (((wrap_s & 3) == 1 && (x < 0 || x >= w)) || ((wrap_t & 3) == 1 && (y < 0 || y >= h))) {
            return border;
        }
        const Texel t = read_texel(data + level_start[level], format, width >> level, static_cast<std::uint32_t>(wrap(wrap_s, x, w)),
                                   static_cast<std::uint32_t>(wrap(wrap_t, y, h)));
        return {t.r / 255.0f, t.g / 255.0f, t.b / 255.0f, t.a / 255.0f};
    }

    Vec4 sample(float u, float v) const { return sample_level(0, u, v, linear); }

    // Samples where the coordinates change by about 2^level texels from one pixel to the next.
    Vec4 sample_at(float u, float v, float level) const {
        level = std::clamp(level + lod_bias, lod_min, lod_max);
        if (!(level > 0)) { // magnified, or no rate to tell
            return sample(u, v);
        }
        if (!between) {
            return sample_level(static_cast<std::uint32_t>(std::ceil(level + 0.5f) - 1), u, v, min_linear);
        }
        const auto larger = static_cast<std::uint32_t>(std::floor(level));
        const std::uint32_t smaller = std::min(larger + 1, static_cast<std::uint32_t>(lod_max));
        const float mix = level - static_cast<float>(larger);
        const Vec4 a = sample_level(larger, u, v, min_linear);
        const Vec4 b = sample_level(smaller, u, v, min_linear);
        return {a[0] + (b[0] - a[0]) * mix, a[1] + (b[1] - a[1]) * mix, a[2] + (b[2] - a[2]) * mix, a[3] + (b[3] - a[3]) * mix};
    }

    Vec4 sample_level(std::uint32_t level, float u, float v, bool filtered) const {
        // v = 0 is the bottom row.
        float fx = u * static_cast<float>(width >> level);
        float fy = (1.0f - v) * static_cast<float>(height >> level);
        if (!filtered) {
            return texel(level, static_cast<int>(std::floor(fx)), static_cast<int>(std::floor(fy)));
        }
        fx -= 0.5f;
        fy -= 0.5f;
        const float x0 = std::floor(fx);
        const float y0 = std::floor(fy);
        const float tx = fx - x0;
        const float ty = fy - y0;
        const int ix = static_cast<int>(x0);
        const int iy = static_cast<int>(y0);
        const Vec4 a = texel(level, ix, iy);
        const Vec4 b = texel(level, ix + 1, iy);
        const Vec4 c = texel(level, ix, iy + 1);
        const Vec4 d = texel(level, ix + 1, iy + 1);
        Vec4 out;
        for (std::size_t i = 0; i < 4; ++i) {
            const float top = a[i] + (b[i] - a[i]) * tx;
            const float bottom = c[i] + (d[i] - c[i]) * tx;
            out[i] = top + (bottom - top) * ty;
        }
        return out;
    }
};

struct Stage {
    std::uint32_t color_source[3];
    std::uint32_t alpha_source[3];
    std::uint32_t color_operand[3];
    std::uint32_t alpha_operand[3];
    std::uint32_t color_op;
    std::uint32_t alpha_op;
    Vec4 constant;
    float color_scale;
    float alpha_scale;
    bool passthrough;
};

Vec4 unpack(std::uint32_t v) {
    return {(v & 0xFF) / 255.0f, (v >> 8 & 0xFF) / 255.0f, (v >> 16 & 0xFF) / 255.0f, (v >> 24 & 0xFF) / 255.0f};
}

std::array<float, 3> color_operand(const Vec4& s, std::uint32_t operand) {
    switch (operand) {
    case 0x1: return {1 - s[0], 1 - s[1], 1 - s[2]};
    case 0x2: return {s[3], s[3], s[3]};
    case 0x3: return {1 - s[3], 1 - s[3], 1 - s[3]};
    case 0x4: return {s[0], s[0], s[0]};
    case 0x5: return {1 - s[0], 1 - s[0], 1 - s[0]};
    case 0x8: return {s[1], s[1], s[1]};
    case 0x9: return {1 - s[1], 1 - s[1], 1 - s[1]};
    case 0xC: return {s[2], s[2], s[2]};
    case 0xD: return {1 - s[2], 1 - s[2], 1 - s[2]};
    default: return {s[0], s[1], s[2]};
    }
}

float alpha_operand(const Vec4& s, std::uint32_t operand) {
    switch (operand) {
    case 0x1: return 1 - s[3];
    case 0x2: return s[0];
    case 0x3: return 1 - s[0];
    case 0x4: return s[1];
    case 0x5: return 1 - s[1];
    case 0x6: return s[2];
    case 0x7: return 1 - s[2];
    default: return s[3];
    }
}

float combine(std::uint32_t op, float a, float b, float c) {
    switch (op) {
    case 0: return a;
    case 1: return a * b;
    case 2: return std::min(a + b, 1.0f);
    case 3: return std::clamp(a + b - 0.5f, 0.0f, 1.0f);
    case 4: return a * c + b * (1 - c);
    case 5: return std::max(a - b, 0.0f);
    case 8: return std::min(a * b + c, 1.0f);
    case 9: return std::min(a + b, 1.0f) * c;
    default: return a;
    }
}

bool compare(std::uint32_t function, std::uint32_t value, std::uint32_t reference) {
    switch (function & 7) {
    case 0: return false;
    case 1: return true;
    case 2: return value == reference;
    case 3: return value != reference;
    case 4: return value < reference;
    case 5: return value <= reference;
    case 6: return value > reference;
    default: return value >= reference;
    }
}

float blend_factor(std::uint32_t factor, std::size_t channel, const Vec4& s, const Vec4& d, const Vec4& k) {
    switch (factor & 15) {
    case 0: return 0;
    case 1: return 1;
    case 2: return s[channel];
    case 3: return 1 - s[channel];
    case 4: return d[channel];
    case 5: return 1 - d[channel];
    case 6: return s[3];
    case 7: return 1 - s[3];
    case 8: return d[3];
    case 9: return 1 - d[3];
    case 10: return k[channel];
    case 11: return 1 - k[channel];
    case 12: return k[3];
    case 13: return 1 - k[3];
    case 14: return channel == 3 ? 1.0f : std::min(s[3], 1 - d[3]);
    default: return 1;
    }
}

float blend_equation(std::uint32_t equation, float s, float sf, float d, float df) {
    float out = 0;
    switch (equation & 7) {
    case 1: out = s * sf - d * df; break;
    case 2: out = d * df - s * sf; break;
    case 3: out = std::min(s, d); break;
    case 4: out = std::max(s, d); break;
    default: out = s * sf + d * df; break;
    }
    return std::clamp(out, 0.0f, 1.0f);
}

std::uint8_t stencil_apply(std::uint32_t op, std::uint8_t value, std::uint8_t reference) {
    switch (op & 7) {
    case 1: return 0;
    case 2: return reference;
    case 3: return value == 255 ? 255 : static_cast<std::uint8_t>(value + 1);
    case 4: return value == 0 ? 0 : static_cast<std::uint8_t>(value - 1);
    case 5: return static_cast<std::uint8_t>(~value);
    case 6: return static_cast<std::uint8_t>(value + 1);
    case 7: return static_cast<std::uint8_t>(value - 1);
    default: return value;
    }
}

// Color buffer formats: 0 RGBA8, 1 RGB8, 2 RGB5A1, 3 RGB565, 4 RGBA4.
std::uint32_t buffer_bytes(std::uint32_t format) { return format == 0 ? 4 : format == 1 ? 3 : 2; }

Texel color_read(const std::uint8_t* p, std::uint32_t format) {
    const std::uint32_t v = p[0] | p[1] << 8;
    switch (format) {
    case 0: return {p[3], p[2], p[1], p[0]};
    case 1: return {p[2], p[1], p[0], 255};
    case 2: return {expand5(v >> 11 & 31), expand5(v >> 6 & 31), expand5(v >> 1 & 31), static_cast<std::uint8_t>((v & 1) * 255)};
    case 3: return {expand5(v >> 11 & 31), expand6(v >> 5 & 63), expand5(v & 31), 255};
    default: return {expand4(v >> 12 & 15), expand4(v >> 8 & 15), expand4(v >> 4 & 15), expand4(v & 15)};
    }
}

void color_write(std::uint8_t* p, std::uint32_t format, Texel c) {
    std::uint32_t v = 0;
    switch (format) {
    case 0: p[0] = c.a; p[1] = c.b; p[2] = c.g; p[3] = c.r; return;
    case 1: p[0] = c.b; p[1] = c.g; p[2] = c.r; return;
    case 2: v = static_cast<std::uint32_t>(c.r >> 3) << 11 | static_cast<std::uint32_t>(c.g >> 3) << 6 | static_cast<std::uint32_t>(c.b >> 3) << 1 | c.a >> 7; break;
    case 3: v = static_cast<std::uint32_t>(c.r >> 3) << 11 | static_cast<std::uint32_t>(c.g >> 2) << 5 | c.b >> 3; break;
    default: v = static_cast<std::uint32_t>(c.r >> 4) << 12 | static_cast<std::uint32_t>(c.g >> 4) << 8 | static_cast<std::uint32_t>(c.b >> 4) << 4 | c.a >> 4; break;
    }
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
}

// Threads that fill a draw together, each taking bands of rows: a pixel belongs to one band, so its triangles still land
// in order, and two threads never touch the same pixel.
class Workers {
public:
    Workers() {
        const unsigned cores = std::thread::hardware_concurrency();
        const unsigned count = cores > 3 ? std::min(cores - 2, 11u) : 0;
        for (unsigned i = 0; i < count; ++i) {
            threads_.emplace_back([this] { work(); });
        }
    }
    Workers(const Workers&) = delete;
    Workers& operator=(const Workers&) = delete;
    ~Workers() {
        {
            std::lock_guard lock(mutex_);
            quit_ = true;
        }
        wake_.notify_all();
        for (auto& t : threads_) {
            t.join();
        }
    }

    // Runs `band(i)` for every i below `count`, on this thread too, and returns once all are done.
    void run(int count, const std::function<void(int)>& band) {
        begin(count, band);
        end();
    }

    // The same in two steps, this thread free in between.
    void begin(int count, const std::function<void(int)>& band) {
        {
            std::lock_guard lock(mutex_);
            job_ = &band;
            count_ = count;
            next_.store(0);
            running_ = static_cast<int>(threads_.size());
            ++generation_;
        }
        wake_.notify_all();
    }
    void end() {
        take();
        std::unique_lock lock(mutex_);
        done_.wait(lock, [this] { return running_ == 0; });
        job_ = nullptr;
    }

    [[nodiscard]] bool any() const noexcept { return !threads_.empty(); }

    // Pieces published while this thread goes on making more: stream_add() says `count` more are there, and the
    // threads take them as they come. stream_end() takes what is left here and returns once all are done.
    void stream_begin(const std::function<void(int)>& piece) {
        {
            std::lock_guard lock(mutex_);
            job_ = &piece;
            streaming_ = true;
            closed_ = false;
            published_.store(0);
            next_.store(0);
            running_ = static_cast<int>(threads_.size());
            ++generation_;
        }
        wake_.notify_all();
    }
    void stream_add(int count) {
        published_.fetch_add(count);
        const int sleeping = sleeping_.load();
        if (sleeping > 0) { // as many threads as there are new pieces, at once: waking each other one by one is slow
            std::lock_guard lock(mutex_);
            if (count >= sleeping) {
                more_.notify_all();
            } else {
                for (int i = 0; i < count; ++i) more_.notify_one();
            }
        }
    }
    // Takes one published piece on this thread, if one is there.
    bool stream_help() {
        int i = next_.load();
        while (i < published_.load()) {
            if (next_.compare_exchange_weak(i, i + 1)) {
                (*job_)(i);
                return true;
            }
        }
        return false;
    }
    void stream_end() {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        more_.notify_all();
        while (stream_help()) {
        }
        std::unique_lock lock(mutex_);
        done_.wait(lock, [this] { return running_ == 0; });
        job_ = nullptr;
        streaming_ = false;
    }

    // Takes one piece of the running job on this thread, if one is left.
    bool help() {
        const int i = next_.fetch_add(1);
        if (i >= count_) {
            return false;
        }
        (*job_)(i);
        return true;
    }

private:
    void take_stream() {
        for (;;) {
            if (stream_help()) {
                if (next_.load() < published_.load() && sleeping_.load() > 0) { // more than this thread can take now
                    std::lock_guard lock(mutex_);
                    more_.notify_one();
                }
                continue;
            }
            std::unique_lock lock(mutex_);
            sleeping_.fetch_add(1);
            more_.wait(lock, [&] { return next_.load() < published_.load() || closed_; });
            sleeping_.fetch_sub(1);
            if (closed_ && next_.load() >= published_.load()) {
                return;
            }
        }
    }
    void take() {
        for (int i = next_.fetch_add(1); i < count_; i = next_.fetch_add(1)) {
            (*job_)(i);
        }
    }
    void work() {
        if (Sampler* sampler = global_sampler()) sampler->add_this_thread("shading worker");
        std::uint64_t seen = 0;
        for (;;) {
            bool streaming = false;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return quit_ || generation_ != seen; });
                if (quit_) {
                    return;
                }
                seen = generation_;
                streaming = streaming_;
            }
            if (streaming) {
                take_stream();
            } else {
                take();
            }
            {
                std::lock_guard lock(mutex_);
                --running_;
            }
            done_.notify_one();
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    const std::function<void(int)>* job_{};
    int count_{};
    std::atomic<int> next_{};
    int running_{};
    std::uint64_t generation_{};
    bool quit_{};
    bool streaming_{};
    bool closed_{};
    std::atomic<int> published_{};
    std::atomic<int> sleeping_{};
    std::condition_variable more_;
};

Workers& workers() {
    static Workers pool;
    return pool;
}

struct Screen {
    float x, y, z, inv_w;
    Vec4 color;
    float uv[3][2];
    float uv0_w;
    Vec4 quaternion;
    float view[3];
};

std::int64_t fixed16(float c) { return static_cast<std::int64_t>(std::llround(c * 16.0f)); }

struct Edge {
    std::int64_t x, y, dx, dy;
    bool owns_ties;

    Edge(const Screen& from, const Screen& to) : x(fixed16(from.x)), y(fixed16(from.y)), dx(fixed16(to.x) - x), dy(fixed16(to.y) - y),
                                                 owns_ties(dy < 0 || (dy == 0 && dx > 0)) {}
    std::int64_t at(std::int64_t px, std::int64_t py) const { return dx * (py - y) - dy * (px - x); }
    bool covers(std::int64_t value) const { return value > 0 || (value == 0 && owns_ties); }
};

float clip_distance(const Vertex& v, int plane) {
    switch (plane) {
    case 0: return v.clip[3] - 1e-5f;
    case 1: return -v.clip[2];
    default: return v.clip[2] + v.clip[3];
    }
}

bool inside(const Vertex& v) { return clip_distance(v, 0) >= 0 && clip_distance(v, 1) >= 0 && clip_distance(v, 2) >= 0; }

// A vertex with z on an end of the range when it misses one only by rounding: the PICA's 24-bit floats land on them.
Vertex held_in_range(Vertex v) {
    const float over = v.clip[2] / v.clip[3];
    if (over > 0 && over < 1e-8f) v.clip[2] = 0;
    else if (over < -1 && over > -1.00001f) v.clip[2] = -v.clip[3];
    return v;
}

Vertex lerp(const Vertex& a, const Vertex& b, float t) {
    Vertex out;
    for (std::size_t i = 0; i < 4; ++i) {
        out.clip[i] = a.clip[i] + (b.clip[i] - a.clip[i]) * t;
        out.color[i] = a.color[i] + (b.color[i] - a.color[i]) * t;
    }
    for (std::size_t s = 0; s < 3; ++s) {
        for (std::size_t i = 0; i < 2; ++i) {
            out.uv[s][i] = a.uv[s][i] + (b.uv[s][i] - a.uv[s][i]) * t;
        }
    }
    out.uv0_w = a.uv0_w + (b.uv0_w - a.uv0_w) * t;
    for (std::size_t i = 0; i < 4; ++i) {
        out.quaternion[i] = a.quaternion[i] + (b.quaternion[i] - a.quaternion[i]) * t;
    }
    for (std::size_t i = 0; i < 3; ++i) {
        out.view[i] = a.view[i] + (b.view[i] - a.view[i]) * t;
    }
    return out;
}

} // namespace

struct Pica::DrawState {
    float vx, vy, vw, vh;
    std::uint8_t* color;
    std::uint32_t color_format;
    std::uint32_t buffer_width, buffer_height;
    int left, right, bottom, top;
    bool flip;
    std::array<bool, 4> write;
    std::uint8_t* depth;
    std::uint32_t depth_bytes;
    bool depth_test;
    std::uint32_t depth_function;
    bool depth_writes;
    bool stencil;
    bool stencil_test;
    std::uint32_t stencil_function, stencil_ops;
    std::uint8_t stencil_reference, stencil_compare, stencil_mask;
    bool stencil_writes;
    float depth_scale, depth_offset;
    bool w_buffer;
    std::array<Texture, 3> textures;
    std::array<bool, 3> texture_on;
    bool texture2_coord1;
    bool projected;
    const Pica::ProcTex* proctex;
    std::size_t proctex_set;
    std::array<Stage, 6> stages;
    bool update_color[4], update_alpha[4];
    Vec4 buffer_color;
    bool alpha_test;
    std::uint32_t alpha_function;
    std::uint32_t alpha_reference;
    bool blend;
    std::uint32_t blend_config;
    Vec4 blend_constant;
    std::uint32_t logic_op;
    std::uint32_t cull;
    bool lit;
    Pica::Lighting lighting;
    const Pica::LightTables* light_tables;
    Gas gas;
    bool fog;
    bool fog_flip;
    std::array<float, 3> fog_color;
    const Pica::FogTable* fog_table;
};

bool Pica::prepare(DrawState& s) {
    const auto signed10 = [](std::uint32_t v) { return static_cast<float>(static_cast<std::int32_t>((v & 0x3FF) << 22) >> 22); };
    s.vx = signed10(regs_[kViewportXy]);
    s.vy = signed10(regs_[kViewportXy] >> 16);
    s.vw = float24(regs_[kViewportWidth]) * 2;  // the registers hold half the extent
    s.vh = float24(regs_[kViewportHeight]) * 2;
    if (!(s.vw > 0) || !(s.vh > 0)) {
        return false;
    }
    const std::uint32_t dimensions = regs_[kDimensions];
    const int right = static_cast<int>(std::lround(s.vx + s.vw));
    const int top = static_cast<int>(std::lround(s.vy + s.vh));
    s.buffer_width = std::max<std::uint32_t>(dimensions & 0x7FF, static_cast<std::uint32_t>(std::max(right, 1)));
    s.buffer_height = std::max<std::uint32_t>((dimensions >> 12 & 0x3FF) + 1, static_cast<std::uint32_t>(std::max(top, 1)));
    s.flip = (dimensions >> 24 & 1) == 0;
    s.left = std::max(static_cast<int>(std::lround(s.vx)), 0);
    s.right = std::min(right, static_cast<int>(s.buffer_width));
    s.bottom = std::max(static_cast<int>(std::lround(s.vy)), 0);
    s.top = std::min(top, static_cast<int>(s.buffer_height));
    if (s.flip) {
        const int height = static_cast<int>(s.buffer_height);
        const int bottom = height - s.top;
        s.top = height - s.bottom;
        s.bottom = bottom;
    }

    const std::uint32_t pixels = s.buffer_width * s.buffer_height;
    s.color_format = regs_[kColorFormat] >> 16 & 7;
    const std::uint32_t color_mask = regs_[kDepthColorMask] >> 8;
    const bool color_on = regs_[kColorWrite] != 0;
    for (std::uint32_t i = 0; i < 4; ++i) {
        s.write[i] = color_on && (color_mask >> i & 1) != 0;
    }
    s.color = memory_.span(to_virtual_((regs_[kColorAddress] & 0x0FFFFFFF) << 3), static_cast<std::size_t>(pixels) * buffer_bytes(s.color_format));
    if (s.color == nullptr) {
        return false;
    }

    const std::uint32_t mask = regs_[kDepthColorMask];
    const bool writable = regs_[kDepthWrite] != 0;
    const std::uint32_t depth_format = regs_[kDepthFormat] & 3;
    s.depth_bytes = depth_format == 0 ? 2 : depth_format == 2 ? 3 : 4;
    s.depth_test = (mask & 1) != 0;
    s.depth_function = mask >> 4 & 7;
    s.depth_writes = writable && (mask >> 12 & 1) != 0;
    const std::uint32_t test = regs_[kStencilTest];
    s.stencil_ops = regs_[kStencilOp];
    s.stencil_test = depth_format == 3 && (test & 1) != 0;
    s.stencil = depth_format == 3 && (s.stencil_test || (writable && (test >> 8 & 0xFF) != 0 && (s.stencil_ops & 0x777) != 0));
    s.stencil_function = test >> 4 & 7;
    s.stencil_mask = static_cast<std::uint8_t>(test >> 8);
    s.stencil_reference = static_cast<std::uint8_t>(test >> 16);
    s.stencil_compare = static_cast<std::uint8_t>(test >> 24);
    s.stencil_writes = writable;
    s.depth = nullptr;
    if (s.depth_test || s.depth_writes || s.stencil || Gas::read(regs_).accumulates) {
        s.depth = memory_.span(to_virtual_((regs_[kDepthAddress] & 0x0FFFFFFF) << 3), static_cast<std::size_t>(pixels) * s.depth_bytes);
        if (s.depth == nullptr) {
            s.depth_test = s.depth_writes = s.stencil = false;
        }
    }
    s.depth_scale = float24(regs_[kDepthRange]);
    s.depth_offset = float24(regs_[kDepthNear]);
    s.w_buffer = (regs_[kDepthMapEnable] & 1) == 0;

    for (std::size_t unit = 0; unit < 3; ++unit) {
        s.texture_on[unit] = false;
        if (!(regs_[kTextureConfig] >> unit & 1)) {
            continue;
        }
        const std::uint32_t base = kTextureUnits[unit];
        Texture& t = s.textures[unit];
        t.height = regs_[base + 1] & 0x7FF;
        t.width = regs_[base + 1] >> 16 & 0x7FF;
        t.format = regs_[unit == 0 ? base + 13 : base + 5] & 0xF;
        const std::uint32_t address = (regs_[base + 4] & 0x0FFFFFFF) << 3;
        const std::uint32_t config = regs_[base + 2];
        t.linear = (config & 2) != 0;
        t.wrap_t = config >> 8 & 7;
        t.wrap_s = config >> 12 & 7;
        t.border = unpack(regs_[base]);
        if (t.width == 0 || t.height == 0 || address == 0 || t.format >= 14) {
            continue;
        }
        // As many sizes as the unit allows, down to a tile.
        const std::uint32_t lod = regs_[base + 3];
        const auto smallest = static_cast<std::uint32_t>(std::min(std::countr_zero(t.width), std::countr_zero(t.height)));
        t.levels = 1 + std::min({lod >> 16 & 0xF, smallest > 3 ? smallest - 3 : 0u, 11u});
        std::size_t bytes = 0;
        for (std::uint32_t level = 0; level < t.levels; ++level) {
            t.level_start[level] = bytes;
            bytes += static_cast<std::size_t>(t.width >> level) * (t.height >> level) * kTextureBits[t.format] / 8;
        }
        t.data = memory_.span(to_virtual_(address), bytes);
        if (t.data == nullptr && t.levels > 1) {
            t.levels = 1;
            t.data = memory_.span(to_virtual_(address), static_cast<std::size_t>(t.width) * t.height * kTextureBits[t.format] / 8);
        }
        t.lod_max = static_cast<float>(std::min(lod >> 16 & 0xF, t.levels - 1));
        t.lod_min = std::min(static_cast<float>(lod >> 24 & 0xF), t.lod_max);
        t.lod_bias = static_cast<float>(static_cast<std::int32_t>((lod & 0x1FFF) << 19) >> 19) / 256.0f;
        t.min_linear = (config & 4) != 0;
        t.between = (config >> 24 & 1) != 0;
        s.texture_on[unit] = t.data != nullptr;
    }
    s.texture2_coord1 = (regs_[kTextureConfig] >> 13 & 1) != 0;
    s.projected = (regs_[kTextureUnits[0] + 2] >> 28 & 7) == 3;
    s.proctex = nullptr;
    if (regs_[kTextureConfig] >> 10 & 1) {
        proctex_.config = regs_[0x0A8];
        proctex_.noise_u = regs_[0x0A9];
        proctex_.noise_v = regs_[0x0AA];
        proctex_.frequency = regs_[0x0AB];
        proctex_.lut = regs_[0x0AC];
        proctex_.offset = regs_[0x0AD];
        s.proctex = &proctex_;
        s.proctex_set = std::min<std::size_t>(regs_[kTextureConfig] >> 8 & 3, 2);
    }

    for (std::size_t i = 0; i < 6; ++i) {
        const std::uint32_t* r = &regs_[kTevStages[i]];
        Stage& t = s.stages[i];
        for (std::uint32_t k = 0; k < 3; ++k) {
            t.color_source[k] = r[0] >> (k * 4) & 15;
            t.alpha_source[k] = r[0] >> (16 + k * 4) & 15;
            t.color_operand[k] = r[1] >> (k * 4) & 15;
            t.alpha_operand[k] = r[1] >> (12 + k * 4) & 7;
        }
        t.color_op = r[2] & 15;
        t.alpha_op = r[2] >> 16 & 15;
        t.constant = unpack(r[3]);
        const auto scale = [](std::uint32_t raw) { return (raw & 3) == 1 ? 2.0f : (raw & 3) == 2 ? 4.0f : 1.0f; };
        t.color_scale = scale(r[4]);
        t.alpha_scale = scale(r[4] >> 16);
        t.passthrough = t.color_op == 0 && t.alpha_op == 0 && t.color_source[0] == 15 && t.alpha_source[0] == 15 &&
                        t.color_operand[0] == 0 && t.alpha_operand[0] == 0 && t.color_scale == 1 && t.alpha_scale == 1;
    }
    const std::uint32_t update = regs_[kTevUpdateBuffer];
    for (std::uint32_t i = 0; i < 4; ++i) {
        s.update_color[i] = (update & (0x100u << i)) != 0;
        s.update_alpha[i] = (update & (0x1000u << i)) != 0;
    }
    s.buffer_color = unpack(regs_[kTevBufferColor]);

    // The lights only matter to a draw whose combiners read them.
    bool reads_lighting = false;
    for (const Stage& t : s.stages) {
        for (std::uint32_t k = 0; k < 3 && !t.passthrough; ++k) {
            reads_lighting = reads_lighting || t.color_source[k] == 1 || t.color_source[k] == 2 || t.alpha_source[k] == 1 || t.alpha_source[k] == 2;
        }
    }
    s.lit = reads_lighting && s.lighting.read(regs_);
    s.light_tables = &light_tables_;
    s.gas = Gas::read(regs_);
    s.fog = (update & 7) == 5;
    s.fog_flip = (update >> 16 & 1) != 0;
    s.fog_color = {static_cast<float>(regs_[kFogColor] & 0xFF), static_cast<float>(regs_[kFogColor] >> 8 & 0xFF), static_cast<float>(regs_[kFogColor] >> 16 & 0xFF)};
    s.fog_table = &fog_table_;

    const std::uint32_t alpha = regs_[kAlphaTest];
    s.alpha_test = (alpha & 1) != 0;
    s.alpha_function = alpha >> 4 & 7;
    s.alpha_reference = alpha >> 8 & 0xFF;
    s.blend = (regs_[kColorOperation] & 0x100) != 0;
    s.blend_config = regs_[kBlendFunc];
    s.blend_constant = unpack(regs_[kBlendColor]);
    s.logic_op = regs_[kLogicOp] & 15;
    s.cull = regs_[kFaceCulling] & 3;
    return true;
}

namespace {

Vec4 combiners(const Pica::DrawState& s, const Vec4& primary, const std::array<Vec4, 4>& textures, const Vec4& diffuse, const Vec4& specular);

} // namespace

// Fills the rows of a triangle from `first_row` up to `end_row`, and returns the pixels written.
static std::uint64_t fill(const Screen& a0, const Screen& b0, const Screen& c0, const Pica::DrawState& s, int first_row, int end_row);

void Pica::parallel(int count, const std::function<void(int)>& work) {
    if (workers().any()) {
        workers().run(count, work);
    } else {
        for (int i = 0; i < count; ++i) {
            work(i);
        }
    }
}

void Pica::parallel_begin(int count, const std::function<void(int)>& work) {
    if (workers().any()) {
        workers().begin(count, work);
    } else {
        for (int i = 0; i < count; ++i) {
            work(i);
        }
    }
}

bool Pica::parallel_help() { return workers().any() && workers().help(); }

bool Pica::stream_begin(const std::function<void(int)>& piece) {
    if (!workers().any()) return false;
    workers().stream_begin(piece);
    return true;
}

void Pica::stream_add(int count) { workers().stream_add(count); }

bool Pica::stream_help() { return workers().stream_help(); }

void Pica::stream_end() { workers().stream_end(); }

void Pica::parallel_end() {
    if (workers().any()) {
        workers().end();
    }
}

std::uint32_t Pica::texture_bits(std::uint32_t format) { return kTextureBits[format]; }

std::uint32_t Pica::color_bytes(std::uint32_t format) { return buffer_bytes(format); }

std::uint32_t Pica::depth_bytes(std::uint32_t format) { return format == 0 ? 2 : format == 2 ? 3 : 4; }

void Pica::decode_texture(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* rgba) {
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const Texel t = read_texel(data, format, width, x, height - 1 - y);
            std::uint8_t* p = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
            p[0] = t.r;
            p[1] = t.g;
            p[2] = t.b;
            p[3] = t.a;
        }
    }
}

void Pica::decode_color(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* rgba) {
    const std::uint32_t bpp = color_bytes(format);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const Texel t = color_read(data + static_cast<std::size_t>(tiled(x, height - 1 - y, width)) * bpp, format);
            std::uint8_t* p = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
            p[0] = t.r;
            p[1] = t.g;
            p[2] = t.b;
            p[3] = t.a;
        }
    }
}

void Pica::encode_color(const std::uint8_t* rgba, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* data) {
    const std::uint32_t bpp = color_bytes(format);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t* p = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
            color_write(data + static_cast<std::size_t>(tiled(x, height - 1 - y, width)) * bpp, format, Texel{p[0], p[1], p[2], p[3]});
        }
    }
}

void Pica::decode_depth(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint32_t* words) {
    const std::uint32_t bytes = depth_bytes(format);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t* p = data + static_cast<std::size_t>(tiled(x, height - 1 - y, width)) * bytes;
            const std::uint32_t depth = bytes == 2 ? static_cast<std::uint32_t>(p[0] | p[1] << 8) << 8 : static_cast<std::uint32_t>(p[0] | p[1] << 8 | p[2] << 16);
            words[static_cast<std::size_t>(y) * width + x] = depth << 8 | (bytes == 4 ? p[3] : 0u);
        }
    }
}

void Pica::encode_depth(const std::uint32_t* words, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* data) {
    const std::uint32_t bytes = depth_bytes(format);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint8_t* p = data + static_cast<std::size_t>(tiled(x, height - 1 - y, width)) * bytes;
            const std::uint32_t word = words[static_cast<std::size_t>(y) * width + x];
            const std::uint32_t depth = bytes == 2 ? word >> 16 : word >> 8;
            p[0] = static_cast<std::uint8_t>(depth);
            p[1] = static_cast<std::uint8_t>(depth >> 8);
            if (bytes >= 3) {
                p[2] = static_cast<std::uint8_t>(depth >> 16);
            }
            if (bytes == 4) {
                p[3] = static_cast<std::uint8_t>(word);
            }
        }
    }
}

void Pica::draw_vertices(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& order, bool list) {
    DrawState state{};
    if (!prepare(state)) {
        ++counters_.skipped;
        return;
    }
    const std::uint32_t topology = list ? 0 : regs_[kPrimitiveConfig] >> 8 & 3;
    const auto count = order.size();

    std::vector<Screen> placed; // the draw's triangles, three at a time, filled once they are all known
    float work = 0;
    const auto to_screen = [&](const Vertex& v, Screen& out) {
        const float w = v.clip[3];
        if (std::fabs(w) < 1e-8f) {
            return false;
        }
        const float inv_w = 1.0f / w;
        const auto snap = [](float c) { return std::round(c * 16.0f) / 16.0f; };
        out.x = snap(state.vx + (v.clip[0] * inv_w * 0.5f + 0.5f) * state.vw);
        out.y = snap(state.vy + (v.clip[1] * inv_w * 0.5f + 0.5f) * state.vh);
        if (state.flip) {
            out.y = static_cast<float>(state.buffer_height) - out.y;
        }
        out.z = v.clip[2] * inv_w;
        out.inv_w = inv_w;
        for (std::size_t i = 0; i < 4; ++i) {
            out.color[i] = v.color[i] * inv_w;
        }
        for (std::size_t set = 0; set < 3; ++set) {
            out.uv[set][0] = v.uv[set][0] * inv_w;
            out.uv[set][1] = v.uv[set][1] * inv_w;
        }
        out.uv0_w = v.uv0_w * inv_w;
        for (std::size_t i = 0; i < 4; ++i) {
            out.quaternion[i] = v.quaternion[i] * inv_w;
        }
        for (std::size_t i = 0; i < 3; ++i) {
            out.view[i] = v.view[i] * inv_w;
        }
        return true;
    };
    const auto culled = [&](const Screen& p, const Screen& q, const Screen& r) {
        const bool counter_clockwise = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x) > 0;
        return state.cull != 0 && (counter_clockwise != state.flip) == (state.cull == 1);
    };
    const auto triangle = [&](const Vertex& a, const Vertex& b, const Vertex& c) {
        ++counters_.triangles;
        std::vector<Vertex> polygon = {held_in_range(a), held_in_range(b), held_in_range(c)};
        if (!inside(polygon[0]) || !inside(polygon[1]) || !inside(polygon[2])) {
            for (int plane = 0; plane < 3; ++plane) {
                std::vector<Vertex> clipped;
                for (std::size_t i = 0; i < polygon.size(); ++i) {
                    const Vertex& current = polygon[i];
                    const Vertex& next = polygon[(i + 1) % polygon.size()];
                    const float d0 = clip_distance(current, plane);
                    const float d1 = clip_distance(next, plane);
                    if (d0 >= 0) {
                        clipped.push_back(current);
                    }
                    if ((d0 >= 0) != (d1 >= 0)) {
                        clipped.push_back(lerp(current, next, d0 / (d0 - d1)));
                    }
                }
                polygon = std::move(clipped);
                if (polygon.size() < 3) {
                    return;
                }
            }
        }
        std::vector<Screen> screen(polygon.size());
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            if (!to_screen(polygon[i], screen[i])) {
                return;
            }
        }
        if (culled(screen[0], screen[1], screen[2])) {
            return;
        }
        // A quaternion and its negative are the same turn: all on the first one's side, or they interpolate the long way round.
        for (std::size_t i = 1; i < screen.size(); ++i) {
            float along = 0;
            for (std::size_t k = 0; k < 4; ++k) {
                along += screen[i].quaternion[k] * screen[0].quaternion[k];
            }
            if (along < 0) {
                for (float& c : screen[i].quaternion) {
                    c = -c;
                }
            }
        }
        for (std::size_t i = 1; i + 1 < screen.size(); ++i) {
            placed.push_back(screen[0]);
            placed.push_back(screen[i]);
            placed.push_back(screen[i + 1]);
            const float width = std::max({screen[0].x, screen[i].x, screen[i + 1].x}) - std::min({screen[0].x, screen[i].x, screen[i + 1].x});
            const float height = std::max({screen[0].y, screen[i].y, screen[i + 1].y}) - std::min({screen[0].y, screen[i].y, screen[i + 1].y});
            work += width * height;
        }
    };
    const auto at = [&](std::size_t i) -> const Vertex& { return vertices[order[i]]; };
    placed.clear();
    if (topology == 1) { // strip
        for (std::size_t i = 2; i < count; ++i) {
            if (i % 2 == 0) triangle(at(i - 2), at(i - 1), at(i));
            else triangle(at(i - 1), at(i - 2), at(i));
        }
    } else if (topology == 2) { // fan
        for (std::size_t i = 2; i < count; ++i) {
            triangle(at(0), at(i - 1), at(i));
        }
    } else {
        for (std::size_t i = 0; i + 2 < count; i += 3) {
            triangle(at(i), at(i + 1), at(i + 2));
        }
    }

    const auto fill_rows = [&](int first_row, int end_row) {
        std::uint64_t written = 0;
        for (std::size_t i = 0; i + 2 < placed.size(); i += 3) {
            written += fill(placed[i], placed[i + 1], placed[i + 2], state, first_row, end_row);
        }
        return written;
    };
    constexpr float kWorthSharing = 8192; // pixels a draw reaches before threads pay for themselves
    if (work < kWorthSharing || !workers().any()) {
        counters_.pixels += fill_rows(state.bottom, state.top);
        return;
    }
    constexpr int kBandRows = 8; // a row of tiles
    const int first_band = state.bottom / kBandRows;
    const int bands = (state.top + kBandRows - 1) / kBandRows - first_band;
    std::atomic<std::uint64_t> written{0};
    workers().run(bands, [&](int band) {
        const int row = (first_band + band) * kBandRows;
        written += fill_rows(std::max(row, state.bottom), std::min(row + kBandRows, state.top));
    });
    counters_.pixels += written;
}

namespace {

Vec4 combiners(const Pica::DrawState& s, const Vec4& primary, const std::array<Vec4, 4>& textures, const Vec4& diffuse, const Vec4& specular) {
    Vec4 previous = primary;
    Vec4 buffer{0, 0, 0, 0}; // lags a stage behind: the first stage reads zero, the second the configured color
    Vec4 next_buffer = s.buffer_color;
    for (std::size_t index = 0; index < 6; ++index) {
        const Stage& t = s.stages[index];
        if (!t.passthrough) {
            const auto pick = [&](std::uint32_t source) -> const Vec4& {
                constexpr static Vec4 black{0, 0, 0, 1};
                switch (source) {
                case 0x0: return primary;
                case 0x1: return s.lit ? diffuse : primary; // without fragment lighting, its diffuse is the primary color
                case 0x2: return s.lit ? specular : black;
                case 0x3: return textures[0];
                case 0x4: return textures[1];
                case 0x5: return textures[2];
                case 0x6: return textures[3];
                case 0xD: return buffer;
                case 0xE: return t.constant;
                default: return previous;
                }
            };
            std::array<float, 3> rgb[3];
            float alpha[3];
            for (std::size_t k = 0; k < 3; ++k) {
                rgb[k] = color_operand(pick(t.color_source[k]), t.color_operand[k]);
                alpha[k] = alpha_operand(pick(t.alpha_source[k]), t.alpha_operand[k]);
            }
            Vec4 out{};
            if (t.color_op == 6 || t.color_op == 7) { // dot products, of signed values packed into 0..1
                float d = 0;
                for (std::size_t i = 0; i < 3; ++i) {
                    d += (rgb[0][i] * 2 - 1) * (rgb[1][i] * 2 - 1);
                }
                d = std::clamp(d, 0.0f, 1.0f);
                out = {d, d, d, 0};
            } else {
                for (std::size_t i = 0; i < 3; ++i) {
                    out[i] = combine(t.color_op, rgb[0][i], rgb[1][i], rgb[2][i]);
                }
            }
            out[3] = t.color_op == 7 ? out[0] : combine(t.alpha_op, alpha[0], alpha[1], alpha[2]);
            for (std::size_t i = 0; i < 3; ++i) {
                previous[i] = std::clamp(out[i] * t.color_scale, 0.0f, 1.0f);
            }
            previous[3] = std::clamp(out[3] * t.alpha_scale, 0.0f, 1.0f);
        }
        buffer = next_buffer;
        if (index < 4) {
            if (s.update_color[index]) {
                next_buffer[0] = previous[0];
                next_buffer[1] = previous[1];
                next_buffer[2] = previous[2];
            }
            if (s.update_alpha[index]) {
                next_buffer[3] = previous[3];
            }
        }
    }
    return previous;
}

} // namespace

static std::uint64_t fill(const Screen& a0, const Screen& b0, const Screen& c0, const Pica::DrawState& s, int first_row, int end_row) {
    const Screen& a = a0;
    std::uint64_t written = 0;
    const int min_x = std::max(static_cast<int>(std::floor(std::min({a0.x, b0.x, c0.x}))), s.left);
    const int max_x = std::min(static_cast<int>(std::ceil(std::max({a0.x, b0.x, c0.x}))), s.right);
    const int min_y = std::max(static_cast<int>(std::floor(std::min({a0.y, b0.y, c0.y}))), first_row);
    const int max_y = std::min(static_cast<int>(std::ceil(std::max({a0.y, b0.y, c0.y}))), end_row);
    if (min_x >= max_x || min_y >= max_y) {
        return 0;
    }
    // Every triangle wound the same way, so that inside is the positive side of all three edges.
    std::int64_t area = Edge(a0, b0).at(fixed16(c0.x), fixed16(c0.y));
    const Screen& b = area < 0 ? c0 : b0;
    const Screen& c = area < 0 ? b0 : c0;
    area = area < 0 ? -area : area;
    if (area == 0) {
        return 0;
    }
    const float inverse_area = 1.0f / static_cast<float>(area);
    const Edge edges[3] = {Edge(b, c), Edge(c, a), Edge(a, b)};
    const std::uint32_t bpp = buffer_bytes(s.color_format);
    const bool partial = !(s.write[0] && s.write[1] && s.write[2] && s.write[3]);
    const std::uint32_t equations = s.blend_config;
    // How the weights move from a pixel to the next one across and up, for choosing a texture's size.
    const float across[3] = {static_cast<float>(-edges[0].dy * 16) * inverse_area, static_cast<float>(-edges[1].dy * 16) * inverse_area,
                             static_cast<float>(-edges[2].dy * 16) * inverse_area};
    const float up[3] = {static_cast<float>(edges[0].dx * 16) * inverse_area, static_cast<float>(edges[1].dx * 16) * inverse_area,
                         static_cast<float>(edges[2].dx * 16) * inverse_area};

    for (int y = min_y; y < max_y; ++y) {
        for (int x = min_x; x < max_x; ++x) {
            const std::int64_t px = static_cast<std::int64_t>(x) * 16 + 8;
            const std::int64_t py = static_cast<std::int64_t>(y) * 16 + 8;
            const std::int64_t e0 = edges[0].at(px, py);
            const std::int64_t e1 = edges[1].at(px, py);
            const std::int64_t e2 = edges[2].at(px, py);
            if (!edges[0].covers(e0) || !edges[1].covers(e1) || !edges[2].covers(e2)) {
                continue;
            }
            const float w0 = static_cast<float>(e0) * inverse_area;
            const float w1 = static_cast<float>(e1) * inverse_area;
            const float w2 = static_cast<float>(e2) * inverse_area;
            const float inv_w = w0 * a.inv_w + w1 * b.inv_w + w2 * c.inv_w;
            if (std::fabs(inv_w) < 1e-8f) {
                continue;
            }
            const float w = 1.0f / inv_w;
            float depth = (w0 * a.z + w1 * b.z + w2 * c.z) * s.depth_scale + s.depth_offset;
            if (s.w_buffer) {
                depth *= w;
            }
            depth = std::clamp(depth, 0.0f, 1.0f);

            const std::uint32_t row = s.buffer_height - 1 - static_cast<std::uint32_t>(y);
            const std::uint32_t index = tiled(static_cast<std::uint32_t>(x), row, s.buffer_width);

            std::uint32_t stored_depth = 0;
            std::uint8_t stored_stencil = 0;
            std::uint8_t* dp = nullptr;
            const std::uint32_t depth_max = s.depth_bytes == 2 ? 0xFFFF : 0xFFFFFF;
            const auto depth_value = static_cast<std::uint32_t>(depth * static_cast<float>(depth_max));
            if (s.depth != nullptr) {
                dp = s.depth + static_cast<std::size_t>(index) * s.depth_bytes;
                stored_depth = dp[0] | dp[1] << 8 | (s.depth_bytes >= 3 ? dp[2] << 16 : 0);
                stored_stencil = s.depth_bytes == 4 ? dp[3] : 0;
                if (!s.stencil && s.depth_test && !compare(s.depth_function, depth_value, stored_depth)) {
                    continue;
                }
            }

            const auto interpolate = [&](float va, float vb, float vc) { return (w0 * va + w1 * vb + w2 * vc) * w; };
            Vec4 primary;
            for (std::size_t i = 0; i < 4; ++i) {
                primary[i] = std::clamp(interpolate(a.color[i], b.color[i], c.color[i]), 0.0f, 1.0f);
            }
            std::array<Vec4, 4> samples{};
            for (std::size_t unit = 0; unit < 3; ++unit) {
                samples[unit] = {0, 0, 0, 1};
                if (!s.texture_on[unit]) {
                    continue;
                }
                const std::size_t set = unit == 2 && s.texture2_coord1 ? 1 : unit;
                float u = interpolate(a.uv[set][0], b.uv[set][0], c.uv[set][0]);
                float v = interpolate(a.uv[set][1], b.uv[set][1], c.uv[set][1]);
                const bool projected = unit == 0 && s.projected;
                if (projected) {
                    const float q = interpolate(a.uv0_w, b.uv0_w, c.uv0_w);
                    u /= q;
                    v /= q;
                }
                const Texture& texture = s.textures[unit];
                if (texture.levels == 1) {
                    samples[unit] = texture.sample(u, v);
                    continue;
                }
                // A coordinate is a numerator over 1/w, or over set 0's w over w when projected, both going linearly across
                // the screen: it changes by the numerator's change less the coordinate times the denominator's, over the
                // denominator.
                const float over[3] = {projected ? a.uv0_w : a.inv_w, projected ? b.uv0_w : b.inv_w, projected ? c.uv0_w : c.inv_w};
                const float denominator = w0 * over[0] + w1 * over[1] + w2 * over[2];
                const auto rate = [&](const float (&step)[3]) {
                    const float change = step[0] * over[0] + step[1] * over[1] + step[2] * over[2];
                    const float du = (step[0] * a.uv[set][0] + step[1] * b.uv[set][0] + step[2] * c.uv[set][0] - u * change) / denominator * static_cast<float>(texture.width);
                    const float dv = (step[0] * a.uv[set][1] + step[1] * b.uv[set][1] + step[2] * c.uv[set][1] - v * change) / denominator * static_cast<float>(texture.height);
                    return du * du + dv * dv;
                };
                samples[unit] = texture.sample_at(u, v, 0.5f * std::log2(std::max(rate(across), rate(up))));
            }
            samples[3] = {0, 0, 0, 1};
            if (s.proctex != nullptr) {
                const std::size_t set = s.proctex_set;
                samples[3] = s.proctex->sample(interpolate(a.uv[set][0], b.uv[set][0], c.uv[set][0]),
                                               interpolate(a.uv[set][1], b.uv[set][1], c.uv[set][1]));
            }
            Vec4 diffuse{};
            Vec4 specular{};
            if (s.lit) {
                const Vec4 quaternion = {interpolate(a.quaternion[0], b.quaternion[0], c.quaternion[0]), interpolate(a.quaternion[1], b.quaternion[1], c.quaternion[1]),
                                         interpolate(a.quaternion[2], b.quaternion[2], c.quaternion[2]), interpolate(a.quaternion[3], b.quaternion[3], c.quaternion[3])};
                const std::array<float, 3> view = {interpolate(a.view[0], b.view[0], c.view[0]), interpolate(a.view[1], b.view[1], c.view[1]),
                                                   interpolate(a.view[2], b.view[2], c.view[2])};
                s.lighting.shade(*s.light_tables, quaternion, view, samples, diffuse, specular);
            }
            const Vec4 combined = combiners(s, primary, samples, diffuse, specular);
            Texel out{static_cast<std::uint8_t>(combined[0] * 255), static_cast<std::uint8_t>(combined[1] * 255),
                      static_cast<std::uint8_t>(combined[2] * 255), static_cast<std::uint8_t>(combined[3] * 255)};
            if (s.alpha_test && !compare(s.alpha_function, out.a, s.alpha_reference)) {
                continue;
            }
            if (s.gas.skipped) {
                continue;
            }
            if (s.gas.accumulates) {
                if (s.color_format != 0) {
                    continue;
                }
                const float density = static_cast<float>(out.r) / 255.0f;
                const float behind = (static_cast<float>(stored_depth) - static_cast<float>(depth_value)) / static_cast<float>(depth_max);
                const bool counts = s.gas.function == 1 || (s.gas.function == 2 && behind < 0) || (s.gas.function == 3 && behind > 0);
                std::uint8_t* at = s.color + static_cast<std::size_t>(index) * bpp;
                const Texel sum = color_read(at, s.color_format);
                const float distance = counts ? std::min(std::fabs(behind) * s.gas.slope, 1.0f) * density : 0.0f;
                const std::uint32_t total = std::min<std::uint32_t>((sum.g << 16 | sum.b << 8 | sum.a) + static_cast<std::uint32_t>(distance * 16777215.0f), 0xFFFFFF);
                color_write(at, s.color_format, {static_cast<std::uint8_t>(std::min(sum.r + out.r, 255)), static_cast<std::uint8_t>(total >> 16),
                                                 static_cast<std::uint8_t>(total >> 8), static_cast<std::uint8_t>(total)});
                ++written;
                continue;
            }
            if (s.gas.masks) {
                const Vec4& sum = samples[0];
                const float density = s.gas.by_distance ? (sum[1] * 65536.0f + sum[2] * 256.0f + sum[3]) * (255.0f / 16777215.0f) : sum[0];
                const float place = density * s.gas.scale * 128;
                const float entry = std::clamp(std::floor(place), 0.0f, 127.0f);
                const auto& e = s.fog_table->entries[static_cast<std::size_t>(entry)];
                out.a = static_cast<std::uint8_t>(std::clamp(e[0] + e[1] * std::min(place - entry, 1.0f), 0.0f, 1.0f) * 255);
            }
            if (s.fog) {
                const float place = (s.fog_flip ? 1 - depth : depth) * 128;
                const float entry = std::clamp(std::floor(place), 0.0f, 127.0f);
                const auto& e = s.fog_table->entries[static_cast<std::size_t>(entry)];
                const float factor = std::clamp(e[0] + e[1] * (place - entry), 0.0f, 1.0f);
                const auto mix = [&](std::uint8_t channel, float fog) {
                    return static_cast<std::uint8_t>(factor * static_cast<float>(channel) + (1 - factor) * fog);
                };
                out = {mix(out.r, s.fog_color[0]), mix(out.g, s.fog_color[1]), mix(out.b, s.fog_color[2]), out.a};
            }

            if (s.depth != nullptr) {
                const auto stencil_update = [&](std::uint32_t op) {
                    if (s.stencil_writes) {
                        const std::uint8_t value = stencil_apply(op, stored_stencil, s.stencil_reference);
                        dp[3] = static_cast<std::uint8_t>((stored_stencil & ~s.stencil_mask) | (value & s.stencil_mask));
                    }
                };
                if (s.stencil && s.stencil_test &&
                    !compare(s.stencil_function, s.stencil_reference & s.stencil_compare, stored_stencil & s.stencil_compare)) {
                    stencil_update(s.stencil_ops);
                    continue;
                }
                const bool passes = !s.depth_test || compare(s.depth_function, depth_value, stored_depth);
                if (s.stencil) {
                    stencil_update(passes ? s.stencil_ops >> 8 : s.stencil_ops >> 4);
                }
                if (!passes) {
                    continue;
                }
                if (s.depth_writes) {
                    dp[0] = static_cast<std::uint8_t>(depth_value);
                    dp[1] = static_cast<std::uint8_t>(depth_value >> 8);
                    if (s.depth_bytes >= 3) {
                        dp[2] = static_cast<std::uint8_t>(depth_value >> 16);
                    }
                }
            }

            std::uint8_t* cp = s.color + static_cast<std::size_t>(index) * bpp;
            if (s.blend || s.logic_op != 3 || partial) {
                const Texel existing = color_read(cp, s.color_format);
                if (s.blend) {
                    const Vec4 src{out.r / 255.0f, out.g / 255.0f, out.b / 255.0f, out.a / 255.0f};
                    const Vec4 dst{existing.r / 255.0f, existing.g / 255.0f, existing.b / 255.0f, existing.a / 255.0f};
                    Vec4 mixed;
                    for (std::size_t i = 0; i < 3; ++i) {
                        mixed[i] = blend_equation(equations, src[i], blend_factor(equations >> 16, i, src, dst, s.blend_constant), dst[i],
                                                  blend_factor(equations >> 20, i, src, dst, s.blend_constant));
                    }
                    mixed[3] = blend_equation(equations >> 8, src[3], blend_factor(equations >> 24, 3, src, dst, s.blend_constant), dst[3],
                                              blend_factor(equations >> 28, 3, src, dst, s.blend_constant));
                    out = {static_cast<std::uint8_t>(mixed[0] * 255), static_cast<std::uint8_t>(mixed[1] * 255),
                           static_cast<std::uint8_t>(mixed[2] * 255), static_cast<std::uint8_t>(mixed[3] * 255)};
                } else if (s.logic_op != 3) {
                    const auto logic = [&](std::uint8_t src, std::uint8_t dst) -> std::uint8_t {
                        switch (s.logic_op) {
                        case 0: return 0;
                        case 1: return src & dst;
                        case 2: return src & static_cast<std::uint8_t>(~dst);
                        case 4: return 255;
                        case 5: return static_cast<std::uint8_t>(~src);
                        case 6: return dst;
                        case 7: return static_cast<std::uint8_t>(~dst);
                        case 8: return static_cast<std::uint8_t>(~(src & dst));
                        case 9: return src | dst;
                        case 10: return static_cast<std::uint8_t>(~(src | dst));
                        case 11: return src ^ dst;
                        case 12: return static_cast<std::uint8_t>(~(src ^ dst));
                        case 13: return static_cast<std::uint8_t>(~src) & dst;
                        case 14: return src | static_cast<std::uint8_t>(~dst);
                        default: return static_cast<std::uint8_t>(~src) | dst;
                        }
                    };
                    out = {logic(out.r, existing.r), logic(out.g, existing.g), logic(out.b, existing.b), logic(out.a, existing.a)};
                }
                if (!s.write[0]) out.r = existing.r;
                if (!s.write[1]) out.g = existing.g;
                if (!s.write[2]) out.b = existing.b;
                if (!s.write[3]) out.a = existing.a;
            }
            color_write(cp, s.color_format, out);
            ++written;
        }
    }
    return written;
}

} // namespace mhf::ctr
