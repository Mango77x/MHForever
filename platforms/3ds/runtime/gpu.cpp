// gsp::Gpu and the GPU's memory side (docs/15-mh4u-plan.md, M2): the shared block where the title queues GX commands
// and reads the interrupts GSP relays, memory fills, copies and display transfers into the screens' framebuffers,
// and the screens' vertical blanks at 60 Hz. 3D command lists go to the PICA200 (platforms/3ds/gpu).

#include "process.hpp"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <vector>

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

// The GSP shared block: an interrupt queue per client at 0x40 each, the framebuffer records at 0x200 (0x80 per
// client, 0x40 per screen), and the GX command ring at 0x800 (0x200 per client).
constexpr std::uint32_t kInterruptQueue = 0x40;
constexpr std::uint32_t kFramebufferInfo = 0x200;
constexpr std::uint32_t kCommandRing = 0x800;
constexpr std::uint32_t kLinearHeapSize = 0x08000000;
// 60 refreshes a second; the 3DS's is 59.83 Hz.
constexpr std::uint64_t kTicksPerFrame = kTicksPerSecond * 100 / 5983;
constexpr std::uint32_t kInterruptPdc0 = 2;
constexpr std::uint32_t kInterruptPdc1 = 3;
constexpr std::uint32_t kInterruptPpf = 4;
constexpr std::uint32_t kInterruptP3d = 5;
constexpr std::uint32_t kInterruptDma = 6;

