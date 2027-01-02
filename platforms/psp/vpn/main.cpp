// mhf-vpn: runs an OpenVPN network for the game (HunterVerse's), without root and without changing anything on this
// computer. Linux only.
//
// OpenVPN needs the right to make a network interface. This program gives it a network of its own (a user and a network
// namespace, which any user may make), where it has that right and nothing else: the computer's interfaces, routes, DNS and
// firewall are out of its reach. That network has no way out, so a second process, left outside, carries OpenVPN's own
// packets to the server. The game gets its sockets from inside (a socket stays in the network it was made in).
//
//   game <--control--> inside (namespace: OpenVPN, tun, sockets) <--127.0.0.1--> outside (carrier) <--> VPN server
//
// Control is standard input, a SOCK_SEQPACKET socket, one message a packet:
//   game -> inside   "udp", "tcp"           a socket of that kind, please
//   inside -> game   "socket udp|tcp"       the answer, with the socket (without one when it could not be made)
//                    "connecting <text>"    not up (yet, or any more); the text is for the player
//                    "up <address> <gateway>"  this computer's address on the VPN, and the gateway or 0.0.0.0
//                    "error <text>"         it cannot work: this program ends
// When the game's end closes, everything stops. The game's side is VpnNetwork (runtime/src/host_network.cpp).
// docs/34-hunterverse.md section 3.

#include "profile.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <ifaddrs.h>
#include <iterator>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sched.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr int kControl = 0;
constexpr int kConnectTimeoutMs = 8000;                      // the carrier's connection to a VPN server
constexpr auto kCarrierRetry = std::chrono::seconds(2);      // before the carrier looks for the server again
constexpr int kRestartPauseMs = 1500;                        // between two runs of OpenVPN
constexpr int kStopTimeoutMs = 2000;                         // for OpenVPN to leave in order
constexpr int kStartFailures = 3;                            // runs that end at once before the certificate is given up
constexpr int kExecFailed = 127;                             // the child's exit status when OpenVPN could not be run

void say(const std::string &text) { (void)::send(kControl, text.data(), text.size(), MSG_NOSIGNAL); }

[[noreturn]] void give_up(const std::string &why) {
    say("error " + why);
    std::_Exit(1);
}

// `text` as one message, with `fd` when it is one (the other end gets its own copy of it).
void send_fd(int to, const char *text, int fd) {
    iovec io{const_cast<char *>(text), std::strlen(text)};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr message{};
    message.msg_iov = &io;
    message.msg_iovlen = 1;
    if (fd >= 0) {
        message.msg_control = control;
        message.msg_controllen = sizeof control;
        cmsghdr *c = CMSG_FIRSTHDR(&message);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(c), &fd, sizeof fd);
    }
    (void)::sendmsg(to, &message, MSG_NOSIGNAL);
}

// The file descriptor of the next message; -1 when the message has none or the other end is gone.
int receive_fd(int from) {
    char text[16];
    iovec io{text, sizeof text};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
    msghdr message{};
    message.msg_iov = &io;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    int fd = -1;
    if (::recvmsg(from, &message, MSG_CMSG_CLOEXEC) <= 0) return -1;
    for (cmsghdr *c = CMSG_FIRSTHDR(&message); c != nullptr; c = CMSG_NXTHDR(&message, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) std::memcpy(&fd, CMSG_DATA(c), sizeof fd);
    }
    return fd;
}

