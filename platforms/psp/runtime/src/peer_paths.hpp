#pragma once

#include "adhocctl.hpp"
#include <memory>
#include <span>

namespace rtc {
class PeerConnection;
class DataChannel;
}
namespace mhf::psp::adhoc {

struct PathQuality {
    Mac mac{};
    int relay_ms = -1, direct_ms = -1, gap_ms = -1;
    bool direct_ready = false;
    unsigned direct_streams = 0, relay_streams = 0;
};

// One guest PTP connection, ordered and reliable. Credit follows guest reads.
class PeerStream {
public:
    PeerStream(std::shared_ptr<rtc::PeerConnection>, std::shared_ptr<rtc::DataChannel>);
    ~PeerStream();
    bool confirm();
    std::uint32_t status();
    std::uint32_t send(std::span<const std::uint8_t>, std::uint32_t &length);
    std::uint32_t recv(std::span<std::uint8_t>, std::uint32_t &length);
    std::uint32_t flush();
    std::uint32_t available();
    std::uint32_t pending() const;
    void finish();
    bool finished();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class PeerPaths {
public:
    // The guest always gets a nonzero ephemeral port when binding zero.
    static constexpr std::uint16_t kSignalPort = 10000;
    PeerPaths(const Mac &self, const std::string &stun, const std::string &bind_address);
    ~PeerPaths();
    bool poll(void *signal, const std::vector<Peer> &, bool opt_in);
    std::vector<PathQuality> quality() const;
    std::shared_ptr<PeerStream> connect(std::uint16_t source, const Mac &peer, std::uint16_t port);
    std::shared_ptr<PeerStream> accept(std::uint16_t port, Mac &peer, std::uint16_t &source);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace mhf::psp::adhoc
