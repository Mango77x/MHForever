// dsp::DSP (docs/15-mh4u-plan.md, M2): the audio firmware, high level. The title loads its firmware component, talks
// to it through pipes and shared DSP memory, and waits for the semaphore it signals at the end of each audio frame
// (160 samples at 32728 Hz). M2 keeps it running and counting frames; playing the voices comes with M3's sound.

#include "process.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace mhf::ctr {

namespace {

std::string format(const char* fmt, ...) {
    char text[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    return text;
}

constexpr std::uint32_t header(std::uint16_t id, std::uint32_t normal, std::uint32_t translate) {
    return static_cast<std::uint32_t>(id) << 16 | normal << 6 | translate;
}

constexpr std::uint32_t copy_handles(std::uint32_t count) { return (count - 1) << 26; }
constexpr std::uint32_t static_buffer(std::uint32_t size, std::uint32_t id) { return size << 14 | id << 10 | 0x2; }

constexpr std::uint32_t kAudioPipe = 2;
// Where the ARM side sees an address of DSP data memory (16-bit words), in the first of the two regions the
// firmware alternates between; the second is 0x10000 bytes further.
std::uint32_t dsp_to_arm(std::uint16_t address) { return layout::kDspRam + (static_cast<std::uint32_t>(address) << 1) + 0x40000; }
constexpr std::uint16_t kFrameCounter = 0xBFFF;
// The structures the firmware tells the title about once initialised, in this order.
constexpr std::uint16_t kStructures[15] = {0xBFFF, 0x9E92, 0x8680, 0xA792, 0x9430, 0x8400, 0x8540, 0x9492,
                                           0x8710, 0x8410, 0xA912, 0xAA12, 0xAAD2, 0xAC52, 0xAC5C};

} // namespace

void Process::dsp_frame() {
    // Both regions carry the frame count, so whichever the title reads moves on.
    ++dsp_frames_;
    memory_.write16(dsp_to_arm(kFrameCounter), dsp_frames_);
    memory_.write16(dsp_to_arm(kFrameCounter) + 0x10000, dsp_frames_);
    // The firmware reports the mask the title asked for as satisfied, and signals its events.
    dsp_value_ = dsp_mask_;
    if (Object* event = object(dsp_semaphore_event_)) {
        event->value = 1;
    }
    for (const std::uint32_t h : dsp_interrupt_events_) {
        if (Object* event = object(h)) {
            event->value = 1;
        }
    }
}

bool Process::handle_dsp(std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    switch (id) {
    case 0x0001: // RecvData(register) -> 0 once the firmware runs
        reply(id, {dsp_running_ ? 0u : 1u});
        return true;
    case 0x0002: // RecvDataIsReady
    case 0x0004: // SendDataIsEmpty
    case 0x000B: // CheckSemaphoreRequest
        reply(id, {1});
        return true;
    case 0x0003: // SendData
    case 0x0005: // SendFifoEx
    case 0x0007: // SetSemaphore
    case 0x0009: // ClearSemaphore
    case 0x000A: // MaskSemaphore
    case 0x0013: // FlushDataCache
    case 0x0014: // InvalidateDataCache
    case 0x0020: // ForceHeadphoneOut
        reply(id, {});
        return true;
    case 0x0006: // RecvFifoEx
    case 0x001F: // GetHeadphoneStatus: none plugged in
    case 0x0021: // GetIsDspOccupied
        reply(id, {0});
        return true;
    case 0x0008: // GetSemaphore
        reply(id, {dsp_value_});
        return true;
    case 0x000C: // ConvertProcessAddressFromDspDram(address) -> where the title sees it
        reply(id, {dsp_to_arm(static_cast<std::uint16_t>(command(1)))});
        return true;
    case 0x000D: { // WriteProcessPipe(channel, size, data)
        const std::uint32_t channel = command(1);
        const std::uint32_t size = std::min<std::uint32_t>(command(2), 0x1000);
        std::vector<std::uint8_t> data(size);
        memory_.read(command(4), data.data(), data.size());
        if (channel == kAudioPipe && !data.empty()) {
            switch (data[0]) {
            case 0: // initialise: the firmware answers with how many structures it has and where each one is
                dsp_audio_pipe_.clear();
                dsp_audio_pipe_.push_back(static_cast<std::uint8_t>(std::size(kStructures)));
                dsp_audio_pipe_.push_back(0);
                for (const std::uint16_t a : kStructures) {
                    dsp_audio_pipe_.push_back(static_cast<std::uint8_t>(a));
                    dsp_audio_pipe_.push_back(static_cast<std::uint8_t>(a >> 8));
                }
                dsp_running_ = true;
                next_audio_frame_ = ticks_ + kTicksPerSecond * 160 / 32728;
                break;
            case 1: // shut down
                dsp_audio_pipe_.clear();
                dsp_running_ = false;
                break;
            case 2: dsp_running_ = true; break;  // wake up
            case 3: dsp_running_ = false; break; // sleep
            default: break;
            }
            dsp_frame(); // every state change is answered with the semaphore
        }
        trace(format("dsp: pipe %u takes %u bytes (first 0x%02X)", channel, size, data.empty() ? 0 : data[0]));
        reply(id, {});
        return true;
    }
    case 0x000E:   // ReadPipe(channel, peer, size)
    case 0x0010: { // ReadPipeIfPossible
        const std::uint32_t channel = command(1);
        const std::uint32_t size = command(3) & 0xFFFF;
        const std::uint32_t destination = memory_.read32(current_->ctx.tls + 0x180 + 4); // the caller's static buffer 0
        std::uint32_t count = 0;
        if (channel == kAudioPipe) {
            count = std::min<std::uint32_t>(size, static_cast<std::uint32_t>(dsp_audio_pipe_.size()));
            if (count != 0 && destination != 0) {
                memory_.write(destination, dsp_audio_pipe_.data(), count);
            }
            dsp_audio_pipe_.erase(dsp_audio_pipe_.begin(), dsp_audio_pipe_.begin() + count);
        }
        memory_.write32(buffer, header(id, 2, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, count);
        memory_.write32(buffer + 12, static_buffer(count, 0));
        memory_.write32(buffer + 16, destination);
        trace(format("dsp: pipe %u gives %u of %u bytes", channel, count, size));
        return true;
    }
    case 0x000F: // GetPipeReadableSize(channel, peer)
        reply(id, {command(1) == kAudioPipe ? static_cast<std::uint32_t>(dsp_audio_pipe_.size()) : 0u});
        return true;
    case 0x0011: // LoadComponent(size, program mask, data mask, component) -> loaded
        memory_.write32(buffer, header(id, 2, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, 1);
        memory_.write32(buffer + 12, 0x100000 << 4 | 0xA);
        memory_.write32(buffer + 16, 0);
        trace("dsp: LoadComponent (the firmware runs high level)");
        return true;
    case 0x0012: // UnloadComponent
        dsp_running_ = false;
        reply(id, {});
        return true;
    case 0x0015: // RegisterInterruptEvents(interrupt, channel, event)
        if (command(4) != 0) {
            dsp_interrupt_events_.push_back(command(4));
        }
        reply(id, {});
        return true;
    case 0x0016: // GetSemaphoreEventHandle -> the event signalled each audio frame
        if (dsp_semaphore_event_ == 0) {
            dsp_semaphore_event_ = new_handle(Object::Type::Event, "dsp semaphore");
        }
        memory_.write32(buffer, header(id, 1, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, copy_handles(1));
        memory_.write32(buffer + 12, dsp_semaphore_event_);
        return true;
    case 0x0017: // SetSemaphoreMask(mask)
        dsp_mask_ = command(1);
        reply(id, {});
        return true;
    default:
        return false;
    }
}

} // namespace mhf::ctr
