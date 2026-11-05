// What the audio firmware does each audio frame (docs/15-mh4u-plan.md, M3): 24 voices play the buffers the title queues
// through the configurations it leaves in shared DSP memory, into three mixes of four channels, and the mixes come out as
// 160 stereo samples at 32728 Hz. Two regions of that memory take turns: the title writes one while this reads the
// other, and the frame counter it keeps in each says which is which. Worked out by Citra, followed here as Zakuro does.

#include "process.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace mhf::ctr {

namespace {

constexpr std::size_t kVoices = 24;
constexpr std::size_t kFrame = 160;
constexpr std::uint32_t kRegionStride = 0x20000;
constexpr std::uint32_t kConfigSize = 192;
constexpr std::uint32_t kStatusSize = 12;
constexpr std::uint32_t kCoefficientsSize = 32;
constexpr std::uint32_t kAuxMixSize = 4 * kFrame * 4;
constexpr std::size_t kMaxOutput = 32728; // a second of samples nobody took
constexpr std::int32_t kLimit = 24000;   // about 3 dB under the top
constexpr float kLimitRelease = 0.025f;  // a frame's worth of the gain coming back

// Where the firmware keeps its structures, as addresses of 16-bit words.
constexpr std::uint16_t kFrameCounter = 0xBFFF;
constexpr std::uint16_t kSourceConfigurations = 0x9E92;
constexpr std::uint16_t kSourceStatuses = 0x8680;
constexpr std::uint16_t kAdpcmCoefficients = 0xA792;
constexpr std::uint16_t kDspConfiguration = 0x9430;
constexpr std::uint16_t kFinalSamples = 0x8540;
constexpr std::uint16_t kIntermediateSamples = 0x9492;

std::uint32_t dsp_address(std::uint16_t address) { return layout::kDspRam + (static_cast<std::uint32_t>(address) << 1) + 0x40000; }

// A voice's configuration: what changed, then the values.
constexpr std::uint32_t kDirtyFormat = 1u << 0;
constexpr std::uint32_t kDirtyStereo = 1u << 1;
constexpr std::uint32_t kDirtyCoefficients = 1u << 2;
constexpr std::uint32_t kDirtyPartialBuffer = 1u << 3;
constexpr std::uint32_t kDirtyPartialReset = 1u << 4;
constexpr std::uint32_t kDirtyEnable = 1u << 16;
constexpr std::uint32_t kDirtyInterpolation = 1u << 17;
constexpr std::uint32_t kDirtyRate = 1u << 18;
constexpr std::uint32_t kDirtyQueue = 1u << 19;
constexpr std::uint32_t kDirtyPlayPosition = 1u << 21;
constexpr std::uint32_t kDirtyFilters = 1u << 22;
constexpr std::uint32_t kDirtySimpleFilter = 1u << 23;
constexpr std::uint32_t kDirtyBiquadFilter = 1u << 24;
constexpr std::uint32_t kDirtyGain = 1u << 25; // and the next two
constexpr std::uint32_t kDirtySync = 1u << 28;
constexpr std::uint32_t kDirtyReset = 1u << 29;
constexpr std::uint32_t kDirtyEmbedded = 1u << 30;

constexpr std::uint32_t kConfigGain = 0x04;
constexpr std::uint32_t kConfigRate = 0x34;
constexpr std::uint32_t kConfigInterpolation = 0x38;
constexpr std::uint32_t kConfigFilters = 0x3A;
constexpr std::uint32_t kConfigSimpleFilter = 0x3C;
constexpr std::uint32_t kConfigBiquadFilter = 0x40;
constexpr std::uint32_t kConfigBuffersDirty = 0x4A;
constexpr std::uint32_t kConfigBuffers = 0x4C;
constexpr std::uint32_t kConfigBufferSize = 20;
constexpr std::uint32_t kConfigEnable = 0xA0;
constexpr std::uint32_t kConfigSync = 0xA2;
constexpr std::uint32_t kConfigPlayPosition = 0xA4;
constexpr std::uint32_t kConfigAddress = 0xAC;
constexpr std::uint32_t kConfigLength = 0xB0;
constexpr std::uint32_t kConfigFlags1 = 0xB4;
constexpr std::uint32_t kConfigAdpcm = 0xB8;
constexpr std::uint32_t kConfigFlags2 = 0xBC;
constexpr std::uint32_t kConfigBufferId = 0xBE;

// The mixer's configuration.
constexpr std::uint32_t kMixerDirtyAux = 1u << 8; // and the next
constexpr std::uint32_t kMixerDirtyVolume = 1u << 16;
constexpr std::uint32_t kMixerDirtyAuxVolume = 1u << 24; // and the next
constexpr std::uint32_t kMixerDirtyOutput = 1u << 26;
constexpr std::uint32_t kMixerVolume = 0x04;
constexpr std::uint32_t kMixerAuxVolume = 0x08;
constexpr std::uint32_t kMixerOutput = 0x16;
constexpr std::uint32_t kMixerAux = 0x28;

enum class Format : std::uint8_t { Pcm8, Pcm16, Adpcm };

using Stereo = std::array<std::int16_t, 2>;
using Quad = std::array<std::array<std::int32_t, kFrame>, 4>;

struct Buffer {
    std::uint32_t address{}, length{};
    Format format{Format::Pcm16};
    bool stereo{}, looping{};
    std::uint16_t id{};
    bool has_history{};
    std::array<std::int16_t, 2> history{};
    bool from_queue{};
    std::uint32_t play_position{};
    bool has_played{};
};

struct Voice {
    bool enabled{};
    std::uint16_t sync_count{};
    double rate{1};
    Format format{Format::Pcm16};
    bool stereo{};
    bool interpolate{true};
    bool simple_on{}, biquad_on{};
    std::int32_t simple_b0{1 << 15}, simple_a1{};
    std::array<std::int32_t, 2> simple_y{};
    std::array<std::int32_t, 3> biquad_b{1 << 14, 0, 0};
    std::array<std::int32_t, 2> biquad_a{};
    std::array<std::array<std::int32_t, 2>, 2> biquad_x{}, biquad_y{};
    std::array<std::array<float, 4>, 3> gain{};
    std::array<std::array<float, 4>, 3> gain_from{};
    std::array<bool, 3> ramp{};
    std::array<std::int16_t, 16> coefficients{};
    std::array<std::int16_t, 2> history{};
    std::vector<Buffer> queue;
    bool has_playing{};
    Buffer playing;
    std::vector<std::int16_t> decoded;
    std::uint32_t remaining{}, length{};
    double fraction{};
    std::uint16_t current_id{}, last_id{};
    bool buffer_update{};
    std::uint32_t position{};
    std::array<Stereo, kFrame> frame{};
    bool ran_out_at_frame_end{};
};

void decode_adpcm(const std::uint8_t* data, std::size_t bytes, std::size_t count, const std::array<std::int16_t, 16>& coefficients,
                  std::array<std::int16_t, 2>& history, std::vector<std::int16_t>& samples) {
    samples.clear();
    samples.reserve(count);
    std::int32_t yn1 = history[0];
    std::int32_t yn2 = history[1];
    for (std::size_t at = 0; at < bytes && samples.size() < count; at += 8) {
        const std::uint8_t header = data[at];
        const std::int32_t scale = 1 << (header & 0xF);
        const std::size_t predictor = header >> 4 & 7;
        const std::int32_t c1 = coefficients[predictor * 2];
        const std::int32_t c2 = coefficients[predictor * 2 + 1];
        for (std::size_t i = 1; i < 8 && at + i < bytes; ++i) {
            for (const std::uint32_t nibble : {static_cast<std::uint32_t>(data[at + i] >> 4), static_cast<std::uint32_t>(data[at + i] & 0xF)}) {
                if (samples.size() == count) {
                    break;
                }
                const std::int32_t xn = (static_cast<std::int32_t>(nibble << 28) >> 28) * scale;
                const std::int64_t sum = static_cast<std::int64_t>(xn) * 2048 + 0x400 + static_cast<std::int64_t>(c1) * yn1 + static_cast<std::int64_t>(c2) * yn2;
                const auto value = static_cast<std::int32_t>(std::clamp<std::int64_t>(sum >> 11, -32768, 32767));
                yn2 = yn1;
                yn1 = value;
                samples.push_back(static_cast<std::int16_t>(value));
            }
        }
    }
    history = {static_cast<std::int16_t>(yn1), static_cast<std::int16_t>(yn2)};
}

Stereo lerp(Stereo a, Stereo b, double fraction) {
    const auto between = [&](std::int16_t x, std::int16_t y) { return static_cast<std::int16_t>(x + (y - x) * fraction); };
    return {between(a[0], b[0]), between(a[1], b[1])};
}

template <typename Read>
std::size_t play_from(Voice& v, std::size_t output, std::uint32_t last, Read read) {
    for (;;) {
        const std::uint32_t at = v.length - v.remaining;
        const Stereo x0 = read(std::min(at, last));
        v.frame[output] = !v.interpolate || v.fraction == 0 ? x0 : lerp(x0, read(std::min(at + 1, last)), v.fraction);
        ++output;
        // Each sample out takes `rate` samples in.
        const double input = v.fraction + v.rate;
        const auto consumed = static_cast<std::uint32_t>(std::min(input, static_cast<double>(v.remaining)));
        v.fraction = std::max(input - consumed, 0.0);
        v.remaining -= consumed;
        if (output == kFrame || v.remaining == 0) {
            return output;
        }
    }
}

void filter(Voice& v, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t channel = 0; channel < 2; ++channel) {
            std::int32_t value = v.frame[i][channel];
            if (v.simple_on) {
                // In 64 bits: a loud sound through a filter that rings passes what 32 hold, and comes back with the sign turned.
                const std::int64_t sum = static_cast<std::int64_t>(v.simple_b0) * value + static_cast<std::int64_t>(v.simple_a1) * v.simple_y[channel];
                value = static_cast<std::int32_t>(std::clamp<std::int64_t>(sum >> 15, -32768, 32767));
                v.simple_y[channel] = value;
            }
            if (v.biquad_on) {
                const std::int32_t x0 = value;
                const std::int64_t sum = static_cast<std::int64_t>(v.biquad_b[0]) * x0 + static_cast<std::int64_t>(v.biquad_b[1]) * v.biquad_x[0][channel] +
                                         static_cast<std::int64_t>(v.biquad_b[2]) * v.biquad_x[1][channel] + static_cast<std::int64_t>(v.biquad_a[0]) * v.biquad_y[0][channel] +
                                         static_cast<std::int64_t>(v.biquad_a[1]) * v.biquad_y[1][channel];
                value = static_cast<std::int32_t>(std::clamp<std::int64_t>(sum >> 14, -32768, 32767));
                v.biquad_x[1][channel] = v.biquad_x[0][channel];
                v.biquad_x[0][channel] = x0;
                v.biquad_y[1][channel] = v.biquad_y[0][channel];
                v.biquad_y[0][channel] = value;
            }
            v.frame[i][channel] = static_cast<std::int16_t>(value);
        }
    }
}

