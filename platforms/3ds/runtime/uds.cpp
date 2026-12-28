// nwm::UDS: local wireless between nearby consoles, with nobody in range. A title can look for networks, which finds
// none, and open one of its own, which nobody joins, so a hall for several hunters works for one.

#include "process.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kNoNetwork = 0xC8A113EA; // the answer when a network the title joins is not there

enum Status : std::uint32_t { kNotConnected = 3, kHost = 6 };

constexpr std::uint32_t header(std::uint16_t id, std::uint32_t normal, std::uint32_t translate) {
    return static_cast<std::uint32_t>(id) << 16 | normal << 6 | translate;
}

} // namespace

void Process::uds_changed() {
    if (Object* event = object(uds_.event)) event->value = 1;
}

bool Process::handle_uds(std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    const auto reply_with_event = [&](std::uint32_t handle) {
        memory_.write32(buffer, header(id, 1, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, 0); // a copy
        memory_.write32(buffer + 12, handle);
    };
    switch (id) {
    case 0x001B: // InitializeWithVersion(block size, this console's node (10 words), version, block) -> status event
        for (std::uint32_t i = 0; i < uds_.node.size(); ++i) {
            uds_.node[i] = command(2 + i);
        }
        uds_.host = false;
        trace("uds: ready, with nobody in range");
        reply_with_event(service_event(uds_.event, "uds status"));
        return true;
    case 0x0003: // Shutdown
        uds_.host = false;
        trace("uds: shut down");
        reply(id, {});
        return true;
    case 0x000B: { // GetConnectionStatus -> 48 bytes
        std::array<std::uint32_t, 12> s{};
        s[0] = uds_.host ? kHost : kNotConnected;
        if (uds_.host) {
            s[2] = 1u | (uds_.joined ? 1u << 16 : 0); // this node, and the nodes that changed since the last time
            s[3] = 1;                                 // the first of 16 node ids
            s[11] = 1u | uds_.most << 8 | 1u << 16;   // one node, of at most so many, and the bits of those there
            uds_.joined = false;
        }
        memory_.write32(buffer, header(id, 13, 0));
        memory_.write32(buffer + 4, 0);
        for (std::uint32_t i = 0; i < s.size(); ++i) {
            memory_.write32(buffer + 8 + i * 4, s[i]);
        }
        return true;
    }
    case 0x000D: { // GetNodeInformation(node) -> 40 bytes
        if (!uds_.host || (command(1) & 0xFFFF) != 1) {
            reply_error(id, kNoNetwork);
            return true;
        }
        memory_.write32(buffer, header(id, 11, 0));
        memory_.write32(buffer + 4, 0);
        for (std::uint32_t i = 0; i < uds_.node.size(); ++i) {
            memory_.write32(buffer + 8 + i * 4, i == 9 ? (uds_.node[i] & 0xFFFF0000u) | 1 : uds_.node[i]);
        }
        return true;
    }
    case 0x000F: { // RecvBeaconBroadcastData(size, what to look for (15 words), event, buffer): no network answers
        const std::uint32_t size = command(1);
        const std::uint32_t out = command(20);
        if (size >= 12) {
            memory_.write32(out, size);
            memory_.write32(out + 4, 12); // this header alone
            memory_.write32(out + 8, 0);
        }
        if (Object* event = object(command(18))) event->value = 1;
        const std::uint32_t descriptor = command(19);
        memory_.write32(buffer, header(id, 1, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, descriptor);
        memory_.write32(buffer + 12, out);
        return true;
    }
    case 0x001D: { // BeginHostingNetwork(passphrase size, network, passphrase)
        std::uint8_t most = 0;
        memory_.read(command(3) + 0x1D, &most, 1);
        uds_.most = std::clamp<std::uint32_t>(most, 1, 16);
        uds_.host = uds_.joined = true;
        trace("uds: opens a network");
        uds_changed();
        reply(id, {});
        return true;
    }
    case 0x0008: // DestroyNetwork
    case 0x000A: // DisconnectNetwork
        uds_.host = false;
        uds_changed();
        reply(id, {});
        return true;
    case 0x0009: // ConnectToNetwork, the older request
    case 0x001E: // ConnectToNetwork
        reply_error(id, kNoNetwork);
        return true;
    case 0x0011: // GetApplicationData(size, buffer) -> its size
        reply(id, {0});
        return true;
    case 0x0012: { // Bind(bind id, receive buffer's size, channel, node) -> an event for what arrives
        std::uint32_t& event = uds_.received[command(1)];
        reply_with_event(service_event(event, "uds received"));
        return true;
    }
    case 0x0014: // PullPacket(bind id, size, size) -> size, sender: nothing came
        reply(id, {0, 0});
        return true;
    case 0x001A: // GetChannel
        reply(id, {uds_.host ? 1u : 0u});
        return true;
    case 0x0002: // Scrap
    case 0x0005: // EjectClient
    case 0x0006: // EjectSpectator
    case 0x0007: // UpdateNetworkAttribute
    case 0x0010: // SetApplicationData
    case 0x0013: // Unbind
    case 0x0015: // SetMaxSendDelay
    case 0x0017: // SendTo: there is nobody to hear it
    case 0x0020: // Flush
    case 0x0021: // SetProbeResponseParam
        reply(id, {});
        return true;
    default:
        return false;
    }
}

} // namespace mhf::ctr
