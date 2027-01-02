#pragma once

// The ad hoc sockets of the PSP straight to the other players, without a relay: PDP is UDP and PTP is TCP between their
// addresses, on the game's own port numbers, which is what PPSSPP does for a server without a relay ("port offset" 0).
// The server "vpn" works this way (docs/34-vpn-server.md section 2). The server says who has which address: a peer's id is
// its IPv4 address. Nothing here blocks, and all of it is used from the game's thread only. What each call returns is
// said in adhoc_sockets.hpp.

#include "adhoc_sockets.hpp"
#include "host_network.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace mhf::psp::adhoc {

class DirectSockets final : public AdhocSockets {
public:
    struct Config {
        std::shared_ptr<HostNetwork> network;     // where the sockets come from
        std::function<std::uint32_t()> server; // the server's address, network order
        std::function<std::vector<Peer>()> peers; // who is in the group now
        Mac mac{};
        std::uint16_t port_offset = 0; // added to every port; the same for everyone
    };

    explicit DirectSockets(Config config) : config_(std::move(config)) {}
    ~DirectSockets() override { close_all(); }
    DirectSockets(const DirectSockets &) = delete;
    DirectSockets &operator=(const DirectSockets &) = delete;

    [[nodiscard]] std::int64_t pdp_create(std::uint16_t port) override;
    [[nodiscard]] std::uint32_t pdp_delete(int id) override;
    [[nodiscard]] std::uint32_t pdp_send(int id, const Mac &destination, std::uint16_t port, const std::uint8_t *data, std::uint32_t length) override;
    [[nodiscard]] std::uint32_t pdp_recv(int id, Mac &source, std::uint16_t &port, std::uint8_t *buffer, std::uint32_t &length) override;
    [[nodiscard]] std::int64_t ptp_open(std::uint16_t source_port, const Mac &destination, std::uint16_t destination_port) override;
    [[nodiscard]] std::int64_t ptp_listen(std::uint16_t source_port) override;
    [[nodiscard]] std::uint32_t ptp_connect(int id) override;
    [[nodiscard]] std::int64_t ptp_accept(int id, Mac &peer, std::uint16_t &port) override;
    [[nodiscard]] std::uint32_t ptp_send(int id, const std::uint8_t *data, std::uint32_t &length) override;
    [[nodiscard]] std::uint32_t ptp_recv(int id, std::uint8_t *buffer, std::uint32_t &length) override;
    [[nodiscard]] std::uint32_t ptp_flush(int id) override;
    [[nodiscard]] std::uint32_t ptp_close(int id) override;
    [[nodiscard]] std::vector<PtpStat> ptp_stats() override;
    void close_all() override;
    void pump_writes() override;
    [[nodiscard]] bool empty() const override { return sockets_.empty(); }

private:
    using Clock = std::chrono::steady_clock;
    struct Socket {
        enum class Kind { Pdp, PtpClient, PtpListen, PtpAccepted } kind = Kind::Pdp;
        int id = 0;
        NativeSocket native = kNoNativeSocket;
        std::uint16_t local_port = 0, peer_port = 0; // the game's numbering
        Mac peer{};
        PtpState state = PtpState::Closed;
        Clock::time_point retry_at{}; // connecting: not before
    };
    // A connection the game closed whose last bytes the other side has not acknowledged yet.
    struct Closing {
        NativeSocket native;
        Clock::time_point deadline;
    };

    Socket *find(int id);
    int add(Socket socket); // its id; 0 when full
    // Who in the group (this player too) has which address. False for somebody who is not in it.
    bool address_of(const Mac &mac, std::uint32_t &address);
    bool mac_of(std::uint32_t address, Mac &mac);
    // A socket bound to `port`, which becomes the one it got (0 asks for any). kNoNativeSocket, with the reason in `error`.
    NativeSocket bound_socket(SocketType type, std::uint16_t &port, std::uint32_t &error);
    // Moves a connection on; true once it stands.
    bool progress(Socket &s);
    // After a failed connection: a new socket on the same port, to try again a moment later.
    void reopen(Socket &s);

    Config config_;
    std::vector<Socket> sockets_;
    std::vector<Closing> closing_;
};

} // namespace mhf::psp::adhoc