// The GPU stores pictures in 8 x 8 tiles, each in Morton (Z) order.
std::uint32_t morton_offset(std::uint32_t x, std::uint32_t y, std::uint32_t bytes_per_pixel) {
    static constexpr std::uint32_t xs[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
    static constexpr std::uint32_t ys[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
    return (xs[x % 8] + ys[y % 8] + (x & ~7u) * 8) * bytes_per_pixel;
}

std::uint32_t bytes_per_pixel(std::uint32_t format) { return format == 0 ? 4 : format == 1 ? 3 : 2; }

struct Rgba {
    std::uint8_t r, g, b, a;
};

Rgba decode(const std::uint8_t* p, std::uint32_t format) {
    const auto five = [](std::uint32_t v) { return static_cast<std::uint8_t>(v << 3 | v >> 2); };
    switch (format) {
    case 0: return {p[3], p[2], p[1], p[0]}; // RGBA8, stored ABGR
    case 1: return {p[2], p[1], p[0], 255};  // RGB8, stored BGR
    case 2: {                                // RGB565
        const std::uint32_t v = p[0] | p[1] << 8;
        return {five(v >> 11), static_cast<std::uint8_t>((v >> 5 & 63) << 2 | (v >> 5 & 63) >> 4), five(v & 31), 255};
    }
    case 3: { // RGB5A1
        const std::uint32_t v = p[0] | p[1] << 8;
        return {five(v >> 11), five(v >> 6 & 31), five(v >> 1 & 31), static_cast<std::uint8_t>((v & 1) * 255)};
    }
    default: { // RGBA4
        const std::uint32_t v = p[0] | p[1] << 8;
        return {static_cast<std::uint8_t>((v >> 12) * 17), static_cast<std::uint8_t>((v >> 8 & 15) * 17),
                static_cast<std::uint8_t>((v >> 4 & 15) * 17), static_cast<std::uint8_t>((v & 15) * 17)};
    }
    }
}

void encode(std::uint8_t* p, std::uint32_t format, Rgba c) {
    switch (format) {
    case 0: p[0] = c.a; p[1] = c.b; p[2] = c.g; p[3] = c.r; return;
    case 1: p[0] = c.b; p[1] = c.g; p[2] = c.r; return;
    case 2: {
        const std::uint32_t v = (c.r >> 3) << 11 | (c.g >> 2) << 5 | c.b >> 3;
        p[0] = static_cast<std::uint8_t>(v);
        p[1] = static_cast<std::uint8_t>(v >> 8);
        return;
    }
    case 3: {
        const std::uint32_t v = (c.r >> 3) << 11 | (c.g >> 3) << 6 | (c.b >> 3) << 1 | (c.a >> 7);
        p[0] = static_cast<std::uint8_t>(v);
        p[1] = static_cast<std::uint8_t>(v >> 8);
        return;
    }
    default: {
        const std::uint32_t v = (c.r >> 4) << 12 | (c.g >> 4) << 8 | (c.b >> 4) << 4 | c.a >> 4;
        p[0] = static_cast<std::uint8_t>(v);
        p[1] = static_cast<std::uint8_t>(v >> 8);
        return;
    }
    }
}

} // namespace

std::uint32_t Process::to_physical(std::uint32_t address) const {
    if (address >= layout::kVram && address - layout::kVram < layout::kVramSize) {
        return layout::kVramPhysical + (address - layout::kVram);
    }
    if (address >= linear_base_ && address - linear_base_ < kLinearHeapSize) {
        return layout::kFcramPhysical + (address - linear_base_);
    }
    return address;
}

std::uint32_t Process::to_virtual(std::uint32_t physical) const {
    if (physical >= layout::kFcramPhysical && physical - layout::kFcramPhysical < kLinearHeapSize) {
        return linear_base_ + (physical - layout::kFcramPhysical);
    }
    if (physical >= layout::kVramPhysical && physical - layout::kVramPhysical < layout::kVramSize) {
        return layout::kVram + (physical - layout::kVramPhysical);
    }
    return physical;
}

void Process::gsp_interrupt(std::uint32_t interrupt) {
    const Object* block = object(gsp_block_);
    if (block == nullptr || block->address == 0) {
        return;
    }
    const std::uint32_t queue = block->address + gsp_slot_ * kInterruptQueue;
    const std::uint32_t index = memory_.read8(queue);
    const std::uint32_t count = memory_.read8(queue + 1);
    if (count >= 0x34) {
        memory_.write8(queue + 2, 1); // the queue is full: the error flag, and the interrupt is dropped
        return;
    }
    memory_.write8(queue + 0xC + (index + count) % 0x34, static_cast<std::uint8_t>(interrupt));
    memory_.write8(queue + 1, static_cast<std::uint8_t>(count + 1));
    if (Object* event = object(gsp_event_)) {
        event->value = 1;
    }
}


void Process::vblank() {
    ++frames_;
    const bool shown = frames_ % show_every_ == 0;
    // The screens take the pictures the title queued in the framebuffer records, and say so by clearing the flag.
    if (const Object* block = object(gsp_block_); shown && block != nullptr && block->address != 0) {
        for (std::uint32_t screen = 0; screen < 2; ++screen) {
            const std::uint32_t record = block->address + kFramebufferInfo + gsp_slot_ * 0x80 + screen * 0x40;
            const std::uint32_t head = memory_.read32(record);
            if ((head >> 8 & 0xFF) == 0) {
                continue;
            }
            const std::uint32_t entry = record + 4 + (head & 0xFF) * 0x1C;
            framebuffers_[screen] = {memory_.read32(entry + 4), memory_.read32(entry + 0xC), memory_.read32(entry + 0x10) & 7};
            trace(format("gsp: screen %u shows 0x%08X, stride %u, format %u", screen, framebuffers_[screen].address, framebuffers_[screen].stride,
                         framebuffers_[screen].format));
            memory_.write32(record, head & 0xFF);
        }
    }
    if (shown) {
        gsp_interrupt(kInterruptPdc0);
        gsp_interrupt(kInterruptPdc1);
    }
    hid_update();
    if (on_frame) {
        on_frame(frames_);
    }
}

void Process::memory_fill(std::uint32_t start, std::uint32_t end, std::uint32_t value, std::uint32_t control) {
    const std::uint32_t width = (control & 0x300) == 0 ? 2 : (control & 0x300) == 0x100 ? 3 : 4;
    // A stretch of whole values, written again and again: buffers are a megabyte, and most are cleared every frame.
    std::array<std::uint8_t, 3072> bytes;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<std::uint8_t>(value >> (8 * (i % width)));
    }
    for (std::uint32_t at = start; at < end;) {
        const std::uint32_t size = std::min<std::uint32_t>(end - at, static_cast<std::uint32_t>(bytes.size()));
        memory_.write(at, bytes.data(), size);
        at += size;
    }
    pica_.filled(to_physical(start), end - start, value, width);
}

