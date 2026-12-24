#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// Single-producer/single-consumer ring of stereo 16-bit frames: the IOP mixes into it on the EE
// thread and the host audio callback drains it, so neither side ever blocks the other.
class Spu2FrameRing
{
public:
    // `targetLatencyFrames` (0 disables it) is the fill level to keep near: the IOP mixes at 48 kHz of
    // *emulated* time, which falls behind the device while the game loads and then catches up.
    Spu2FrameRing(size_t capacityFrames, size_t prebufferFrames, size_t maxLatencyFrames, size_t targetLatencyFrames = 0u);

    // Producer side. Frames that do not fit are dropped: the host is behind and old audio is stale anyway.
    size_t push(const int16_t *samples, size_t frames);

    // Consumer side. Always fills `frames`, padding with silence. After running dry it waits for
    // `prebufferFrames` before resuming, so a slow producer gives gaps instead of a buzz of tiny chunks;
    // beyond `maxLatencyFrames` queued, the oldest frames are skipped to keep audio in sync. With a
    // target latency, a queue far from it is played faster or slower at the same pitch: small pieces of
    // it are repeated or left out where the wave goes on the same way (WSOLA).
    // Returns the frames produced.
    size_t pop(int16_t *out, size_t frames);

    [[nodiscard]] size_t available() const noexcept;
    [[nodiscard]] uint64_t underruns() const noexcept { return m_underruns.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t latencyDroppedFrames() const noexcept { return m_latencyDroppedFrames.load(std::memory_order_relaxed); }

private:
    std::vector<int16_t> m_samples;
    size_t m_capacity;
    size_t m_prebuffer;
    size_t m_maxLatency;
    size_t m_targetLatency;

    // A piece of sound that lasts longer or shorter than what it is made of.
    static constexpr size_t kPiece = 1440u, kFade = 240u, kSearch = 360u; // 30, 5 and 7.5 ms
    size_t stretch(size_t read, size_t queued); // fills m_piece; the frames it used up, 0 with too few to work with
    int m_pace = 0;                             // of playback: 1 faster, -1 slower, 0 as it comes
    std::vector<int16_t> m_piece;               // made by stretch(), being played
    size_t m_pieceAt = 0;
    std::atomic<size_t> m_readIndex{0};
    std::atomic<size_t> m_writeIndex{0};
    bool m_starving = true;
    std::atomic<uint64_t> m_underruns{0};
    std::atomic<uint64_t> m_latencyDroppedFrames{0};
};

// Counters of the active host audio ring for the perf log: callbacks that found it empty, and frames
// skipped because the game ran more than the latency budget ahead of the device. Both are audible.
uint64_t spu2AudioPushedFrames();
uint64_t spu2AudioUnderruns();
uint64_t spu2AudioLatencyDroppedFrames();

// Takes the SPU2's mix to the host, which pulls it with spu2AudioPop() (runtime/ps2_audio.h).
class Spu2AudioOutput
{
public:
    Spu2AudioOutput();
    ~Spu2AudioOutput();

    Spu2AudioOutput(const Spu2AudioOutput &) = delete;
    Spu2AudioOutput &operator=(const Spu2AudioOutput &) = delete;

    void submit(const int16_t *samples, size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
