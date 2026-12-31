// AX, the console's mixer: 96 voices at 32 kHz, three milliseconds at a time, and the television's stereo out of them.
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "guest.hpp"

namespace mhf::wiiu {
namespace {
constexpr int kVoices = 96, kRate = 32000, kFrame = 96;
constexpr uint32_t kVoiceSize = 0x60;
enum : uint32_t { kState = 4, kPriority = 0x1c, kCallback = 0x20, kUser = 0x24, kOffsets = 0x34 };

struct Voice {
    bool used = false, playing = false;
    uint32_t order = 0;
    // Where it is
    uint32_t type = 0, looping = 0, loop = 0, end = 0, at = 0, data = 0;
    double fraction = 0, ratio = 1;
    int16_t coefficients[16]{};
    uint16_t scale = 0, loop_scale = 0;
    int before[2]{}, loop_before[2]{};
    float last = 0, next = 0;
    bool primed = false;
    float volume = 0, volume_step = 0;
    float mix[6]{}, mix_step[6]{};
    float low = 0, low_a = 1, low_b = 0;
    bool filtered = false;
};
std::array<Voice, kVoices> voices;
uint32_t voice_memory = 0, frame_callback = 0, orders = 0;
SDL_AudioStream* stream = nullptr;
float device_volume = 1;

uint32_t address(int i) { return voice_memory + kVoiceSize * static_cast<uint32_t>(i); }
Voice* voice(uint32_t at) {
    const uint32_t i = (at - voice_memory) / kVoiceSize;
    return voice_memory && i < kVoices ? &voices[i] : nullptr;
}
int index_of(const Voice& v) { return static_cast<int>(&v - voices.data()); }

// The next sample as stored; false when the voice came to its end.
bool decode(Voice& v, float& out) {
    if (v.type == 0) {  // ADPCM: offsets are nibbles, two of every sixteen a header
        if ((v.at & 15) < 2) v.scale = static_cast<uint16_t>(l8(v.data + (v.at >> 4 << 3))), v.at = (v.at & ~15u) + 2;
        const uint32_t byte = l8(v.data + v.at / 2);
        int nibble = v.at & 1 ? static_cast<int>(byte & 15) : static_cast<int>(byte >> 4);
        if (nibble > 7) nibble -= 16;
        const int* p = v.before;
        const int16_t* k = &v.coefficients[(v.scale >> 4 & 7) * 2];
        const int sample = std::clamp((((nibble << (v.scale & 15)) << 11) + 1024 + k[0] * p[0] + k[1] * p[1]) >> 11, -32768, 32767);
        v.before[1] = v.before[0], v.before[0] = sample, out = static_cast<float>(sample);
    } else if (v.type == 10) out = static_cast<float>(static_cast<int16_t>(l16(v.data + 2 * v.at)));
    else out = static_cast<float>(static_cast<int8_t>(l8(v.data + v.at)) * 256);
    if (v.at == v.end) {
        if (!v.looping) return false;
        v.at = v.loop;
        if (v.type == 0) v.scale = v.loop_scale, v.before[0] = v.loop_before[0], v.before[1] = v.loop_before[1];
    } else ++v.at;
    return true;
}

void mix_voice(Voice& v, float* out) {
    if (!v.data || v.ratio <= 0) return void(v.playing = false);
    for (int i = 0; i < kFrame && v.playing; ++i) {
        if (!v.primed) v.last = 0, v.playing = decode(v, v.next), v.primed = true, v.fraction = 0;
        float s = v.last + (v.next - v.last) * static_cast<float>(v.fraction);
        if (v.filtered) s = v.low = v.low_a * s + v.low_b * v.low;
        s *= v.volume;
        for (int k = 0; k < 6; ++k) v.mix[k] = std::max(v.mix[k] + v.mix_step[k], 0.0f);
        // Left and right, the two behind, the centre and the low one, folded into two.
        out[2 * i] += s * (v.mix[0] + 0.7f * (v.mix[2] + v.mix[4]) + 0.5f * v.mix[5]);
        out[2 * i + 1] += s * (v.mix[1] + 0.7f * (v.mix[3] + v.mix[4]) + 0.5f * v.mix[5]);
        v.volume = std::max(v.volume + v.volume_step, 0.0f);
        for (v.fraction += v.ratio; v.fraction >= 1 && v.playing; v.fraction -= 1) v.last = v.next, v.playing = decode(v, v.next);
    }
}

void write_back(const Voice& v) {
    const uint32_t at = address(index_of(v));
    s32(at + kState, v.playing), s32(at + kOffsets + 0xc, v.at);
}

void one_frame(MhfPpc* c) {
    if (frame_callback) call_guest(c, frame_callback, {});
    float out[kFrame * 2]{};
    for (Voice& v : voices)
        if (v.used && v.playing) mix_voice(v, out), write_back(v);
    const float loud = device_volume * static_cast<float>(volume) / 100 / 32768.0f;
    for (float& s : out) s = std::clamp(s * loud, -1.0f, 1.0f);
    if (stream && SDL_GetAudioStreamQueued(stream) < kRate / 5 * 8) SDL_PutAudioStreamData(stream, out, sizeof out);
}
float level(uint32_t v) { return static_cast<float>(v & 0xffff) / 32768.0f; }
float step(uint32_t v) { return static_cast<float>(static_cast<int16_t>(v)) / 32768.0f; }
}  // namespace

WIIU_FUNCTION(AXInit) {
    if (voice_memory) return;
    voice_memory = guest_allocate(kVoiceSize * kVoices);
    for (int i = 0; i < kVoices; ++i) s32(address(i), static_cast<uint32_t>(i));
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kRate};
    on_host_stack([&] {
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (stream) SDL_ResumeAudioStreamDevice(stream);
    });
    if (stream) std::printf("sound: %s\n", SDL_GetCurrentAudioDriver());
    else std::printf("no sound: %s\n", SDL_GetError());
    start_native_thread("sound", -1, [](MhfPpc* c) {
        for (uint64_t next = system_ticks();;) {
            next += kTicksPerSecond * 3 / 1000;
            const uint64_t now = system_ticks();
            if (now > next + kTicksPerSecond / 5) next = now;  // it was held up: do not run after what is lost
            sleep_until(next);
            one_frame(c);
        }
    });
}
WIIU_FUNCTION(AXRegisterFrameCallback) { frame_callback = c->r[3], c->r[3] = 0; }
WIIU_FUNCTION(AXGetDeviceMode) { s32(c->r[4], 0), c->r[3] = 0; }  // stereo
WIIU_FUNCTION(AXSetDeviceVolume) {
    if (c->r[3] == 0) device_volume = level(c->r[5]);
    c->r[3] = 0;
}
WIIU_FUNCTION(AXAcquireVoice) {
    const uint32_t priority = c->r[3], callback = c->r[4], user = c->r[5];
    Voice* free = nullptr;
    for (Voice& v : voices)
        if (!v.used) {
            free = &v;
            break;
        }
    if (!free) {  // the least important one gives way, and its owner is told
        for (Voice& v : voices) {
            const uint32_t p = l32(address(index_of(v)) + kPriority);
            if (p < priority && (!free || p < l32(address(index_of(*free)) + kPriority) || (p == l32(address(index_of(*free)) + kPriority) && v.order < free->order))) free = &v;
        }
        if (!free) return void(c->r[3] = 0);
        const uint32_t at = address(index_of(*free));
        free->playing = false;
        if (l32(at + kCallback)) call_guest(c, l32(at + kCallback), {at});
    }
    *free = {}, free->used = true, free->order = ++orders;
    const uint32_t at = address(index_of(*free));
    std::memset(P(at + 4), 0, kVoiceSize - 4);
    s32(at + kPriority, priority), s32(at + kCallback, callback), s32(at + kUser, user), c->r[3] = at;
}
#define FOR_VOICE(name)                                       \
    static void name##_voice(MhfPpc* c, Voice& v);            \
    WIIU_FUNCTION(name) {                                     \
        if (Voice* v = voice(c->r[3])) name##_voice(c, *v);   \
    }                                                         \
    static void name##_voice([[maybe_unused]] MhfPpc* c, Voice& v)
