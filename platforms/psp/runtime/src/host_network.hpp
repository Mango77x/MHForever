#pragma once

// The network an ad hoc server and its players are reached through when they are not simply on the internet: HunterVerse
// is a VPN whose players talk straight to each other. SystemNetwork is this computer's own network (the player runs the
// VPN); VpnNetwork brings the VPN up by itself, without root and without changing anything on this computer
// (docs/29-hunterverse.md).

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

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

// The VPN of an OpenVPN certificate file (.ovpn), run by the helper program mhf-vpn next to the game. Linux only:
// elsewhere it fails at once and says what to do instead.
class VpnNetwork final : public HostNetwork {
public:
    explicit VpnNetwork(std::string profile);
    ~VpnNetwork() override; // the VPN goes down with it
    VpnNetwork(const VpnNetwork &) = delete;
    VpnNetwork &operator=(const VpnNetwork &) = delete;

    [[nodiscard]] State state() const override;
    [[nodiscard]] std::uint32_t generation() const override;
    [[nodiscard]] NativeSocket open_socket(SocketType type) override;
    [[nodiscard]] std::uint32_t local_address(std::uint32_t server) override;
    [[nodiscard]] std::uint32_t gateway() const override;
    [[nodiscard]] std::string status() const override;

private:
    void start(std::string profile);
    void read_messages();
    void fail(const std::string &why);

    mutable std::mutex mutex_;
    std::mutex request_mutex_; // one socket request at a time
    std::condition_variable answered_;
    State state_ = State::Connecting;
    std::uint32_t generation_ = 0, local_ = 0, gateway_ = 0;
    std::string status_ = "Connecting to the VPN...";
    bool answer_ready_ = false;
    NativeSocket answer_ = kNoNativeSocket;
    int control_ = -1;
    long helper_ = -1;
    std::thread reader_;
};

} // namespace mhf::psp::adhoc
