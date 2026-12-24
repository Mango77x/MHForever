#include "ps2_audio_stream.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

Spu2FrameRing::Spu2FrameRing(size_t capacityFrames, size_t prebufferFrames, size_t maxLatencyFrames, size_t targetLatencyFrames)
    : m_samples((capacityFrames + 1u) * 2u),
      m_capacity(capacityFrames + 1u),
      m_prebuffer(std::min(prebufferFrames, capacityFrames)),
      m_maxLatency(std::min(maxLatencyFrames, capacityFrames)),
      m_targetLatency(std::min(targetLatencyFrames, capacityFrames))
{
}

size_t Spu2FrameRing::available() const noexcept
{
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    const size_t read = m_readIndex.load(std::memory_order_acquire);
    return (write + m_capacity - read) % m_capacity;
}

size_t Spu2FrameRing::push(const int16_t *samples, size_t frames)
{
    const size_t write = m_writeIndex.load(std::memory_order_relaxed);
    const size_t read = m_readIndex.load(std::memory_order_acquire);
    const size_t free = m_capacity - 1u - (write + m_capacity - read) % m_capacity;
    const size_t count = std::min(frames, free);
    for (size_t i = 0; i < count;)
    {
        const size_t index = (write + i) % m_capacity;
        const size_t run = std::min(count - i, m_capacity - index);
        std::memcpy(&m_samples[index * 2u], samples + i * 2u, run * 2u * sizeof(int16_t));
        i += run;
    }
    m_writeIndex.store((write + count) % m_capacity, std::memory_order_release);
    return count;
}

// One piece at the pace of now. It starts just as the queue goes on, and ends in a jump forward (faster) or back (slower) to
// a place up to kSearch away where the wave looks the same, faded over kFade. So nothing is heard but the pace.
size_t Spu2FrameRing::stretch(size_t read, size_t queued)
{
    const auto sample = [&](size_t at, size_t channel) { return static_cast<int>(m_samples[((read + at) % m_capacity) * 2u + channel]); };
    // From `from`, where the piece's fade starts, to somewhere in [lowest, highest].
    if (queued < 2u * kSearch + kFade)
        return 0u;
    const size_t from = m_pace > 0 ? kPiece - kFade : std::min(kPiece - kFade + kSearch, queued - kFade);
    const size_t lowest = m_pace > 0 ? from + kSearch / 3u : from - kSearch, highest = m_pace > 0 ? from + kSearch : from - kSearch / 3u;
    if (std::max(from, highest) + kFade > queued)
        return 0u;
    size_t best = lowest;
    double bestLikeness = -2.0;
    const auto likeness = [&](size_t at, size_t step)
    {
        double both = 0.0, a2 = 1.0, b2 = 1.0;
        for (size_t i = 0; i < kFade; i += step)
            for (size_t channel = 0; channel < 2u; ++channel)
            {
                const double a = sample(from + i, channel), b = sample(at + i, channel);
                both += a * b;
                a2 += a * a;
                b2 += b * b;
            }
        // Of two as good, the farther one: it takes fewer to change the pace.
        const double jump = static_cast<double>(at > from ? at - from : from - at) / static_cast<double>(kSearch);
        return both / std::sqrt(a2 * b2) + 0.02 * jump;
    };
    for (size_t at = lowest; at <= highest; at += 4u)
        if (const double l = likeness(at, 4u); l > bestLikeness)
        {
            bestLikeness = l;
            best = at;
        }
    const size_t around = best;
    bestLikeness = -2.0;
    for (size_t at = std::max(around, lowest + 3u) - 3u; at <= std::min(around + 3u, highest); ++at)
        if (const double l = likeness(at, 1u); l > bestLikeness)
        {
            bestLikeness = l;
            best = at;
        }

    m_piece.resize((from + kFade) * 2u);
    for (size_t i = 0; i < from; ++i)
        for (size_t channel = 0; channel < 2u; ++channel)
            m_piece[i * 2u + channel] = static_cast<int16_t>(sample(i, channel));
    for (size_t i = 0; i < kFade; ++i)
    {
        const double in = (static_cast<double>(i) + 0.5) / static_cast<double>(kFade);
        for (size_t channel = 0; channel < 2u; ++channel)
            m_piece[(from + i) * 2u + channel] = static_cast<int16_t>(std::lrint(sample(from + i, channel) * (1.0 - in) + sample(best + i, channel) * in));
    }
    m_pieceAt = 0u;
    return best + kFade;
}

