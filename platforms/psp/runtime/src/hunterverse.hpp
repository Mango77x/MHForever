#pragma once

// HunterVerse (hunstermonter.net), a VPN for PSP Monster Hunter: an ad hoc server as the others, but without a relay, and
// reached only over the VPN. This is what the rest of the runtime knows of it: where its server is, how its connection
// is made, and what to tell the player. The VPN itself is HostNetwork's (host_network.hpp) and the game's sockets are
// DirectSockets (direct_sockets.hpp); neither knows HunterVerse. docs/34-hunterverse.md.

#include "host_network.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace mhf::psp::adhoc {

// Used by the game's thread (status) and the link's thread (the rest) at the same time.
class HunterVerse {
public:
    // What Runtime::set_adhoc_server and --adhoc-server call it.
    static constexpr const char *kName = "hunterverse";
    // The port of an ad hoc server when the address names none.
    static constexpr std::uint16_t kDefaultPort = 27312;

    // `profile`: the OpenVPN certificate file, with which the VPN is started at once; empty when the player runs the
    // VPN. `host`: "host" or "host:port" of the server, empty for the VPN's gateway.
    HunterVerse(const std::string &profile, std::string host);
    // On a network made elsewhere (tests).
    HunterVerse(std::shared_ptr<HostNetwork> network, std::string host);

    [[nodiscard]] HostNetwork &network() { return *network_; }
    [[nodiscard]] std::shared_ptr<HostNetwork> shared_network() const { return network_; }
    // The server's address (network order) and port. False when it is not known (yet): no address was given and the
    // VPN has named no gateway, or the name given cannot be found.
    [[nodiscard]] bool server(std::uint32_t &address, std::uint16_t &port);
    // The address the last server() found, without looking it up again; 0 before.
    [[nodiscard]] std::uint32_t server_address() const { return address_; }
    // A TCP socket for the connection to the server, from this computer's address on the VPN. -1 when there is none.
    [[nodiscard]] int control_socket();
    // Whether the last login to the server worked, for status().
    void note_login(bool ok) { login_ = ok ? Login::Done : Login::Refused; }
    // One line for the player: how the VPN and the server are doing, and what to do when they are not.
    [[nodiscard]] std::string status() const;

    // An IPv4 address (network order) as text.
    [[nodiscard]] static std::string text(std::uint32_t address);

private:
    enum class Login { NotTried, Done, Refused };

    std::shared_ptr<HostNetwork> network_;
    std::string host_;
    bool player_runs_vpn_ = false; // no certificate file was given
    std::atomic<std::uint32_t> address_{0};
    std::atomic<Login> login_{Login::NotTried};
};

} // namespace mhf::psp::adhoc
