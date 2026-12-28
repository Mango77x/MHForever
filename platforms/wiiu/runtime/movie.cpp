// The console's H.264 decoder (h264.rpl), with FFmpeg's. The game takes the movie's file apart itself.
#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <set>

#include "guest.hpp"
#include "media/avc_decoder.hpp"

namespace mhf::wiiu {
namespace {
struct Movie {
    std::unique_ptr<psp::media::AvcDecoder> decoder;
    uint32_t callback = 0, user = 0, unit = 0, unit_size = 0, frames = 0;
    double time = 0;
    std::multiset<double> times;  // of what went in and has not come out: pictures come out in the order they are shown
    psp::media::Picture picture;
    uint32_t output = 0;
};
std::map<uint32_t, Movie> movies;
}  // namespace

WIIU_RETURNS(H264DECCheckMemSegmentation, 0)
WIIU_FUNCTION(H264DECMemoryRequirement) { s32(c->r[7], 0x10000), c->r[3] = 0; }
WIIU_FUNCTION(H264DECInitParam) { movies[c->r[4]] = {}, c->r[3] = 0; }
WIIU_FUNCTION(H264DECSetParam_FPTR_OUTPUT) { movies[c->r[3]].callback = c->r[4], c->r[3] = 0; }
WIIU_FUNCTION(H264DECSetParam_USER_MEMORY) { movies[c->r[3]].user = l32(c->r[4]), c->r[3] = 0; }
WIIU_RETURNS(H264DECSetParam_OUTPUT_PER_FRAME, 0)
WIIU_RETURNS(H264DECOpen, 0)
WIIU_FUNCTION(H264DECBegin) {
    Movie& m = movies[c->r[3]];
    m.decoder = std::make_unique<psp::media::AvcDecoder>(), m.times.clear();
    c->r[3] = m.decoder->open() ? 0 : 0x1000000;
}
WIIU_FUNCTION(H264DECSetBitstream) {
    Movie& m = movies[c->r[3]];
    m.unit = c->r[4], m.unit_size = c->r[5], m.time = c->f[1], c->r[3] = 0;
}
WIIU_FUNCTION(H264DECExecute) {
    Movie& m = movies[c->r[3]];
    const uint32_t into = c->r[4];
    c->r[3] = 0xe4;
    if (!m.decoder || !m.decoder->is_open()) return;
    m.times.insert(m.time);
    // The game waits for an answer to every unit; one with another memory than its own says that nothing came out.
    if (!m.output) m.output = guest_allocate(0x200);
    const uint32_t output = m.output, list = output + 0x20, result = output + 0x40;
    std::memset(P(output), 0, 0x200);
    s32(output, 1), s32(output + 4, list), s32(output + 8, m.user), s32(list, result);
    if (m.decoder->decode({P(m.unit), m.unit_size}, m.picture)) {
        const auto& p = m.picture;
        const uint32_t pitch = (p.width + 255) & ~255u, rows = (p.height + 15) & ~15u;
        for (uint32_t y = 0; y < p.height; ++y) std::memcpy(P(into + y * pitch), &p.y[static_cast<size_t>(y) * p.width], p.width);
        const uint32_t half = (p.width + 1) / 2;
        for (uint32_t y = 0; y < p.height / 2; ++y) {
            uint8_t* out = P(into + (rows + y) * pitch);
            const uint8_t *cb = &p.cb[static_cast<size_t>(y) * half], *cr = &p.cr[static_cast<size_t>(y) * half];
            for (uint32_t x = 0; x < half; ++x) out[2 * x] = cb[x], out[2 * x + 1] = cr[x];
        }
        memory_written(into, pitch * rows * 3 / 2);
        s32(result, 100), sfd(result + 8, *m.times.begin()), s32(result + 0x10, p.width), s32(result + 0x14, p.height), s32(result + 0x18, pitch), s32(result + 0x44, into);
        m.times.erase(m.times.begin());
        if (++m.frames == 1) std::printf("a movie: %ux%u\n", p.width, p.height);
    }
    if (m.callback) call_guest(c, m.callback, {output});
}
WIIU_RETURNS(H264DECEnd, 0)
WIIU_FUNCTION(H264DECClose) { movies.erase(c->r[3]), c->r[3] = 0; }
}  // namespace mhf::wiiu
