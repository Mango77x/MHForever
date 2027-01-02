#include "host_network.hpp"

#include <cstdio>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#if defined(MHF_PSP_OWN_VPN)
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <spawn.h>
#include <sys/wait.h>
#include <vector>
extern char **environ;
#endif

namespace mhf::psp::adhoc {

// ---------------------------------------------------------------- this computer's own network

SystemNetwork::SystemNetwork(std::uint32_t fixed_address) : fixed_address_(fixed_address) {
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
}

NativeSocket SystemNetwork::open_socket(SocketType type) {
    const int kind = type == SocketType::Udp ? SOCK_DGRAM : SOCK_STREAM;
#if defined(__linux__)
    return ::socket(AF_INET, kind | SOCK_CLOEXEC, 0);
#else
    return static_cast<NativeSocket>(::socket(AF_INET, kind, 0));
#endif
}

std::uint32_t SystemNetwork::local_address(std::uint32_t server) {
    if (fixed_address_ != 0) return fixed_address_;
    // Connecting a datagram socket sends nothing: it only makes the system choose the way to `server`.
    const NativeSocket s = open_socket(SocketType::Udp);
    if (s == kNoNativeSocket) return 0;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = server;
    address.sin_port = htons(27312); // any port does: nothing is sent
    std::uint32_t result = 0;
    if (::connect(s, reinterpret_cast<const sockaddr *>(&address), sizeof address) == 0) {
        sockaddr_in local{};
        socklen_t size = sizeof local;
        if (::getsockname(s, reinterpret_cast<sockaddr *>(&local), &size) == 0) result = local.sin_addr.s_addr;
    }
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
    return result;
}

// ---------------------------------------------------------------- the VPN

VpnNetwork::State VpnNetwork::state() const {
    std::lock_guard lock(mutex_);
    return state_;
}

std::uint32_t VpnNetwork::generation() const {
    std::lock_guard lock(mutex_);
    return generation_;
}

std::uint32_t VpnNetwork::local_address(std::uint32_t) {
    std::lock_guard lock(mutex_);
    return local_;
}

std::uint32_t VpnNetwork::gateway() const {
    std::lock_guard lock(mutex_);
    return gateway_;
}

std::string VpnNetwork::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void VpnNetwork::fail(const std::string &why) {
    std::fprintf(stderr, "[vpn] %s\n", why.c_str());
    std::lock_guard lock(mutex_);
    state_ = State::Failed;
    status_ = why;
}

#if defined(MHF_PSP_OWN_VPN)

namespace {

constexpr auto kSocketAnswerTimeout = std::chrono::seconds(2);
// How long the helper gets to take the VPN down in order before it is stopped.
constexpr auto kHelperExitTimeout = std::chrono::seconds(3);

std::filesystem::path program_folder() {
    std::error_code ec;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path(".") : self.parent_path();
}

// The OpenVPN that comes with the game, else the system's. Empty when there is none.
std::string find_openvpn(const std::filesystem::path &folder) {
    if (const char *chosen = std::getenv("MHF_OPENVPN")) return chosen;
    std::vector<std::filesystem::path> places{folder / "mhf-openvpn"};
    for (const char *dir : {"/usr/sbin", "/usr/bin", "/sbin", "/usr/local/sbin", "/usr/local/bin"}) places.push_back(std::filesystem::path(dir) / "openvpn");
    for (const auto &p : places) {
        if (::access(p.c_str(), X_OK) == 0) return p.string();
    }
    return {};
}

} // namespace

VpnNetwork::VpnNetwork(const std::string &profile) { start(profile); }

// Starts mhf-vpn with one end of a socket pair as its standard input, and the thread that reads what it says.
void VpnNetwork::start(const std::string &profile) {
    if (::access(profile.c_str(), R_OK) != 0) return fail("The VPN certificate cannot be read: " + profile);
    const auto folder = program_folder();
    const char *chosen = std::getenv("MHF_VPN_HELPER");
    const std::string helper = chosen != nullptr ? chosen : (folder / "mhf-vpn").string();
    if (::access(helper.c_str(), X_OK) != 0) return fail("The VPN program is missing: " + helper);
    const std::string openvpn = find_openvpn(folder);
    if (openvpn.empty()) return fail("OpenVPN was not found. Install the package \"openvpn\".");

    int pair[2];
    if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0) return fail("The VPN could not be started.");
    // The helper's end is its standard input: dup2 there leaves it open across the exec.
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error == 0) {
        error = posix_spawn_file_actions_adddup2(&actions, pair[1], 0);
        std::array<std::string, 5> text{helper, "--openvpn", openvpn, "--profile", profile};
        std::array<char *, 6> argv{}; // ends with a null
        for (std::size_t i = 0; i < text.size(); ++i) argv[i] = text[i].data();
        pid_t pid = -1;
        if (error == 0) error = ::posix_spawn(&pid, helper.c_str(), &actions, nullptr, argv.data(), environ);
        if (error == 0) helper_ = pid;
        posix_spawn_file_actions_destroy(&actions);
    }
    ::close(pair[1]);
    if (error != 0) {
        ::close(pair[0]);
        return fail(std::string("The VPN could not be started: ") + std::strerror(error));
    }
    control_ = pair[0];
    reader_ = std::thread([this] { read_messages(); });
}