FOR_VOICE(AXFreeVoice) { v.used = v.playing = false, write_back(v); }
FOR_VOICE(AXSetVoiceState) { v.playing = c->r[4] == 1, write_back(v); }
FOR_VOICE(AXSetVoiceOffsets) {
    const uint32_t o = c->r[4];
    v.type = l16(o), v.looping = l16(o + 2), v.loop = l32(o + 4), v.end = l32(o + 8), v.at = l32(o + 12), v.data = l32(o + 16);
    std::memmove(P(c->r[3] + kOffsets), P(o), 0x14), v.primed = false;
}
FOR_VOICE(AXGetVoiceOffsets) {
    const uint32_t o = c->r[4];
    s16(o, v.type), s16(o + 2, v.looping), s32(o + 4, v.loop), s32(o + 8, v.end), s32(o + 12, v.at), s32(o + 16, v.data);
}
FOR_VOICE(AXSetVoiceAdpcm) {
    for (uint32_t i = 0; i < 16; ++i) v.coefficients[i] = static_cast<int16_t>(l16(c->r[4] + 2 * i));
    v.scale = static_cast<uint16_t>(l16(c->r[4] + 34)), v.before[0] = static_cast<int16_t>(l16(c->r[4] + 36)), v.before[1] = static_cast<int16_t>(l16(c->r[4] + 38));
}
FOR_VOICE(AXSetVoiceAdpcmLoop) {
    v.loop_scale = static_cast<uint16_t>(l16(c->r[4])), v.loop_before[0] = static_cast<int16_t>(l16(c->r[4] + 2)), v.loop_before[1] = static_cast<int16_t>(l16(c->r[4] + 4));
}
FOR_VOICE(AXSetVoiceVe) { v.volume = level(l16(c->r[4])), v.volume_step = step(l16(c->r[4] + 2)); }
// How many of its samples go by for each of the mixer's.
static double speed(double ratio) {
    static bool told = false;
    if (!(ratio >= 0 && ratio <= 8) && !told) std::printf("a voice's speed out of reach: %g\n", ratio), told = true;
    return ratio > 0 ? std::min(ratio, 8.0) : 0;
}
FOR_VOICE(AXSetVoiceSrc) { v.ratio = speed(l32(c->r[4]) / 65536.0); }
FOR_VOICE(AXSetVoiceSrcRatio) { v.ratio = speed(c->f[1]), c->r[3] = 0; }
FOR_VOICE(AXSetVoiceDeviceMix) {
    if (c->r[4] == 0 && c->r[5] == 0)  // the television; four buses for each channel, the first is what is heard
        for (uint32_t k = 0; k < 6; ++k) v.mix[k] = level(l16(c->r[6] + 16 * k)), v.mix_step[k] = step(l16(c->r[6] + 16 * k + 2));
    c->r[3] = 0;
}
FOR_VOICE(AXSetVoiceLpf) { v.filtered = l16(c->r[4]), v.low_a = level(l16(c->r[4] + 4)), v.low_b = level(l16(c->r[4] + 6)); }
FOR_VOICE(AXSetVoiceLpfCoefs) { v.low_a = level(c->r[4]), v.low_b = level(c->r[5]); }
WIIU_FUNCTION(AXComputeLpfCoefs) {
    const double k = 2.0 - std::cos(2.0 * 3.14159265358979 * c->r[3] / kRate), b = k - std::sqrt(k * k - 1.0);
    s16(c->r[4], static_cast<uint32_t>((1.0 - b) * 32767.0)), s16(c->r[5], static_cast<uint32_t>(b * 32767.0));
}
#define QUIET(name) \
    WIIU_FUNCTION(name) {}
QUIET(AXUserBegin) QUIET(AXUserEnd) QUIET(AXSetVoiceType) QUIET(AXSetVoiceSrcType) QUIET(AXSetVoiceMixerSelect) QUIET(AXSetDefaultMixerSelect) QUIET(AXFXSetHooks)
WIIU_RETURNS(AXUserIsProtected, 0)
WIIU_RETURNS(AXRegisterAuxACallback, 0)
WIIU_RETURNS(AXRegisterAuxBCallback, 0)
WIIU_RETURNS(AXSetDRCVSMode, 0)
WIIU_RETURNS(AXRegisterDeviceFinalMixCallback, 0)
}  // namespace mhf::wiiu