void mix_voice(Voice& v, std::array<Quad, 3>& mixes) {
    const std::array<bool, 3> ramps = v.ramp;
    v.ramp = {};
    if (!v.enabled) {
        return;
    }
    for (std::size_t mix = 0; mix < 3; ++mix) {
        for (std::size_t channel = 0; channel < 4; ++channel) {
            const float to = v.gain[mix][channel];
            const float from = ramps[mix] ? v.gain_from[mix][channel] : to;
            if (from == 0 && to == 0) {
                continue;
            }
            auto& out = mixes[mix][channel];
            for (std::size_t i = 0; i < kFrame; ++i) {
                const float gain = from + (to - from) * (static_cast<float>(i) / static_cast<float>(kFrame - 1));
                out[i] += static_cast<std::int32_t>(gain * static_cast<float>(v.frame[i][channel & 1]));
            }
        }
    }
}

} // namespace

struct Process::DspMix {
    std::array<Voice, kVoices> voices;
    std::array<float, 3> volume{};
    std::array<bool, 2> aux{};
    bool stereo{true};
    std::array<Quad, 3> kept{};
    float limit{1}; // the limiter's gain
    std::vector<std::int16_t> output;
};

void Process::dsp_play() {
    if (dsp_mix_ == nullptr) {
        dsp_mix_ = std::make_shared<DspMix>();
    }
    DspMix& d = *dsp_mix_;
    const auto read32 = [this](std::uint32_t at) { return memory_.read32(at); };
    const auto read16 = [this](std::uint32_t at) { return memory_.read16(at); };
    const auto read_float = [this](std::uint32_t at) {
        const float value = std::bit_cast<float>(memory_.read32(at));
        return std::isfinite(value) ? value : 0.0f;
    };
    const auto read_dsp32 = [this](std::uint32_t at) { return static_cast<std::uint32_t>(memory_.read16(at)) << 16 | memory_.read16(at + 2); };
    const auto samples = [this](std::uint32_t physical, std::size_t size) -> const std::uint8_t* { return memory_.span(to_virtual(physical), size); };

    // The region the title finished with: the one with the later frame count, as it wraps past 0xFFFF.
    const std::uint32_t first = read16(dsp_address(kFrameCounter));
    const std::uint32_t second = read16(dsp_address(kFrameCounter) + kRegionStride);
    std::uint32_t read = first > second ? 0 : 1;
    if (first == 0xFFFF && second != 0xFFFE) {
        read = 1;
    } else if (second == 0xFFFF && first != 0xFFFE) {
        read = 0;
    }
    const std::uint32_t write = 1 - read;

    const auto dequeue = [&](Voice& v) {
        if (v.queue.empty()) {
            return false;
        }
        const auto next = std::min_element(v.queue.begin(), v.queue.end(), [](const Buffer& a, const Buffer& b) { return a.id < b.id; });
        const Buffer buffer = *next;
        if (buffer.looping) {
            next->has_played = true;
        } else {
            v.queue.erase(next);
        }
        const std::uint32_t start = buffer.has_played ? 0 : std::min(buffer.play_position, buffer.length);
        v.length = buffer.length;
        v.remaining = buffer.length - start;
        v.position = start;
        v.fraction = 0;
        v.current_id = buffer.id;
        v.last_id = 0;
        v.buffer_update = buffer.from_queue && !buffer.has_played;
        if (buffer.has_history) {
            v.history = buffer.history;
        }
        v.decoded.clear();
        if (buffer.format == Format::Adpcm) {
            const std::size_t bytes = (static_cast<std::size_t>(buffer.length) + 13) / 14 * 8;
            if (const std::uint8_t* data = samples(buffer.address & ~3u, bytes)) {
                decode_adpcm(data, bytes, buffer.length, v.coefficients, v.history, v.decoded);
            }
        }
        v.playing = buffer;
        v.has_playing = true;
        return true;
    };

    const auto play_buffer = [&](Voice& v, std::size_t output) {
        if (!v.has_playing) {
            return play_from(v, output, 0, [](std::uint32_t) { return Stereo{0, 0}; });
        }
        const Buffer& buffer = v.playing;
        const std::uint32_t last = buffer.length != 0 ? buffer.length - 1 : 0;
        if (buffer.format == Format::Adpcm) {
            return play_from(v, output, last, [&](std::uint32_t index) {
                const std::int16_t value = index < v.decoded.size() ? v.decoded[index] : std::int16_t{0};
                return Stereo{value, value};
            });
        }
        const std::size_t width = (buffer.format == Format::Pcm8 ? 1u : 2u) * (buffer.stereo ? 2u : 1u);
        const std::uint8_t* data = samples(buffer.address & ~3u, static_cast<std::size_t>(buffer.length) * width);
        if (data == nullptr) {
            return play_from(v, output, last, [](std::uint32_t) { return Stereo{0, 0}; });
        }
        const bool wide = buffer.format == Format::Pcm16;
        const bool two = buffer.stereo;
        return play_from(v, output, last, [=](std::uint32_t index) {
            const std::uint8_t* p = data + static_cast<std::size_t>(index) * width;
            const auto one = [wide](const std::uint8_t* q) {
                return wide ? static_cast<std::int16_t>(q[0] | q[1] << 8) : static_cast<std::int16_t>(static_cast<std::int8_t>(q[0]) * 256);
            };
            const std::int16_t left = one(p);
            return Stereo{left, two ? one(p + (wide ? 2 : 1)) : left};
        });
    };

    const auto play_frame = [&](Voice& v) {
        v.frame = {};
        const bool follows_on = v.ran_out_at_frame_end && !v.queue.empty();
        v.ran_out_at_frame_end = false;
        if (v.remaining == 0 && !follows_on) {
            if (dequeue(v)) {
                return;
            }
            // Out of buffers the voice stops, and says which one it finished: a title waits on that.
            v.enabled = false;
            v.buffer_update = true;
            v.last_id = v.current_id;
            v.current_id = 0;
            v.position = 0;
            return;
        }
        v.position = v.length - v.remaining;
        std::size_t output = 0;
        while (output < kFrame) {
            if (v.remaining == 0 && !dequeue(v)) {
                break;
            }
            output = play_buffer(v, output);
        }
        v.ran_out_at_frame_end = v.remaining == 0 && output == kFrame;
        filter(v, output);
    };

    const auto parse = [&](Voice& v, std::uint32_t base, std::uint32_t coefficients) {
        const std::uint32_t flags = read32(base);
        if (flags == 0) {
            return;
        }
        if ((flags & kDirtyReset) != 0) {
            v = Voice{};
        }
        if ((flags & kDirtyPartialReset) != 0) {
            v.queue.clear();
            v.ran_out_at_frame_end = false;
        }
        if ((flags & kDirtyEnable) != 0) {
            v.enabled = memory_.read8(base + kConfigEnable) != 0;
            v.ran_out_at_frame_end = false;
        }
        if ((flags & kDirtySync) != 0) {
            v.sync_count = read16(base + kConfigSync);
        }
        if ((flags & kDirtyRate) != 0) {
            const float rate = read_float(base + kConfigRate);
            v.rate = rate > 0 ? rate : 1.0;
        }
        if ((flags & kDirtyInterpolation) != 0) {
            v.interpolate = memory_.read8(base + kConfigInterpolation) != 2;
        }
        if ((flags & kDirtyCoefficients) != 0) {
            for (std::uint32_t i = 0; i < 16; ++i) {
                v.coefficients[i] = static_cast<std::int16_t>(read16(coefficients + i * 2));
            }
        }
        for (std::uint32_t mix = 0; mix < 3; ++mix) {
            if ((flags & (kDirtyGain << mix)) != 0) {
                v.gain_from[mix] = v.gain[mix];
                v.ramp[mix] = true;
                for (std::uint32_t channel = 0; channel < 4; ++channel) {
                    v.gain[mix][channel] = read_float(base + kConfigGain + (mix * 4 + channel) * 4);
                }
            }
        }
        if ((flags & kDirtyFilters) != 0) {
            const std::uint32_t enabled = read16(base + kConfigFilters);
            const Voice blank;
            if ((enabled & 1) == 0 || !v.simple_on) { // switched off it forgets its state
                v.simple_b0 = blank.simple_b0;
                v.simple_a1 = 0;
                v.simple_y = {};
            }
            if ((enabled & 2) == 0 || !v.biquad_on) {
                v.biquad_b = blank.biquad_b;
                v.biquad_a = {};
                v.biquad_x = {};
                v.biquad_y = {};
            }
            v.simple_on = (enabled & 1) != 0;
            v.biquad_on = (enabled & 2) != 0;
        }
        const auto half = [&](std::uint32_t at) { return static_cast<std::int32_t>(static_cast<std::int16_t>(read16(at))); };
        if ((flags & kDirtySimpleFilter) != 0) {
            v.simple_on = true;
            v.simple_b0 = half(base + kConfigSimpleFilter);
            v.simple_a1 = half(base + kConfigSimpleFilter + 2);
        }
        if ((flags & kDirtyBiquadFilter) != 0) {
            v.biquad_on = true;
            v.biquad_a = {half(base + kConfigBiquadFilter + 2), half(base + kConfigBiquadFilter)};
            v.biquad_b = {half(base + kConfigBiquadFilter + 8), half(base + kConfigBiquadFilter + 6), half(base + kConfigBiquadFilter + 4)};
        }
        const std::uint32_t flags1 = read16(base + kConfigFlags1);
        if ((flags & (kDirtyFormat | kDirtyEmbedded)) != 0) {
            const std::uint32_t format = flags1 >> 2 & 3;
            v.format = format == 0 ? Format::Pcm8 : format == 2 ? Format::Adpcm : Format::Pcm16;
        }
        if ((flags & (kDirtyStereo | kDirtyEmbedded)) != 0) {
            v.stereo = (flags1 & 3) == 2;
        }
        const std::uint32_t play_position = (flags & kDirtyPlayPosition) != 0 ? read_dsp32(base + kConfigPlayPosition) : 0;
        if ((flags & kDirtyPartialBuffer) != 0) { // the buffer playing grew
            const std::uint32_t played = v.length - v.remaining;
            v.length = std::max(read_dsp32(base + kConfigLength), played);
            v.remaining = v.length - played;
            v.playing.length = v.length;
        }
        if ((flags & kDirtyEmbedded) != 0) {
            const std::uint32_t flags2 = read16(base + kConfigFlags2);
            Buffer b;
            b.address = read_dsp32(base + kConfigAddress);
            b.length = read_dsp32(base + kConfigLength);
            b.format = v.format;
            b.stereo = v.stereo;
            b.looping = (flags2 & 2) != 0;
            b.id = read16(base + kConfigBufferId);
            b.has_history = (flags2 & 1) != 0;
            b.history = {static_cast<std::int16_t>(read16(base + kConfigAdpcm)), static_cast<std::int16_t>(read16(base + kConfigAdpcm + 2))};
            b.play_position = play_position;
            v.queue.push_back(b);
        }
        if ((flags & kDirtyQueue) != 0) {
            const std::uint32_t queued = read16(base + kConfigBuffersDirty);
            for (std::uint32_t slot = 0; slot < 4; ++slot) {
                if ((queued >> slot & 1) == 0) {
                    continue;
                }
                const std::uint32_t at = base + kConfigBuffers + slot * kConfigBufferSize;
                Buffer b;
                b.length = read_dsp32(at + 4);
                if (b.length == 0) {
                    continue;
                }
                b.address = read_dsp32(at);
                b.format = v.format;
                b.stereo = v.stereo;
                b.looping = memory_.read8(at + 15) != 0;
                b.id = read16(at + 16);
                b.has_history = memory_.read8(at + 14) != 0;
                b.history = {static_cast<std::int16_t>(read16(at + 10)), static_cast<std::int16_t>(read16(at + 12))};
                b.from_queue = true;
                v.queue.push_back(b);
            }
            memory_.write16(base + kConfigBuffersDirty, 0);
        }
        memory_.write32(base, 0);
    };

    // The voices.
    std::array<Quad, 3> mixes{};
    const std::uint32_t configurations = dsp_address(kSourceConfigurations) + read * kRegionStride;
    const std::uint32_t coefficients = dsp_address(kAdpcmCoefficients) + read * kRegionStride;
    const std::uint32_t statuses = dsp_address(kSourceStatuses) + write * kRegionStride;
    for (std::uint32_t index = 0; index < kVoices; ++index) {
        Voice& v = d.voices[index];
        parse(v, configurations + index * kConfigSize, coefficients + index * kCoefficientsSize);
        if (v.enabled) {
            play_frame(v);
        }
        mix_voice(v, mixes);
        const std::uint32_t status = statuses + index * kStatusSize;
        memory_.write8(status, v.enabled ? 1 : 0);
        memory_.write8(status + 1, v.buffer_update ? 1 : 0);
        v.buffer_update = false;
        memory_.write16(status + 2, v.sync_count);
        memory_.write16(status + 4, static_cast<std::uint16_t>(v.position >> 16));
        memory_.write16(status + 6, static_cast<std::uint16_t>(v.position));
        memory_.write16(status + 8, v.current_id);
        memory_.write16(status + 10, v.last_id);
    }

    // The mixer's configuration.
    const std::uint32_t mixer = dsp_address(kDspConfiguration) + read * kRegionStride;
    if (const std::uint32_t flags = read32(mixer); flags != 0) {
        if ((flags & kMixerDirtyVolume) != 0) {
            d.volume[0] = read_float(mixer + kMixerVolume);
        }
        for (std::uint32_t aux = 0; aux < 2; ++aux) {
            if ((flags & (kMixerDirtyAuxVolume << aux)) != 0) {
                d.volume[aux + 1] = read_float(mixer + kMixerAuxVolume + aux * 4);
            }
            if ((flags & (kMixerDirtyAux << aux)) != 0) {
                d.aux[aux] = read16(mixer + kMixerAux + aux * 2) != 0;
            }
        }
        if ((flags & kMixerDirtyOutput) != 0) {
            d.stereo = read16(mixer + kMixerOutput) != 0; // surround comes out as stereo
        }
        memory_.write32(mixer, 0);
    }

    // Mixes 1 and 2 go out to the title when it asks, and what it made of the last ones comes back.
    const std::uint32_t from = dsp_address(kIntermediateSamples) + read * kRegionStride;
    const std::uint32_t to = dsp_address(kIntermediateSamples) + write * kRegionStride;
    d.kept[0] = mixes[0];
    for (std::uint32_t aux = 0; aux < 2; ++aux) {
        if (!d.aux[aux]) {
            d.kept[aux + 1] = mixes[aux + 1];
            continue;
        }
        const std::uint32_t offset = aux * kAuxMixSize;
        memory_.read(from + offset, d.kept[aux + 1].data(), kAuxMixSize);
        memory_.write(to + offset, mixes[aux + 1].data(), kAuxMixSize);
    }

    // Down to two channels.
    std::array<std::array<std::int32_t, 2>, kFrame> frame{};
    for (std::size_t mix = 0; mix < 3; ++mix) {
        const float volume = d.volume[mix];
        if (volume == 0) {
            continue;
        }
        for (std::size_t i = 0; i < kFrame; ++i) {
            const auto clamped = [](float value) { return std::clamp(static_cast<std::int32_t>(std::clamp(value, -1e9f, 1e9f)), -32768, 32767); };
            const float a = static_cast<float>(d.kept[mix][0][i]) * volume;
            const float b = static_cast<float>(d.kept[mix][1][i]) * volume;
            const float c = static_cast<float>(d.kept[mix][2][i]) * volume;
            const float e = static_cast<float>(d.kept[mix][3][i]) * volume;
            const std::int32_t left = d.stereo ? clamped(a + c) : clamped((a + b + c + e) / 2);
            const std::int32_t right = d.stereo ? clamped(b + e) : left;
            frame[i][0] = std::clamp(frame[i][0] + left, -32768, 32767);
            frame[i][1] = std::clamp(frame[i][1] + right, -32768, 32767);
        }
    }
    const std::uint32_t final_samples = dsp_address(kFinalSamples) + write * kRegionStride;
    std::array<Stereo, kFrame> packed;
    std::int32_t peak = 0;
    for (std::size_t i = 0; i < kFrame; ++i) {
        packed[i] = {static_cast<std::int16_t>(frame[i][0]), static_cast<std::int16_t>(frame[i][1])};
        peak = std::max({peak, std::abs(frame[i][0]), std::abs(frame[i][1])});
    }
    memory_.write(final_samples, packed.data(), sizeof packed);

    // The console's speakers forgive peaks at the very top; a PC's sound card converts the rate first, which overshoots
    // them and cuts the overshoot, and that clicks on loud sounds. So what goes out stays under the top: the gain drops
    // within the frame a peak comes in, and climbs back over about a fifth of a second, both without a step.
    const float wanted = peak > kLimit ? static_cast<float>(kLimit) / static_cast<float>(peak) : 1.0f;
    const float next = wanted < d.limit ? wanted : std::min(d.limit + kLimitRelease, wanted);
    for (std::size_t i = 0; i < kFrame; ++i) {
        const float gain = d.limit + (next - d.limit) * (static_cast<float>(i + 1) / static_cast<float>(kFrame));
        d.output.push_back(static_cast<std::int16_t>(static_cast<float>(frame[i][0]) * gain));
        d.output.push_back(static_cast<std::int16_t>(static_cast<float>(frame[i][1]) * gain));
    }
    d.limit = next;
    if (d.output.size() > kMaxOutput * 2) {
        d.output.erase(d.output.begin(), d.output.end() - static_cast<std::ptrdiff_t>(kMaxOutput * 2));
    }
}

std::vector<std::int16_t> Process::take_audio() {
    if (dsp_mix_ == nullptr) {
        return {};
    }
    std::vector<std::int16_t> out;
    out.swap(dsp_mix_->output);
    return out;
}

} // namespace mhf::ctr
