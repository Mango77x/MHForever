#pragma once

// HunterVerse (hunstermonter.net), a VPN for PSP Monster Hunter: an ad hoc server as the others, but without a relay, and
// reached only over the VPN. docs/34-hunterverse.md.

#include "host_network.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace mhf::psp::adhoc {

class HunterVerse {
public:
    // What Runtime::set_adhoc_server and --adhoc-server call it.
    static constexpr const char *kName = "hunterverse";

    // `profile`: the OpenVPN certificate file, empty when the player runs the VPN. `host`: "host" or "host:port" of the
    // server, empty for the VPN's gateway.
    HunterVerse(const std::string &profile, std::string host);
    HunterVerse(std::shared_ptr<HostNetwork> network, std::string host);

    [[nodiscard]] HostNetwork &network() { return *network_; }
    [[nodiscard]] std::shared_ptr<HostNetwork> shared_network() const { return network_; }
    // The server's address, network order. False when it is not known (yet).
    bool server(std::uint32_t &address, std::uint16_t &port);
    // The same address without looking it up; 0 before the first server().
    [[nodiscard]] std::uint32_t server_address() const { return address_; }
    // A TCP socket for the server, bound to this computer's address on the VPN. -1 when there is none.
    int control_socket();
    void note_login(bool ok) { login_ = ok ? 1 : 2; }
    [[nodiscard]] std::string status() const;

    static std::string text(std::uint32_t address);

private:
    std::shared_ptr<HostNetwork> network_;
    std::string host_;
    bool own_vpn_ = false; // no certificate: the player runs the VPN
    std::atomic<std::uint32_t> address_{0};
    std::atomic<int> login_{0}; // 0 not tried, 1 logged in, 2 refused
};

} // namespace mhf::psp::adhoc
