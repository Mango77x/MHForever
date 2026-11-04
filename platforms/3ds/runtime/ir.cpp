// ir:USER (docs/15-mh4u-plan.md, M3): the infrared link titles look for the Circle Pad Pro over. A title asking for one
// finds one, the controller's right stick standing in for its stick. Requests are answered at once, and reports go in
// packets to the receive buffer of the block the title shares, as often as it asks.

#include "process.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace mhf::ctr {

namespace {

// Where the shared block keeps the link's state.
constexpr std::uint32_t kConnectionStatus = 0x08;
constexpr std::uint32_t kTryingToConnect = 0x09;
constexpr std::uint32_t kConnectionRole = 0x0A;
constexpr std::uint32_t kMachineId = 0x0B;
constexpr std::uint32_t kConnected = 0x0C;
constexpr std::uint32_t kNetworkId = 0x0D;
constexpr std::uint32_t kInitialized = 0x0E;
constexpr std::uint32_t kHeaderSize = 0x20;
constexpr std::uint32_t kReceiveInfo = 0x10;
constexpr std::uint32_t kReceiveBuffer = 0x20;

constexpr std::uint32_t kCirclePadPro = 1;
constexpr std::uint8_t kStatusConnected = 2;
constexpr std::uint8_t kRole = 2;
constexpr std::uint32_t kNotConnected = 0xC8A1000D;

constexpr std::uint8_t kReadInput = 1;
constexpr std::uint8_t kReadCalibration = 2;
constexpr std::uint8_t kInput = 0x10;
constexpr std::uint8_t kCalibration = 0x11;

constexpr float kCalibrationScale = 0.625f;
constexpr float kStickCenter = 2048;
constexpr float kStickReach = 0x9C * 8 / kCalibrationScale;

constexpr std::uint32_t header(std::uint16_t id, std::uint32_t normal, std::uint32_t translate) {
    return static_cast<std::uint32_t>(id) << 16 | normal << 6 | translate;
}

std::uint8_t crc8(const std::uint8_t* bytes, std::size_t size) {
    std::uint8_t crc = 0;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<std::uint8_t>((crc & 0x80) != 0 ? crc << 1 ^ 0x07 : crc << 1);
        }
    }
    return crc;
}

} // namespace

void Process::ir_write(const void* bytes, std::uint32_t size, std::uint32_t offset) {
    const Object* block = object(ir_.block);
    if (block != nullptr && offset + size <= block->size) {
        memory_.write(block->address + offset, bytes, size);
    }
}

void Process::ir_write8(std::uint8_t value, std::uint32_t offset) { ir_write(&value, 1, offset); }

void Process::ir_signal(std::size_t event) {
    if (Object* o = object(ir_.events[event])) {
        o->value = 1;
    }
}

void Process::ir_receive_info() {
    if (!ir_.shared) {
        return;
    }
    const std::uint32_t info[4] = {ir_.begin, ir_.end, ir_.count, 0};
    ir_write(info, sizeof info, kReceiveInfo);
}

void Process::ir_receive(const std::vector<std::uint8_t>& payload) {
    const Object* block = object(ir_.block);
    if (!ir_.shared || block == nullptr || ir_.slots == 0 || ir_.count >= ir_.slots) {
        return;
    }
    std::vector<std::uint8_t> packet = {0xA5, memory_.read8(block->address + kNetworkId)};
    if (payload.size() < 0x40) { // the size in a byte below 0x40, in two past it
        packet.push_back(static_cast<std::uint8_t>(payload.size()));
    } else {
        packet.push_back(static_cast<std::uint8_t>(0x40 | payload.size() >> 8));
        packet.push_back(static_cast<std::uint8_t>(payload.size()));
    }
    packet.insert(packet.end(), payload.begin(), payload.end());
    packet.push_back(crc8(packet.data(), packet.size()));

    const std::uint32_t table = ir_.slots * 8;
    const std::uint32_t room = ir_.size > table ? ir_.size - table : 0;
    const auto length = static_cast<std::uint32_t>(packet.size());
    if (length > room) {
        return;
    }
    std::uint32_t offset = 0; // after the last packet, in the circle the bytes go round
    if (ir_.count != 0) {
        const std::uint32_t base = block->address + kReceiveBuffer;
        const std::uint32_t last = (ir_.end + ir_.slots - 1) % ir_.slots;
        offset = (memory_.read32(base + last * 8) + memory_.read32(base + last * 8 + 4)) % room;
        const std::uint32_t first = memory_.read32(base + ir_.begin * 8);
        if (length > (first + room - offset) % room) {
            return;
        }
    }
    for (std::uint32_t i = 0; i < length; ++i) {
        ir_write8(packet[i], kReceiveBuffer + table + (offset + i) % room);
    }
    const std::uint32_t entry[2] = {offset, length};
    ir_write(entry, sizeof entry, kReceiveBuffer + ir_.end * 8);
    ir_.end = (ir_.end + 1) % ir_.slots;
    ++ir_.count;
    ir_receive_info();
    ir_signal(0);
}

void Process::ir_report() {
    while (ir_.connected && ir_.period != 0 && ticks_ >= ir_.next_report) {
        ir_.next_report += ir_.period * ((ticks_ - ir_.next_report) / ir_.period + 1); // one report however many went by
        const auto axis = [](float v) {
            return static_cast<std::uint32_t>(std::clamp(std::round(kStickCenter + std::clamp(v, -1.0f, 1.0f) * kStickReach), 0.0f, 4095.0f));
        };
        const std::uint32_t stick = axis(input.c_stick_x) | axis(input.c_stick_y) << 12;
        // A full battery, and the buttons low when pressed: ZL, ZR and the Pro's own R.
        const auto buttons = static_cast<std::uint8_t>(0x1F | 1u << 7 | (input.zl ? 0 : 1u << 5) | (input.zr ? 0 : 1u << 6));
        ir_receive({kInput, static_cast<std::uint8_t>(stick), static_cast<std::uint8_t>(stick >> 8), static_cast<std::uint8_t>(stick >> 16), buttons, 0});
    }
}