void Process::display_transfer(std::uint32_t from, std::uint32_t to, std::uint32_t input_size,
                               std::uint32_t output_size, std::uint32_t flags) {
    const std::uint32_t in_width = input_size & 0xFFFF;
    const std::uint32_t in_height = input_size >> 16;
    const std::uint32_t out_width = output_size & 0xFFFF;
    const std::uint32_t out_height = output_size >> 16;
    if (pica_.transfer({to_physical(from), to_physical(to), in_width, in_height, out_width, out_height, flags})) {
        return;
    }
    const bool flip = (flags & 1) != 0;
    const bool linear_to_tiled = (flags & 2) != 0;
    const std::uint32_t in_format = flags >> 8 & 7;
    const std::uint32_t out_format = flags >> 12 & 7;
    const std::uint32_t scale = flags >> 24 & 3; // 1 halves the width, 2 halves both
    const std::uint32_t in_bpp = bytes_per_pixel(in_format);
    const std::uint32_t out_bpp = bytes_per_pixel(out_format);

    std::vector<std::uint8_t> in(static_cast<std::size_t>(in_width) * in_height * in_bpp);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(out_width) * out_height * out_bpp);
    pica_.flush(to_physical(from), static_cast<std::uint32_t>(in.size()));
    memory_.read(from, in.data(), in.size());
    for (std::uint32_t y = 0; y < out_height; ++y) {
        for (std::uint32_t x = 0; x < out_width; ++x) {
            const std::uint32_t in_x = scale != 0 ? x * 2 : x;
            const std::uint32_t in_y = scale == 2 ? y * 2 : y;
            const std::uint32_t out_y = flip ? out_height - 1 - y : y;
            std::size_t in_at = 0;
            std::size_t out_at = 0;
            if (linear_to_tiled) {
                in_at = (static_cast<std::size_t>(in_y) * in_width + in_x) * in_bpp;
                out_at = morton_offset(x, out_y, out_bpp) + static_cast<std::size_t>(out_y & ~7u) * out_width * out_bpp;
            } else {
                in_at = morton_offset(in_x, in_y, in_bpp) + static_cast<std::size_t>(in_y & ~7u) * in_width * in_bpp;
                out_at = (static_cast<std::size_t>(out_y) * out_width + x) * out_bpp;
            }
            if (in_at + in_bpp > in.size() || out_at + out_bpp > out.size()) {
                continue;
            }
            Rgba c = decode(in.data() + in_at, in_format);
            if (scale != 0) { // the average of the pixels it shrinks
                const auto at = [&](std::uint32_t dx, std::uint32_t dy) {
                    const std::uint32_t sx = std::min(in_x + dx, in_width - 1);
                    const std::uint32_t sy = std::min(in_y + dy, in_height - 1);
                    const std::size_t a = linear_to_tiled ? (static_cast<std::size_t>(sy) * in_width + sx) * in_bpp
                                                          : morton_offset(sx, sy, in_bpp) + static_cast<std::size_t>(sy & ~7u) * in_width * in_bpp;
                    return decode(in.data() + a, in_format);
                };
                const Rgba b = at(1, 0);
                const Rgba d = scale == 2 ? at(0, 1) : c;
                const Rgba e = scale == 2 ? at(1, 1) : b;
                c = {static_cast<std::uint8_t>((c.r + b.r + d.r + e.r) / 4), static_cast<std::uint8_t>((c.g + b.g + d.g + e.g) / 4),
                     static_cast<std::uint8_t>((c.b + b.b + d.b + e.b) / 4), static_cast<std::uint8_t>((c.a + b.a + d.a + e.a) / 4)};
            }
            encode(out.data() + out_at, out_format, c);
        }
    }
    memory_.write(to, out.data(), out.size());
    pica_.invalidate(to_physical(to), static_cast<std::uint32_t>(out.size()));
}

void Process::texture_copy(std::uint32_t from, std::uint32_t to, std::uint32_t size, std::uint32_t input_gap,
                           std::uint32_t output_gap) {
    // Lines of `width` bytes, each followed by a gap, both counted in 16-byte units in the low and high halves.
    const std::uint32_t in_width = (input_gap & 0xFFFF) * 16;
    const std::uint32_t in_skip = (input_gap >> 16) * 16;
    const std::uint32_t out_width = (output_gap & 0xFFFF) * 16;
    const std::uint32_t out_skip = (output_gap >> 16) * 16;
    std::uint32_t done = 0;
    std::uint32_t in_at = from;
    std::uint32_t out_at = to;
    std::uint32_t in_left = in_width;
    std::uint32_t out_left = out_width;
    const std::uint32_t total = size & ~15u;
    const std::uint32_t in_span = in_width == 0 ? total : total / in_width * (in_width + in_skip) + in_width;
    const std::uint32_t out_span = out_width == 0 ? total : total / out_width * (out_width + out_skip) + out_width;
    pica_.flush(to_physical(from), in_span);
    while (done < total) {
        const std::uint32_t chunk = std::min({in_left == 0 ? total : in_left, out_left == 0 ? total : out_left, total - done});
        std::vector<std::uint8_t> bytes(chunk);
        memory_.read(in_at, bytes.data(), chunk);
        memory_.write(out_at, bytes.data(), chunk);
        done += chunk;
        in_at += chunk;
        out_at += chunk;
        if (in_width != 0 && (in_left -= chunk) == 0) {
            in_at += in_skip;
            in_left = in_width;
        }
        if (out_width != 0 && (out_left -= chunk) == 0) {
            out_at += out_skip;
            out_left = out_width;
        }
    }
    pica_.invalidate(to_physical(to), out_span);
}