void nonblocking(int fd) { ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

// A UDP or listening TCP socket on 127.0.0.1, and its port. -1 when it cannot be made.
int loopback_socket(bool tcp, std::uint16_t &port) {
    const int s = ::socket(AF_INET, (tcp ? SOCK_STREAM : SOCK_DGRAM) | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof a;
    if (::bind(s, reinterpret_cast<sockaddr *>(&a), size) != 0 || ::getsockname(s, reinterpret_cast<sockaddr *>(&a), &size) != 0 ||
        (tcp && ::listen(s, 4) != 0)) {
        ::close(s);
        return -1;
    }
    port = ntohs(a.sin_port);
    return s;
}

// ---------------------------------------------------------------- outside: carries OpenVPN's packets

// A socket connected to the VPN server, on the computer's own network; -1 when it cannot be reached. Waits for the
// connection, kConnectTimeoutMs at most for each of the server's addresses.
int connect_out(const mhf::vpn::Remote &r) {
    addrinfo hints{};
    hints.ai_socktype = r.tcp ? SOCK_STREAM : SOCK_DGRAM;
    addrinfo *found = nullptr;
    if (::getaddrinfo(r.host.c_str(), r.port.c_str(), &hints, &found) != 0) {
        std::fprintf(stderr, "[vpn] the address of the VPN server was not found\n");
        return -1;
    }
    int out = -1;
    for (const addrinfo *a = found; a != nullptr && out < 0; a = a->ai_next) {
        const int s = ::socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (s < 0) continue;
        nonblocking(s);
        bool ok = ::connect(s, a->ai_addr, a->ai_addrlen) == 0;
        if (!ok && errno == EINPROGRESS) {
            pollfd p{s, POLLOUT, 0};
            int error = 0;
            socklen_t size = sizeof error;
            ok = ::poll(&p, 1, kConnectTimeoutMs) == 1 && ::getsockopt(s, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
        }
        if (ok) out = s;
        else ::close(s);
    }
    ::freeaddrinfo(found);
    if (out >= 0 && r.tcp) {
        const int on = 1;
        ::setsockopt(out, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    }
    return out;
}

// One direction of a TCP connection being carried.
struct Pipe {
    std::vector<char> data;
    std::size_t at = 0;
    // False when either end is gone.
    bool move(int from, int to, short ready) {
        if (at == data.size() && (ready & (POLLIN | POLLHUP | POLLERR)) != 0) {
            data.resize(65536);
            const ssize_t n = ::recv(from, data.data(), data.size(), 0);
            if (n <= 0 && !(n < 0 && (errno == EAGAIN || errno == EINTR))) return false;
            data.resize(n > 0 ? static_cast<std::size_t>(n) : 0);
            at = 0;
        }
        if (at < data.size()) {
            const ssize_t n = ::send(to, data.data() + at, data.size() - at, MSG_NOSIGNAL);
            if (n < 0 && errno != EAGAIN && errno != EINTR) return false;
            if (n > 0) at += static_cast<std::size_t>(n);
        }
        return true;
    }
    [[nodiscard]] bool waiting() const { return at < data.size(); }
};

// Carries OpenVPN's packets between the namespace and the VPN server until inside goes. `udp` and `tcp` are the
// sockets inside made on its 127.0.0.1, where OpenVPN sends to; `link` is what inside says: any message means "the next
// server, please", its end means the end.
void carry(int link, int udp, int tcp, const std::vector<mhf::vpn::Remote> &remotes) {
    std::size_t current = 0;
    int out = -1, in = -1; // in: OpenVPN's TCP connection
    sockaddr_in openvpn{};
    bool known = false;
    Pipe up, down;
    auto next_try = std::chrono::steady_clock::now();
    const auto drop = [&] {
        if (out >= 0) ::close(out);
        if (in >= 0) ::close(in);
        out = in = -1;
        up = {};
        down = {};
    };
    std::vector<char> packet(65536);
    for (;;) {
        const bool stream = remotes[current].tcp;
        pollfd p[4] = {{link, POLLIN, 0}, {stream ? tcp : udp, POLLIN, 0}, {out, 0, 0}, {in, 0, 0}};
        if (stream && in >= 0) p[1].fd = -1; // one connection at a time
        p[2].events = static_cast<short>((down.waiting() ? 0 : POLLIN) | (up.waiting() ? POLLOUT : 0));
        p[3].events = static_cast<short>((up.waiting() ? 0 : POLLIN) | (down.waiting() ? POLLOUT : 0));
        if (::poll(p, 4, -1) < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (p[0].revents != 0) {
            char text[8];
            if (::recv(link, text, sizeof text, 0) <= 0) return;
            drop();
            current = (current + 1) % remotes.size();
            continue;
        }
        if (!stream) {
            if ((p[1].revents & POLLIN) != 0) {
                socklen_t size = sizeof openvpn;
                const ssize_t n = ::recvfrom(udp, packet.data(), packet.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&openvpn), &size);
                known = known || n >= 0;
                if (out < 0 && std::chrono::steady_clock::now() >= next_try) {
                    out = connect_out(remotes[current]);
                    next_try = std::chrono::steady_clock::now() + kCarrierRetry;
                }
                if (n > 0 && out >= 0) (void)::send(out, packet.data(), static_cast<std::size_t>(n), MSG_NOSIGNAL);
            }
            if (out >= 0 && p[2].revents != 0) {
                const ssize_t n = ::recv(out, packet.data(), packet.size(), MSG_DONTWAIT);
                if (n > 0 && known) (void)::sendto(udp, packet.data(), static_cast<std::size_t>(n), 0, reinterpret_cast<sockaddr *>(&openvpn), sizeof openvpn);
                else if (n < 0 && errno != EAGAIN && errno != EINTR && errno != ECONNREFUSED) { // another network now: a new socket finds the way
                    ::close(out);
                    out = -1;
                }
            }
            continue;
        }
        if ((p[1].revents & POLLIN) != 0) {
            in = ::accept4(tcp, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (in >= 0 && (out = connect_out(remotes[current])) < 0) drop();
            continue;
        }
        if (in >= 0 && (!up.move(in, out, p[3].revents) || !down.move(out, in, p[2].revents))) drop();
    }
}

// ---------------------------------------------------------------- inside

// Writes to a file that is there already (those of /proc).
bool write_file(const char *path, const std::string &text) {
    const int fd = ::open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    ::close(fd);
    return ok;
}

// Moves this process into a user and a network namespace of its own, where it is root over a network that holds only a
// loopback interface, which is brought up. Gives up with a message for the player when the system does not allow it.
void enter_own_network() {
    const uid_t uid = ::getuid();
    const gid_t gid = ::getgid();
    if (::unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0) {
        give_up("This system does not let the game run a VPN of its own (user namespaces are off). Connect with OpenVPN yourself and take the certificate out of the settings.");
    }
    (void)write_file("/proc/self/setgroups", "deny"); // not there on old kernels, which do not ask for it
    if (!write_file("/proc/self/uid_map", "0 " + std::to_string(uid) + " 1") || !write_file("/proc/self/gid_map", "0 " + std::to_string(gid) + " 1")) {
        give_up("This system does not let the game run a VPN of its own (user namespaces are restricted). Connect with OpenVPN yourself and take the certificate out of the settings.");
    }
    const int s = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    ifreq r{};
    std::strcpy(r.ifr_name, "lo");
    if (s < 0 || ::ioctl(s, SIOCGIFFLAGS, &r) != 0) give_up("The VPN's network could not be made.");
    r.ifr_flags = static_cast<short>(r.ifr_flags | IFF_UP);
    if (::ioctl(s, SIOCSIFFLAGS, &r) != 0) give_up("The VPN's network could not be made.");
    ::close(s);
}

// This computer's address on the VPN, and the other end's when the interface has one.
bool vpn_address(std::string &local, std::string &other) {
    ifaddrs *all = nullptr;
    if (::getifaddrs(&all) != 0) return false;
    bool found = false;
    for (const ifaddrs *i = all; i != nullptr && !found; i = i->ifa_next) {
        if (i->ifa_addr == nullptr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) != 0) continue;
        char text[INET_ADDRSTRLEN] = {};
        ::inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in *>(i->ifa_addr)->sin_addr, text, sizeof text);
        local = text;
        if ((i->ifa_flags & IFF_POINTOPOINT) != 0 && i->ifa_dstaddr != nullptr) {
            ::inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in *>(i->ifa_dstaddr)->sin_addr, text, sizeof text);
            if (local != text) other = text;
        }
        found = true;
    }
    ::freeifaddrs(all);
    return found;
}

// The certificate file has the player's private key, so OpenVPN reads the configuration from memory, never from a file.
int memory_file(const std::string &text) {
    const int fd = ::memfd_create("mhf-vpn", 0);
    if (fd < 0) return -1;
    if (::write(fd, text.data(), text.size()) != static_cast<ssize_t>(text.size())) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// Runs OpenVPN with `config`; relative paths in it are from `folder`. Its process, with `output` what it prints, or -1.
pid_t start_openvpn(const std::string &program, const std::string &folder, const std::string &config, int &output) {
    int pipe_fd[2];
    if (::pipe2(pipe_fd, O_CLOEXEC) != 0) return -1;
    const int file = memory_file(config);
    const pid_t parent = ::getpid(), pid = file < 0 ? -1 : ::fork();
    if (pid == 0) {
        ::prctl(PR_SET_PDEATHSIG, SIGTERM); // it goes when this program does
        if (::getppid() != parent) std::_Exit(1);
        const int null = ::open("/dev/null", O_RDONLY);
        if (null < 0 || ::dup2(null, 0) < 0 || ::dup2(pipe_fd[1], 1) < 0 || ::dup2(pipe_fd[1], 2) < 0) std::_Exit(kExecFailed);
        const std::string path = "/proc/self/fd/" + std::to_string(file); // not close-on-exec: OpenVPN reads it
        ::execl(program.c_str(), program.c_str(), "--cd", folder.c_str(), "--config", path.c_str(), static_cast<char *>(nullptr));
        std::_Exit(kExecFailed);
    }
    ::close(pipe_fd[1]);
    if (file >= 0) ::close(file);
    if (pid < 0) {
        ::close(pipe_fd[0]);
        return -1;
    }
    output = pipe_fd[0];
    return pid;
}

// Ends OpenVPN in order, and by force when it does not go.
void stop(pid_t pid) {
    if (pid <= 0) return;
    ::kill(pid, SIGTERM); // it tells the server it leaves
    for (int waited = 0; waited < kStopTimeoutMs; waited += 10) {
        if (::waitpid(pid, nullptr, WNOHANG) != 0) return;
        ::usleep(10'000);
    }
    ::kill(pid, SIGKILL);
    ::waitpid(pid, nullptr, 0);
}

// Runs OpenVPN, again whenever it ends, reads its log for what the game has to know, and answers the game's requests for
// sockets. Returns when the game goes; gives up when the VPN cannot work.
void inside(int link, const std::string &openvpn, const std::string &folder, const mhf::vpn::Profile &profile, std::uint16_t udp_port, std::uint16_t tcp_port) {
    std::string config = profile.config;
    // Both ways to the carrier; it follows the server in use. Options after the file's own win.
    const auto remote_line = [&](std::size_t i) {
        return profile.remotes[i].tcp ? "remote 127.0.0.1 " + std::to_string(tcp_port) + " tcp4-client\n" : "remote 127.0.0.1 " + std::to_string(udp_port) + " udp4\n";
    };
    config += "nobind\npersist-key\npersist-tun\nscript-security 0\nverb 3\nauth-nocache\nsuppress-timestamps\n"
              "pull-filter ignore redirect-gateway\npull-filter ignore dhcp-option\npull-filter ignore block-outside-dns\n"
              "pull-filter ignore block-ipv6\npull-filter ignore ifconfig-ipv6\npull-filter ignore route-ipv6\n"
              "connect-timeout 15\n";
    // Options only some versions of OpenVPN know: "setenv opt" lets the others pass over them.
    config += "setenv opt allow-compression asym\nsetenv opt disable-dco\n";
    std::size_t server = 0;
    int failures = 0;
    std::string gateway, pending;
    say("connecting Connecting to the VPN...");
    for (;;) {
        int output = -1;
        const auto started = std::chrono::steady_clock::now();
        const pid_t pid = start_openvpn(openvpn, folder, config + "connect-retry 2 10\nconnect-retry-max 1\n" + remote_line(server), output);
        if (pid < 0) give_up("OpenVPN could not be started.");
        bool up = false;
        std::string reason, last;
        for (bool running = true; running;) {
            pollfd p[2] = {{kControl, POLLIN, 0}, {output, POLLIN, 0}};
            if (::poll(p, 2, -1) < 0 && errno != EINTR) break;
            if (p[0].revents != 0) {
                char request[8] = {};
                const ssize_t n = ::recv(kControl, request, sizeof request - 1, MSG_DONTWAIT);
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { // the game went
                    stop(pid);
                    return;
                }
                if (n > 0) { // a socket of this network, which it stays in wherever it is used
                    const bool udp = std::strcmp(request, "udp") == 0;
                    const int s = ::socket(AF_INET, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_CLOEXEC, 0);
                    send_fd(kControl, udp ? "socket udp" : "socket tcp", s);
                    if (s >= 0) ::close(s);
                }
            }
            if (p[1].revents == 0) continue;
            char text[4096];
            const ssize_t n = ::read(output, text, sizeof text);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) running = false;
            else pending.append(text, static_cast<std::size_t>(n));
            for (std::size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1)) {
                const std::string line = pending.substr(0, end);
                if (line.empty()) continue;
                std::fprintf(stderr, "[openvpn] %s\n", line.c_str());
                last = line;
                if (const std::string g = mhf::vpn::pushed_gateway(line); !g.empty()) gateway = g;
                if (reason.empty()) reason = mhf::vpn::fatal_reason(line);
                if (line.find("Initialization Sequence Completed") != std::string::npos) {
                    std::string local, other;
                    if (!vpn_address(local, other)) {
                        std::fprintf(stderr, "[vpn] OpenVPN is connected, but its interface has no address\n");
                        continue;
                    }
                    up = true;
                    failures = 0;
                    say("up " + local + " " + (!gateway.empty() ? gateway : !other.empty() ? other : "0.0.0.0"));
                } else if (up && (line.find("process restarting") != std::string::npos || line.find("Restart pause") != std::string::npos)) {
                    up = false;
                    say("connecting The VPN was lost, connecting again...");
                }
            }
        }
        ::close(output);
        int status = 0;
        ::waitpid(pid, &status, 0);
        pending.clear();
        if (!reason.empty()) give_up(reason);
        if (WIFEXITED(status) && WEXITSTATUS(status) == kExecFailed) give_up("OpenVPN could not be started.");
        // It ends at once over a setting it does not take: trying again changes nothing.
        const auto ran = std::chrono::steady_clock::now() - started;
        if (ran < std::chrono::seconds(1) && ++failures >= kStartFailures) give_up("OpenVPN does not accept this certificate: " + last.substr(0, 300));
        server = (server + 1) % profile.remotes.size();
        (void)::send(link, "next", 4, MSG_NOSIGNAL);
        say("connecting The VPN server does not answer, trying again...");
        // Wait a moment, unless the game goes.
        pollfd p{kControl, 0, 0};
        (void)::poll(&p, 1, kRestartPauseMs);
        if ((p.revents & POLLHUP) != 0) return;
    }
}

} // namespace

int main(int argc, char **argv) {
    std::string openvpn, profile_path;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--openvpn") == 0) openvpn = argv[i + 1];
        else if (std::strcmp(argv[i], "--profile") == 0) profile_path = argv[i + 1];
    }
    struct stat info {};
    if (openvpn.empty() || profile_path.empty() || ::fstat(kControl, &info) != 0 || !S_ISSOCK(info.st_mode)) {
        std::fprintf(stderr, "mhf-vpn is started by the game.\n");
        return 2;
    }
    ::signal(SIGPIPE, SIG_IGN);
    ::signal(SIGINT, SIG_IGN); // Ctrl+C reaches the game, which ends this program in order
    std::ifstream file(profile_path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (!file) give_up("The VPN certificate cannot be read.");
    const mhf::vpn::Profile profile = mhf::vpn::read_profile(text);
    for (const std::string &name : profile.left_out) std::fprintf(stderr, "[vpn] the certificate's setting \"%s\" is not used\n", name.c_str());
    if (!profile.error.empty()) give_up(profile.error);
    const auto slash = profile_path.rfind('/');
    const std::string folder = slash == std::string::npos ? "." : slash == 0 ? "/" : profile_path.substr(0, slash);

    int link[2];
    if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, link) != 0) give_up("The VPN could not be started.");
    const pid_t parent = ::getpid(), pid = ::fork();
    if (pid < 0) give_up("The VPN could not be started.");
    if (pid == 0) {
        ::close(link[0]);
        enter_own_network();
        ::prctl(PR_SET_PDEATHSIG, SIGTERM); // after the change of user, which clears it
        if (::getppid() != parent) return 1;
        std::uint16_t udp_port = 0, tcp_port = 0;
        const int udp = loopback_socket(false, udp_port), tcp = loopback_socket(true, tcp_port);
        if (udp < 0 || tcp < 0) give_up("The VPN's network could not be made.");
        send_fd(link[1], "u", udp);
        send_fd(link[1], "t", tcp);
        ::close(udp);
        ::close(tcp);
        inside(link[1], openvpn, folder, profile, udp_port, tcp_port);
        return 0;
    }
    // Outside: the carrier. The game's connection is inside's alone, so that its end is seen there.
    ::close(link[1]);
    const int null = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    if (null < 0 || ::dup2(null, kControl) < 0) ::close(kControl);
    const int udp = receive_fd(link[0]), tcp = receive_fd(link[0]);
    if (udp >= 0 && tcp >= 0) carry(link[0], udp, tcp, profile.remotes); // else inside gave up, and told the game why
    ::close(link[0]);
    ::waitpid(pid, nullptr, 0);
    return 0;
}