bool Process::handle_ir(std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    switch (id) {
    case 0x0001:   // InitializeIrNop(sizes, block)
    case 0x0018: { // InitializeIrNopShared(sizes and counts, baud rate, block): the receive buffer's state is in the block
        const std::uint32_t normal = command(0) >> 6 & 0x3F;
        ir_.block = command(normal + 2);
        ir_.connected = false;
        ir_.period = 0;
        ir_.shared = id == 0x0018;
        ir_.size = ir_.shared ? command(2) : 0;
        ir_.slots = ir_.shared ? command(3) : 0;
        ir_.begin = ir_.end = ir_.count = 0;
        const std::vector<std::uint8_t> zeroes(kHeaderSize, 0);
        ir_write(zeroes.data(), kHeaderSize, 0);
        ir_write8(1, kInitialized);
        trace("ir:Initialize");
        reply(id, {});
        return true;
    }
    case 0x0002: // FinalizeIrNop
        ir_ = Ir{.events = ir_.events};
        reply(id, {});
        return true;
    case 0x0003: // ClearReceiveBuffer
        ir_.begin = ir_.end = ir_.count = 0;
        ir_receive_info();
        reply(id, {});
        return true;
    case 0x0004: // ClearSendBuffer: nothing waits to be sent
        reply(id, {});
        return true;
    case 0x0005: case 0x0006: case 0x0007: case 0x0008: case 0x0009: { // Wait, Require, Auto, Any connection; Disconnect
        const bool pro = id == 0x0006 && (command(1) & 0xFF) == kCirclePadPro && ir_.shared;
        ir_.connected = pro;
        ir_.period = 0;
        ir_write8(pro ? kStatusConnected : 0, kConnectionStatus);
        ir_write8(0, kTryingToConnect);
        ir_write8(pro ? kRole : 0, kConnectionRole);
        ir_write8(pro ? 1 : 0, kConnected);
        ir_signal(2);
        trace(pro ? "ir: a Circle Pad Pro is connected" : "ir: nothing is connected");
        reply(id, {});
        return true;
    }
    case 0x000A: case 0x000B: case 0x000C: { // the receive, send and connection status events
        const std::size_t which = static_cast<std::size_t>(id) - 0x000A;
        if (ir_.events[which] == 0) {
            ir_.events[which] = new_handle(Object::Type::Event, "ir event");
        }
        memory_.write32(buffer, header(id, 1, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, 0);
        memory_.write32(buffer + 12, ir_.events[which]);
        return true;
    }
    case 0x000D: case 0x000E: { // SendIrNop, SendIrNopLarge(size, data): a request for the Circle Pad Pro
        if (!ir_.connected) {
            reply_error(id, kNotConnected);
            return true;
        }
        std::vector<std::uint8_t> request(std::min<std::uint32_t>(command(1), 0x1000));
        memory_.read(command(3), request.data(), request.size());
        if (request.size() >= 2 && request[0] == kReadInput) { // reports from now on at that period, zero stops them
            ir_.period = static_cast<std::uint64_t>(request[1]) * kTicksPerSecond / 1000;
            ir_.next_report = ticks_ + ir_.period;
        } else if (request.size() >= 6 && request[0] == kReadCalibration) {
            const std::uint32_t offset = request[2] | request[3] << 8;
            const std::uint32_t size = request[4] | request[5] << 8;
            std::array<std::uint8_t, 0x40> data{};
            for (std::size_t set = 0; set < 0x40; set += 0x10) { // the center, two 12-bit fields, and the scale
                const std::uint32_t center = 0x800u | 0x800u << 12;
                std::memcpy(&data[set + 1], &center, 3);
                std::memcpy(&data[set + 4], &kCalibrationScale, 4);
                std::memcpy(&data[set + 8], &kCalibrationScale, 4);
                std::fill_n(&data[set + 12], 3, std::uint8_t{0xFF});
                data[set + 15] = crc8(&data[set], 15);
            }
            const std::uint32_t start = offset & ~0xFu;
            const std::uint32_t length = size & ~0xFu;
            if (start + length <= data.size()) {
                std::vector<std::uint8_t> response = {kCalibration, request[2], request[3], request[4], request[5]};
                response.insert(response.end(), data.begin() + start, data.begin() + start + length);
                ir_receive(response);
            }
        }
        ir_signal(1);
        reply(id, {});
        return true;
    }
    case 0x0011: case 0x0012: case 0x0014: // the latest errors, and whether it is trying to connect
        reply(id, {0});
        return true;
    case 0x0013: // GetConnectionStatus
        reply(id, {ir_.connected ? kStatusConnected : 0u});
        return true;
    case 0x0015: case 0x0016: // the buffers' free and used sizes
        reply(id, {0, 0});
        return true;
    case 0x0017: // GetConnectionRole
        reply(id, {ir_.connected ? kRole : 0u});
        return true;
    case 0x0019: { // ReleaseReceivedData(count): the title is done with the oldest packets
        const std::uint32_t count = std::min(command(1), ir_.count);
        ir_.count -= count;
        ir_.begin = (ir_.begin + count) % std::max(ir_.slots, 1u);
        ir_receive_info();
        reply(id, {});
        return true;
    }
    case 0x001A: // SetOwnMachineId(id)
        ir_write8(static_cast<std::uint8_t>(command(1)), kMachineId);
        reply(id, {});
        return true;
    default:
        return false;
    }
}

} // namespace mhf::ctr