void Process::gsp_command(std::uint32_t id, const std::uint32_t* d) {
    switch (id) {
    case 0x00: { // RequestDma(source, destination, size)
        std::vector<std::uint8_t> bytes(d[2]);
        pica_.flush(to_physical(d[0]), d[2]);
        memory_.read(d[0], bytes.data(), bytes.size());
        memory_.write(d[1], bytes.data(), bytes.size());
        pica_.invalidate(to_physical(d[1]), d[2]);
        gsp_interrupt(kInterruptDma);
        return;
    }
    case 0x01: // ProcessCommandList(address, size, ...)
        ++command_lists_;
        pica_.run_list(to_physical(d[0] & ~7u), d[1] & ~3u);
        gsp_interrupt(kInterruptP3d);
        return;
    case 0x02: // MemoryFill(start0, value0, end0, start1, value1, end1, controls)
        for (std::uint32_t bank = 0; bank < 2; ++bank) {
            const std::uint32_t start = d[bank * 3];
            const std::uint32_t end = d[bank * 3 + 2];
            if (start != 0 && end > start) {
                memory_fill(to_virtual(to_physical(start)), to_virtual(to_physical(start)) + (end - start), d[bank * 3 + 1],
                            d[6] >> (bank * 16));
                gsp_interrupt(bank);
            }
        }
        return;
    case 0x03: // DisplayTransfer(input, output, input size, output size, flags)
        display_transfer(to_virtual(to_physical(d[0])), to_virtual(to_physical(d[1])), d[2], d[3], d[4]);
        gsp_interrupt(kInterruptPpf);
        return;
    case 0x04: // TextureCopy(input, output, size, input gap, output gap, flags)
        texture_copy(to_virtual(to_physical(d[0])), to_virtual(to_physical(d[1])), d[2], d[3], d[4]);
        gsp_interrupt(kInterruptPpf);
        return;
    case 0x05: // FlushCacheRegions(address, size, three times): memory is coherent here
        for (std::uint32_t i = 0; i < 6; i += 2) {
            if (d[i + 1] != 0) pica_.written(to_physical(d[i]), d[i + 1]);
        }
        return;
    default:
        trace(format("gsp: GX command 0x%02X not written", id));
        return;
    }
}

void Process::gsp_run_queue() {
    const Object* block = object(gsp_block_);
    if (block == nullptr || block->address == 0) {
        return;
    }
    const std::uint32_t ring = block->address + kCommandRing + gsp_slot_ * 0x200;
    for (;;) {
        const std::uint32_t control = memory_.read32(ring);
        const std::uint32_t index = control & 0xFF;
        const std::uint32_t count = control >> 8 & 0xFF;
        if (count == 0) {
            return;
        }
        const std::uint32_t entry = ring + 0x20 + (index % 15) * 0x20;
        std::uint32_t data[7];
        for (std::uint32_t i = 0; i < 7; ++i) {
            data[i] = memory_.read32(entry + 4 + i * 4);
        }
        const std::uint32_t id = memory_.read32(entry) & 0xFF;
        memory_.write32(ring, ((index + 1) % 15) | (count - 1) << 8 | (control & 0xFFFF0000));
        gsp_command(id, data);
    }
}