size_t Spu2FrameRing::pop(int16_t *out, size_t frames)
{
    size_t read = m_readIndex.load(std::memory_order_relaxed);
    const size_t write = m_writeIndex.load(std::memory_order_acquire);
    size_t queued = (write + m_capacity - read) % m_capacity;

    if (m_starving && queued < m_prebuffer)
    {
        std::memset(out, 0, frames * 2u * sizeof(int16_t));
        return 0u;
    }
    m_starving = false;

    if (queued > m_maxLatency)
    {
        m_latencyDroppedFrames.fetch_add(queued - m_maxLatency, std::memory_order_relaxed);
        read = (read + queued - m_maxLatency) % m_capacity;
        queued = m_maxLatency;
    }

    size_t produced = 0u;
    while (produced < frames)
    {
        if (const size_t left = m_piece.size() / 2u - m_pieceAt; left != 0u)
        {
            const size_t run = std::min(frames - produced, left);
            std::memcpy(out + produced * 2u, &m_piece[m_pieceAt * 2u], run * 2u * sizeof(int16_t));
            m_pieceAt += run;
            produced += run;
            continue;
        }
        m_piece.clear();
        m_pieceAt = 0u;
        if (queued == 0u)
            break;

        // Off its pace only when the queue is far from where it should be, and until it is back: the game hands over two
        // vblanks' worth at a time, so the queue is never still.
        if (m_targetLatency != 0u)
        {
            if (queued > m_targetLatency * 8u / 5u)
                m_pace = 1;
            else if (queued < m_targetLatency / 2u)
                m_pace = -1;
            else if ((m_pace > 0 && queued <= m_targetLatency) || (m_pace < 0 && queued >= m_targetLatency))
                m_pace = 0;
        }
        if (m_pace != 0)
            if (const size_t used = stretch(read, queued); used != 0u)
            {
                read = (read + used) % m_capacity;
                queued -= used;
                continue;
            }
        const size_t run = std::min({frames - produced, queued, m_capacity - read});
        std::memcpy(out + produced * 2u, &m_samples[read * 2u], run * 2u * sizeof(int16_t));
        read = (read + run) % m_capacity;
        queued -= run;
        produced += run;
    }
    m_readIndex.store(read, std::memory_order_release);

    if (produced < frames)
    {
        std::memset(out + produced * 2u, 0, (frames - produced) * 2u * sizeof(int16_t));
        m_starving = true;
        m_underruns.fetch_add(1u, std::memory_order_relaxed);
    }
    return produced;
}

namespace
{
    constexpr unsigned int kSpu2SampleRate = 48000u;
    // 250 ms of headroom, 40 ms to (re)start, some 100 ms of queue, and never more than 200 ms behind the game.
    // Loading, the game makes up to a tenth less sound than is played, for a few seconds, and more just after.
    constexpr size_t kRingFrames = kSpu2SampleRate / 4u;
    constexpr size_t kPrebufferFrames = kSpu2SampleRate / 25u;
    constexpr size_t kTargetLatencyFrames = kSpu2SampleRate / 10u;
    constexpr size_t kMaxLatencyFrames = kSpu2SampleRate / 5u;

    std::atomic<Spu2FrameRing *> g_activeRing{nullptr};
}

size_t spu2AudioPop(int16_t *out, size_t frames)
{
    Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    if (!ring)
    {
        std::memset(out, 0, frames * 2u * sizeof(int16_t));
        return 0u;
    }
    return ring->pop(out, frames);
}

namespace
{
    std::atomic<uint64_t> g_pushedFrames{0};
}

uint64_t spu2AudioPushedFrames()
{
    return g_pushedFrames.load(std::memory_order_relaxed);
}

uint64_t spu2AudioUnderruns()
{
    const Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    return ring ? ring->underruns() : 0u;
}

uint64_t spu2AudioLatencyDroppedFrames()
{
    const Spu2FrameRing *ring = g_activeRing.load(std::memory_order_acquire);
    return ring ? ring->latencyDroppedFrames() : 0u;
}

struct Spu2AudioOutput::Impl
{
    Spu2FrameRing ring{kRingFrames, kPrebufferFrames, kMaxLatencyFrames, kTargetLatencyFrames};

    Impl() { g_activeRing.store(&ring, std::memory_order_release); }
    ~Impl() { g_activeRing.store(nullptr, std::memory_order_release); }
};

Spu2AudioOutput::Spu2AudioOutput() : m_impl(std::make_unique<Impl>())
{
}

Spu2AudioOutput::~Spu2AudioOutput() = default;

namespace
{
    // PS2X_AUDIO_CAPTURE=<file.wav> records the SPU2 mix as the runtime produces it, independent
    // of the host device, so audio regressions can be compared offline.
    class Spu2WavCapture
    {
    public:
        Spu2WavCapture()
        {
            const char *path = std::getenv("PS2X_AUDIO_CAPTURE");
            if (!path || !*path)
                return;
            m_file = std::fopen(path, "wb");
            if (!m_file)
            {
                std::fprintf(stderr, "[audio] PS2X_AUDIO_CAPTURE: cannot open '%s' for writing\n", path);
                return;
            }
            writeHeader();
        }

        ~Spu2WavCapture()
        {
            if (m_file)
                std::fclose(m_file);
        }

        void append(const int16_t *samples, size_t frames)
        {
            if (!m_file || frames == 0u)
                return;
            std::fwrite(samples, sizeof(int16_t) * 2u, frames, m_file);
            m_dataBytes += static_cast<uint32_t>(frames * sizeof(int16_t) * 2u);
            // Keep the header valid so a killed process still leaves a playable file.
            writeHeader();
            std::fseek(m_file, 0, SEEK_END);
        }

    private:
        static void put32(uint8_t *p, uint32_t v)
        {
            p[0] = static_cast<uint8_t>(v);
            p[1] = static_cast<uint8_t>(v >> 8u);
            p[2] = static_cast<uint8_t>(v >> 16u);
            p[3] = static_cast<uint8_t>(v >> 24u);
        }

        void writeHeader()
        {
            uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                             16, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 16, 0,
                             'd', 'a', 't', 'a', 0, 0, 0, 0};
            put32(h + 4, 36u + m_dataBytes);
            put32(h + 24, kSpu2SampleRate);
            put32(h + 28, kSpu2SampleRate * 4u);
            put32(h + 40, m_dataBytes);
            std::fseek(m_file, 0, SEEK_SET);
            std::fwrite(h, 1, sizeof(h), m_file);
        }

        std::FILE *m_file = nullptr;
        uint32_t m_dataBytes = 0u;
    };
}

void Spu2AudioOutput::submit(const int16_t *samples, size_t frames)
{
    static Spu2WavCapture capture;
    capture.append(samples, frames);
    g_pushedFrames.fetch_add(frames, std::memory_order_relaxed);
    m_impl->ring.push(samples, frames);
}
