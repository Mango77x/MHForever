#include "hunterverse.hpp"

#include "adhoc_link_aemu.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mhf::psp::adhoc {

namespace {

std::shared_ptr<HostNetwork> make_network(const std::string &profile) {
    if (profile.empty()) return std::make_shared<SystemNetwork>();
    return std::make_shared<VpnNetwork>(profile);
}

} // namespace

HunterVerse::HunterVerse(const std::string &profile, std::string host) : HunterVerse(make_network(profile), std::move(host)) { own_vpn_ = profile.empty(); }

HunterVerse::HunterVerse(std::shared_ptr<HostNetwork> network, std::string host) : network_(std::move(network)), host_(std::move(host)) {}

bool HunterVerse::server(std::uint32_t &address, std::uint16_t &port) {
    port = 27312;
    if (host_.empty()) {
        address = network_->gateway();
    } else {
        std::string name;
        if (!AemuLink::split_address(host_, name, port) || !AemuLink::resolve_ipv4(name, address)) return false;
    }
    address_ = address;
    return address != 0;
}

int HunterVerse::control_socket() {
    const NativeSocket s = network_->open_socket(SocketType::Tcp);
    if (s == kNoNativeSocket) return -1;
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = network_->local_address(address_);
    (void)::bind(s, reinterpret_cast<const sockaddr *>(&local), sizeof local);
    return static_cast<int>(s);
}

std::string HunterVerse::text(std::uint32_t address) {
    in_addr a{};
    a.s_addr = address;
    char out[INET_ADDRSTRLEN] = {};
    return ::inet_ntop(AF_INET, &a, out, sizeof out) != nullptr ? out : "";
}

std::string HunterVerse::status() const {
    if (own_vpn_ && host_.empty()) return "Choose your HunterVerse certificate (.ovpn) in the launcher: Settings, Online.";
    if (network_->state() != HostNetwork::State::Up || login_ == 0) return network_->status();
    if (login_ == 1) return "Connected to HunterVerse";
    if (host_.empty()) return "The VPN is up, but the server's address is missing. Type !ip in HunterVerse's Discord and enter it in the launcher.";
    return own_vpn_ ? "HunterVerse's server does not answer. Is your VPN connected?" : "HunterVerse's server at " + host_ + " does not answer. Check the address with !ip in its Discord.";
}

} // namespace mhf::psp::adhoc