bool Process::handle_gsp(std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    switch (id) {
    case 0x0001:   // WriteHWRegs(offset, size, data)
    case 0x0002:   // WriteHWRegsWithMask
    case 0x0003: { // WriteHWRegRepeat
        trace(format("gsp: write GPU registers 0x%X, %u bytes", command(1), command(2)));
        reply(id, {});
        return true;
    }
    case 0x0004: { // ReadHWRegs(offset, size) -> zeroes, into the caller's buffer
        const std::uint32_t size = std::min<std::uint32_t>(command(2), 0x80);
        std::vector<std::uint8_t> zeroes(size, 0);
        memory_.write(memory_.read32(current_->ctx.tls + 0x180 + 4), zeroes.data(), zeroes.size());
        reply(id, {});
        return true;
    }
    case 0x0005: { // SetBufferSwap(screen, info)
        const std::uint32_t screen = command(1) & 1;
        framebuffers_[screen] = {command(3), command(5), command(6) & 7};
        if (screen == 0) ++counters_.swaps;
        reply(id, {});
        return true;
    }
    case 0x0006: // SetCommandList(address, size)
        ++command_lists_;
        pica_.run_list(to_physical(command(1) & ~7u), command(2) & ~3u);
        gsp_interrupt(kInterruptP3d);
        reply(id, {});
        return true;
    case 0x0008: // FlushDataCache(address, size)
    case 0x001F: // StoreDataCache, the same
        pica_.written(to_physical(command(1)), command(2));
        reply(id, {});
        return true;
    case 0x0009: // InvalidateDataCache
    case 0x000A: // RegisterInterruptEvents
    case 0x000B: // SetLcdForceBlack
    case 0x0010: // SetAxiConfigQoSMode
    case 0x0011: // SetPerfLogMode
    case 0x0014: // UnregisterInterruptRelayQueue
    case 0x0015: // TryAcquireRight
    case 0x0016: // AcquireRight
    case 0x0017: // ReleaseRight
    case 0x0019: // SaveVramSysArea
    case 0x001A: // RestoreVramSysArea
    case 0x001B: // ResetGpuCore
    case 0x001C: // SetLedForceOff
    case 0x001E: // SetInternalPriorities
        reply(id, {});
        return true;
    case 0x000C: // TriggerCmdReqQueue: run what the title queued in the shared block
        gsp_run_queue();
        reply(id, {});
        return true;
    case 0x0012: // GetPerfLog
        reply(id, {0});
        return true;
    case 0x0013: { // RegisterInterruptRelayQueue(flags, event) -> slot and the shared block
        gsp_event_ = command(3);
        if (gsp_block_ == 0) {
            gsp_block_ = service_block("shared gsp", 0x1000);
        }
        memory_.write32(buffer, header(id, 2, 2));
        memory_.write32(buffer + 4, 0x2A07); // success, and the GPU was already set up: the title skips its own
        memory_.write32(buffer + 8, gsp_slot_);
        memory_.write32(buffer + 12, copy_handles(1));
        memory_.write32(buffer + 16, gsp_block_);
        trace(format("gsp: RegisterInterruptRelayQueue -> slot %u, block 0x%X", gsp_slot_, gsp_block_));
        return true;
    }
    case 0x0018: // ImportDisplayCaptureInfo -> both screens' framebuffers
        memory_.write32(buffer, header(id, 9, 0));
        memory_.write32(buffer + 4, 0);
        for (std::uint32_t screen = 0; screen < 2; ++screen) {
            const Framebuffer& f = framebuffers_[screen];
            memory_.write32(buffer + 8 + screen * 16, f.address);
            memory_.write32(buffer + 12 + screen * 16, f.address);
            memory_.write32(buffer + 16 + screen * 16, f.format);
            memory_.write32(buffer + 20 + screen * 16, f.stride);
        }
        return true;
    default:
        return false;
    }
}

std::vector<std::uint8_t> Process::screen_rgb(int screen, int& width, int& height) {
    // A framebuffer is stored turned a quarter: 240 pixels across each of its rows, the screen's columns from left
    // to right, and the bottom of the screen first in each.
    const Framebuffer& f = framebuffers_[screen];
    width = screen == 0 ? 400 : 320;
    height = 240;
    std::vector<std::uint8_t> rgb;
    if (f.address == 0) {
        return rgb;
    }
    const std::uint32_t bpp = bytes_per_pixel(f.format);
    const std::uint32_t stride = f.stride != 0 ? f.stride : 240 * bpp;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(stride) * width);
    try {
        memory_.read(f.address, raw.data(), raw.size());
    } catch (const GuestFault&) {
        return rgb;
    }
    rgb.resize(static_cast<std::size_t>(width) * height * 3);
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y) {
            const Rgba c = decode(raw.data() + static_cast<std::size_t>(x) * stride + static_cast<std::size_t>(height - 1 - y) * bpp, f.format);
            std::uint8_t* p = rgb.data() + (static_cast<std::size_t>(y) * width + x) * 3;
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
        }
    }
    return rgb;
}

} // namespace mhf::ctr
