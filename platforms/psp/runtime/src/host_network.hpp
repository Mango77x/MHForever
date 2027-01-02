#pragma once

// The network an ad hoc server and its players are reached through when they are not simply on the internet: a VPN whose
// players talk straight to each other, as on HunsterVerse. Nothing here knows which VPN it is. SystemNetwork is this
// computer's own network (the player runs the VPN); VpnNetwork brings the VPN up by itself, without root and without
// changing anything on this computer (docs/34-vpn-server.md section 3).

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

// Where the game can run the VPN itself: it needs Linux's user and network namespaces (platforms/psp/vpn).
#if defined(__linux__) && !defined(__ANDROID__)
#define MHF_PSP_OWN_VPN 1
#endif

namespace mhf::psp::adhoc {

#if defined(_WIN32)
using NativeSocket = std::uintptr_t; // SOCKET
inline constexpr NativeSocket kNoNativeSocket = ~static_cast<NativeSocket>(0);
#else
using NativeSocket = int;
inline constexpr NativeSocket kNoNativeSocket = -1;
#endif

enum class SocketType { Udp, Tcp };

class HostNetwork {
public:
    // Connecting: not usable yet, or lost and on its way back. Failed: it will not come (back) by itself.
    enum class State { Connecting, Up, Failed };
    virtual ~HostNetwork() = default;

    [[nodiscard]] virtual State state() const = 0;
    // Changes whenever this computer's address may have: connections made before are gone.
    [[nodiscard]] virtual std::uint32_t generation() const = 0;
    // A new IPv4 socket on this network; kNoNativeSocket when there is none to be had.
    [[nodiscard]] virtual NativeSocket open_socket(SocketType type) = 0;
    // This computer's address as `server` and the other players see it, network order; 0 when unknown.
    [[nodiscard]] virtual std::uint32_t local_address(std::uint32_t server) = 0;
    // Where the ad hoc server is when the player named none, network order; 0 when unknown.
    [[nodiscard]] virtual std::uint32_t gateway() const = 0;
    // One line for the player.
    [[nodiscard]] virtual std::string status() const = 0;
};

class SystemNetwork final : public HostNetwork {
public:
    // `fixed_address` (network order) stands in for the address the system would choose: two players on one computer.
    explicit SystemNetwork(std::uint32_t fixed_address = 0);
    [[nodiscard]] State state() const override { return State::Up; }
    [[nodiscard]] std::uint32_t generation() const override { return 1; }
    [[nodiscard]] NativeSocket open_socket(SocketType type) override;
    [[nodiscard]] std::uint32_t local_address(std::uint32_t server) override;
    [[nodiscard]] std::uint32_t gateway() const override { return 0; }
    [[nodiscard]] std::string status() const override { return "Using this computer's own network"; }

private:
    std::uint32_t fixed_address_;
};

// The VPN of an OpenVPN certificate file (.ovpn), run by the helper program mhf-vpn next to the game. Linux only
// (MHF_PSP_OWN_VPN): elsewhere it fails at once and says what to do instead. Every method may be called from any thread.
class VpnNetwork final : public HostNetwork {
public:
    // Starts the VPN and returns at once: state() and status() say how it goes.
    explicit VpnNetwork(const std::string &profile);
    ~VpnNetwork() override; // the VPN goes down with it
    VpnNetwork(const VpnNetwork &) = delete;
    VpnNetwork &operator=(const VpnNetwork &) = delete;

    [[nodiscard]] State state() const override;
    [[nodiscard]] std::uint32_t generation() const override;
    // Waits for the helper's answer, two seconds at most.
    [[nodiscard]] NativeSocket open_socket(SocketType type) override;
    [[nodiscard]] std::uint32_t local_address(std::uint32_t server) override;
    [[nodiscard]] std::uint32_t gateway() const override;
    [[nodiscard]] std::string status() const override;

private:
    void fail(const std::string &why);

    mutable std::mutex mutex_; // everything below but request_mutex_, control_, helper_ and reader_
    State state_ = State::Connecting;
    std::uint32_t generation_ = 0, local_ = 0, gateway_ = 0; // the addresses in network order
    std::string status_ = "Connecting to the VPN...";
#if defined(MHF_PSP_OWN_VPN)
    void start(const std::string &profile);
    void read_messages(); // the reader thread: what the helper says, until it goes

    std::mutex request_mutex_; // one socket request at a time
    std::condition_variable answered_;
    // The request open_socket() waits on, and the helper's answer to it.
    SocketType wanted_ = SocketType::Udp;
    bool answer_ready_ = false;
    NativeSocket answer_ = kNoNativeSocket;
    int control_ = -1; // our end of the helper's control socket
    long helper_ = -1; // its process id
    std::thread reader_;
#endif
};

} // namespace mhf::psp::adhoc