VpnNetwork::~VpnNetwork() {
    // The end of the connection tells the helper to take the VPN down; it is waited for, and stopped if it does not go.
    if (control_ >= 0) ::shutdown(control_, SHUT_RDWR);
    if (reader_.joinable()) reader_.join();
    if (control_ >= 0) ::close(control_);
    if (answer_ != kNoNativeSocket) ::close(answer_); // a socket nobody waited for any more
    if (helper_ <= 0) return;
    const auto pid = static_cast<pid_t>(helper_);
    const auto deadline = std::chrono::steady_clock::now() + kHelperExitTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (::waitpid(pid, nullptr, WNOHANG) != 0) return; // gone, or never ours to wait for
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ::kill(pid, SIGKILL);
    ::waitpid(pid, nullptr, 0);
}

void VpnNetwork::read_messages() {
    for (;;) {
        char text[1024];
        iovec io{text, sizeof text - 1};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
        msghdr message{};
        message.msg_iov = &io;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof control;
        const ssize_t n = ::recvmsg(control_, &message, MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        text[n] = 0;
        int fd = -1;
        for (cmsghdr *c = CMSG_FIRSTHDR(&message); c != nullptr; c = CMSG_NXTHDR(&message, c)) {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) std::memcpy(&fd, CMSG_DATA(c), sizeof fd);
        }
        const std::string line(text);
        std::lock_guard lock(mutex_);
        if (line == "socket udp" || line == "socket tcp") {
            // An answer that comes after open_socket() stopped waiting must not pass for the answer to a later request
            // for the other kind.
            if ((line == "socket udp") != (wanted_ == SocketType::Udp)) {
                if (fd >= 0) ::close(fd);
                continue;
            }
            if (answer_ != kNoNativeSocket) ::close(answer_);
            answer_ = fd; // none when the helper could not make one
            answer_ready_ = true;
            answered_.notify_all();
            continue;
        }
        if (fd >= 0) ::close(fd); // no other message comes with one
        if (line.rfind("up ", 0) == 0) {
            char local[32] = {}, gateway[32] = {};
            (void)std::sscanf(text, "up %31s %31s", local, gateway);
            in_addr a{}, g{};
            if (::inet_pton(AF_INET, local, &a) != 1) {
                std::fprintf(stderr, "[vpn] not understood: %s\n", text);
                continue;
            }
            (void)::inet_pton(AF_INET, gateway, &g); // "0.0.0.0" when the VPN names none
            // The same address after a short break: the connections made before go on.
            if (local_ != a.s_addr) ++generation_;
            local_ = a.s_addr;
            gateway_ = g.s_addr;
            state_ = State::Up;
            status_ = std::string("VPN connected, your address is ") + local;
            std::fprintf(stderr, "[vpn] connected as %s\n", local);
        } else if (line.rfind("connecting", 0) == 0) {
            state_ = State::Connecting;
            status_ = line.size() > 11 ? line.substr(11) : "Connecting to the VPN...";
            std::fprintf(stderr, "[vpn] %s\n", status_.c_str());
        } else if (line.rfind("error ", 0) == 0) {
            state_ = State::Failed;
            status_ = line.substr(6);
            std::fprintf(stderr, "[vpn] %s\n", status_.c_str());
            answered_.notify_all(); // no socket will come
        }
    }
    std::lock_guard lock(mutex_);
    if (state_ != State::Failed) {
        state_ = State::Failed;
        status_ = "The VPN stopped.";
    }
    answered_.notify_all();
}

NativeSocket VpnNetwork::open_socket(SocketType type) {
    std::lock_guard one(request_mutex_);
    std::unique_lock lock(mutex_);
    if (state_ == State::Failed || control_ < 0) return kNoNativeSocket;
    if (answer_ != kNoNativeSocket) ::close(answer_); // the answer to a request that was given up
    answer_ = kNoNativeSocket;
    answer_ready_ = false;
    wanted_ = type;
    const char *request = type == SocketType::Udp ? "udp" : "tcp";
    if (::send(control_, request, 3, MSG_NOSIGNAL) != 3) return kNoNativeSocket;
    if (!answered_.wait_for(lock, kSocketAnswerTimeout, [this] { return answer_ready_ || state_ == State::Failed; })) return kNoNativeSocket;
    const NativeSocket s = answer_;
    answer_ = kNoNativeSocket;
    return s;
}

#else

VpnNetwork::VpnNetwork(const std::string &) {
    fail("The game cannot run the VPN by itself on this system. Connect with the OpenVPN app, and take the certificate out of the settings.");
}
VpnNetwork::~VpnNetwork() = default;
NativeSocket VpnNetwork::open_socket(SocketType) { return kNoNativeSocket; }

#endif

} // namespace mhf::psp::adhoc
