#include "direct_sockets.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/sockios.h>
#endif
#endif

namespace mhf::psp::adhoc {

namespace {

// What Freedom Unite asks for is 8 KiB; PPSSPP gives 5 times the size to send and 10 times to receive.
constexpr int kSendBuffer = 5 * 8192, kReceiveBuffer = 10 * 8192;
constexpr auto kConnectRetry = std::chrono::milliseconds(50); // before a refused connection is tried again
constexpr auto kCloseGrace = std::chrono::seconds(1);         // for the last bytes of a closed stream to be acknowledged
constexpr int kListenBacklog = 16;
// How many datagrams one pdp_recv passes over (from strangers, or empty) before it says there is nothing.
constexpr int kMaxSkipped = 64;

#if defined(_WIN32)
int last_error() { return WSAGetLastError(); }
bool would_block(int e) { return e == WSAEWOULDBLOCK; }
bool connecting(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY || e == WSAEINVAL; }
bool connected(int e) { return e == WSAEISCONN; }
bool in_use(int e) { return e == WSAEADDRINUSE || e == WSAEACCES; }
bool transient(int e) { return e == WSAECONNRESET || e == WSAENETRESET; }
constexpr int kNoSignal = 0;
void close_native(NativeSocket s) { ::closesocket(s); }
void nonblocking(NativeSocket s) {
    u_long on = 1;
    ::ioctlsocket(s, FIONBIO, &on);
}
std::uint32_t available(NativeSocket s) {
    u_long n = 0;
    return ::ioctlsocket(s, FIONREAD, &n) == 0 ? static_cast<std::uint32_t>(n) : 0;
}
int poll_native(WSAPOLLFD *p) { return WSAPoll(p, 1, 0); }
using PollFd = WSAPOLLFD;
#else
int last_error() { return errno; }
bool would_block(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
bool connecting(int e) { return e == EINPROGRESS || e == EALREADY || e == EAGAIN || e == EINTR; }
bool connected(int e) { return e == EISCONN; }
bool in_use(int e) { return e == EADDRINUSE || e == EACCES; }
bool transient(int e) { return e == ECONNREFUSED || e == ECONNRESET || e == EINTR; }
#if defined(MSG_NOSIGNAL)
constexpr int kNoSignal = MSG_NOSIGNAL;
#else
constexpr int kNoSignal = 0;
#endif
void close_native(NativeSocket s) { ::close(s); }
void nonblocking(NativeSocket s) { ::fcntl(s, F_SETFL, ::fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
std::uint32_t available(NativeSocket s) {
    int n = 0;
    return ::ioctl(s, FIONREAD, &n) == 0 && n > 0 ? static_cast<std::uint32_t>(n) : 0;
}
int poll_native(pollfd *p) { return ::poll(p, 1, 0); }
using PollFd = pollfd;
#endif

// Sets a socket option that the socket works without: a failure changes how well, not whether.
void option(NativeSocket s, int level, int name, int value) {
    (void)::setsockopt(s, level, name, reinterpret_cast<const char *>(&value), sizeof value);
}

// Closes with a reset, as PPSSPP does: the ports are the game's own fixed ones, and an orderly close would keep this
// pair of addresses and ports from connecting again for a minute, the time of the next quest.
void abort_native(NativeSocket s) {
    linger l{};
    l.l_onoff = 1;
    l.l_linger = 0;
    (void)::setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char *>(&l), sizeof l);
    close_native(s);
}

// Bytes the other side has not acknowledged, which a reset would lose. 0 where the system cannot say.
int unacknowledged(NativeSocket s) {
#if defined(__linux__)
    int n = 0;
    return ::ioctl(s, SIOCOUTQ, &n) == 0 ? n : 0;
#else
    (void)s;
    return 0;
#endif
}

sockaddr_in make_address(std::uint32_t ip, std::uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ip;
    a.sin_port = htons(port);
    return a;
}

// A TCP socket as PTP needs it: nothing held back, nothing that blocks.
void tune_stream(NativeSocket s) {
    option(s, IPPROTO_TCP, TCP_NODELAY, 1);
    option(s, SOL_SOCKET, SO_KEEPALIVE, 1);
#if defined(SO_NOSIGPIPE)
    option(s, SOL_SOCKET, SO_NOSIGPIPE, 1);
#endif
    nonblocking(s);
}

bool is_zero(const Mac &mac) {
    return std::all_of(mac.begin(), mac.end(), [](std::uint8_t b) { return b == 0; });
}

} // namespace

// ---------------------------------------------------------------- shared

DirectSockets::Socket *DirectSockets::find(int id) {
    const auto it = std::find_if(sockets_.begin(), sockets_.end(), [id](const Socket &s) { return s.id == id; });
    return it == sockets_.end() ? nullptr : &*it;
}

int DirectSockets::add(Socket socket) {
    for (int id = 1; id <= kMaxSockets; ++id) {
        if (find(id) != nullptr) continue;
        socket.id = id;
        sockets_.push_back(socket);
        return id;
    }
    return 0;
}

bool DirectSockets::address_of(const Mac &mac, std::uint32_t &address) {
    if (mac == config_.mac) {
        address = config_.network->local_address(config_.server());
        return address != 0;
    }
    for (const Peer &p : config_.peers()) {
        if (p.mac == mac) {
            address = p.id;
            return true;
        }
    }
    return false;
}

bool DirectSockets::mac_of(std::uint32_t address, Mac &mac) {
    for (const Peer &p : config_.peers()) {
        if (p.id == address) {
            mac = p.mac;
            return true;
        }
    }
    if (address != config_.network->local_address(config_.server())) return false;
    mac = config_.mac;
    return true;
}

NativeSocket DirectSockets::bound_socket(SocketType type, std::uint16_t &port, std::uint32_t &error) {
    error = sockerr::kNoSpace;
    const NativeSocket s = config_.network->open_socket(type);
    if (s == kNoNativeSocket) return kNoNativeSocket;
    // A listening socket and the connections made from it share a port, and a closed one may still hold it.
    option(s, SOL_SOCKET, SO_REUSEADDR, 1);
#if defined(SO_REUSEPORT)
    option(s, SOL_SOCKET, SO_REUSEPORT, 1);
#endif
    option(s, SOL_SOCKET, SO_SNDBUF, kSendBuffer);
    option(s, SOL_SOCKET, SO_RCVBUF, kReceiveBuffer);
#if defined(_WIN32) && defined(SIO_UDP_CONNRESET)
    if (type == SocketType::Udp) { // an unreachable player must not make the next receive fail
        BOOL off = FALSE;
        DWORD bytes = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &bytes, nullptr, nullptr);
    }
#endif
    // Only on the address the other players know, so nothing else can reach the game.
    const std::uint16_t wanted = port == 0 ? std::uint16_t{0} : static_cast<std::uint16_t>(port + config_.port_offset);
    sockaddr_in address = make_address(config_.network->local_address(config_.server()), wanted);
    socklen_t size = sizeof address;
    if (::bind(s, reinterpret_cast<const sockaddr *>(&address), size) != 0) {
        const int e = last_error();
        std::fprintf(stderr, "[net] port %u cannot be used (error %d)\n", wanted, e);
        if (in_use(e)) error = sockerr::kPortInUse;
        close_native(s);
        return kNoNativeSocket;
    }
    if (port == 0 && ::getsockname(s, reinterpret_cast<sockaddr *>(&address), &size) == 0) {
        port = static_cast<std::uint16_t>(ntohs(address.sin_port) - config_.port_offset);
    }
    error = 0;
    return s;
}

void DirectSockets::close_all() {
    for (const Socket &s : sockets_) abort_native(s.native);
    sockets_.clear();
    for (const Closing &c : closing_) abort_native(c.native);
    closing_.clear();
}

void DirectSockets::pump_writes() {
    std::erase_if(closing_, [](const Closing &c) {
        if (unacknowledged(c.native) > 0 && Clock::now() < c.deadline) return false;
        abort_native(c.native);
        return true;
    });
}

// ---------------------------------------------------------------- PDP

std::int64_t DirectSockets::pdp_create(std::uint16_t port) {
    if (port != 0 && std::any_of(sockets_.begin(), sockets_.end(), [port](const Socket &s) { return s.kind == Socket::Kind::Pdp && s.local_port == port; })) {
        return as_status(sockerr::kPortInUse);
    }
    Socket s; // Kind::Pdp
    std::uint32_t error = 0;
    s.native = bound_socket(SocketType::Udp, port, error);
    if (s.native == kNoNativeSocket) return as_status(error);
    nonblocking(s.native);
    s.local_port = port;
    const int id = add(s);
    if (id != 0) return id;
    close_native(s.native);
    return as_status(sockerr::kNoSpace);
}

std::uint32_t DirectSockets::pdp_delete(int id) {
    const Socket *s = find(id);
    if (s == nullptr || s->kind != Socket::Kind::Pdp) return sockerr::kInvalidSocketId;
    close_native(s->native);
    std::erase_if(sockets_, [id](const Socket &x) { return x.id == id; });
    return 0;
}

std::uint32_t DirectSockets::pdp_send(int id, const Mac &destination, std::uint16_t port, const std::uint8_t *data, std::uint32_t length) {
    const Socket *s = find(id);
    if (s == nullptr || s->kind != Socket::Kind::Pdp) return sockerr::kInvalidSocketId;
    if (port == 0) return sockerr::kInvalidPort;
    if (is_zero(destination)) return sockerr::kInvalidAddr;
    std::uint32_t ip = 0;
    if (!address_of(destination, ip)) return 0; // just left: a datagram to nobody is lost, not an error
    const sockaddr_in to = make_address(ip, static_cast<std::uint16_t>(port + config_.port_offset));
    const auto sent = ::sendto(s->native, reinterpret_cast<const char *>(data), static_cast<socklen_t>(length), kNoSignal,
                               reinterpret_cast<const sockaddr *>(&to), sizeof to);
    // Only a full buffer is worth another try. Anything else loses this datagram, as the air would.
    return sent < 0 && would_block(last_error()) ? sockerr::kWouldBlock : 0;
}

std::uint32_t DirectSockets::pdp_recv(int id, Mac &source, std::uint16_t &port, std::uint8_t *buffer, std::uint32_t &length) {
    const Socket *s = find(id);
    if (s == nullptr || s->kind != Socket::Kind::Pdp) return sockerr::kInvalidSocketId;
    static thread_local std::array<char, 65536> datagram;
    const auto room = static_cast<socklen_t>(datagram.size());
    for (int skipped = 0; skipped < kMaxSkipped; ++skipped) {
        sockaddr_in from{};
        socklen_t size = sizeof from;
        // Looked at first, and taken off the queue only once it is known to fit.
        const auto n = ::recvfrom(s->native, datagram.data(), room, MSG_PEEK, reinterpret_cast<sockaddr *>(&from), &size);
        if (n < 0) {
            if (transient(last_error())) continue; // what an unreachable player left
            return sockerr::kWouldBlock;
        }
        // From nobody in the hall (the game could not tell who sent it), or empty (PPSSPP sends those to open a path).
        const bool known = mac_of(from.sin_addr.s_addr, source);
        const auto bytes = static_cast<std::uint32_t>(n);
        if (known && bytes > length) { // it stays for a call with more room
            port = static_cast<std::uint16_t>(ntohs(from.sin_port) - config_.port_offset);
            length = bytes;
            return sockerr::kNotEnoughSpace;
        }
        (void)::recvfrom(s->native, datagram.data(), room, 0, nullptr, nullptr);
        if (!known || bytes == 0) continue;
        port = static_cast<std::uint16_t>(ntohs(from.sin_port) - config_.port_offset);
        std::memcpy(buffer, datagram.data(), bytes);
        length = bytes;
        return 0;
    }
    return sockerr::kWouldBlock;
}

// ---------------------------------------------------------------- PTP

std::int64_t DirectSockets::ptp_open(std::uint16_t source_port, const Mac &destination, std::uint16_t destination_port) {
    Socket s;
    std::uint32_t error = 0;
    s.kind = Socket::Kind::PtpClient;
    s.native = bound_socket(SocketType::Tcp, source_port, error);
    if (s.native == kNoNativeSocket) return as_status(error);
    tune_stream(s.native);
    s.local_port = source_port;
    s.peer = destination;
    s.peer_port = destination_port;
    const int id = add(s);
    if (id != 0) return id;
    close_native(s.native);
    return as_status(sockerr::kNoSpace);
}

std::int64_t DirectSockets::ptp_listen(std::uint16_t source_port) {
    if (source_port != 0 && std::any_of(sockets_.begin(), sockets_.end(), [&](const Socket &s) { return s.kind == Socket::Kind::PtpListen && s.local_port == source_port; })) {
        return as_status(sockerr::kPortInUse);
    }
    Socket s;
    std::uint32_t error = 0;
    s.kind = Socket::Kind::PtpListen;
    s.native = bound_socket(SocketType::Tcp, source_port, error);
    if (s.native == kNoNativeSocket) return as_status(error);
    tune_stream(s.native);
    if (::listen(s.native, kListenBacklog) != 0) {
        const int e = last_error();
        close_native(s.native);
        return as_status(in_use(e) ? sockerr::kPortInUse : sockerr::kNoSpace);
    }
    s.local_port = source_port;
    s.state = PtpState::Listen;
    const int id = add(s);
    if (id != 0) return id;
    close_native(s.native);
    return as_status(sockerr::kNoSpace);
}

// A socket that failed to connect cannot be used again everywhere: a new one takes its place on the same port.
void DirectSockets::reopen(Socket &s) {
    abort_native(s.native);
    std::uint32_t error = 0;
    s.native = bound_socket(SocketType::Tcp, s.local_port, error);
    if (s.native != kNoNativeSocket) tune_stream(s.native);
    s.state = PtpState::Closed;
    s.retry_at = Clock::now() + kConnectRetry;
}

bool DirectSockets::progress(Socket &s) {
    if (s.state == PtpState::Established) return true;
    if (s.state != PtpState::SynSent) return false;
    PollFd p{};
    p.fd = s.native;
    p.events = POLLOUT;
    if (poll_native(&p) <= 0) return false;
    int error = 0;
    socklen_t size = sizeof error;
    if (::getsockopt(s.native, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) != 0 || error != 0) {
        reopen(s); // nobody listens there yet
        return false;
    }
    s.state = PtpState::Established;
    return true;
}

std::uint32_t DirectSockets::ptp_connect(int id) {
    Socket *s = find(id);
    if (s == nullptr) return sockerr::kInvalidSocketId;
    if (s->kind != Socket::Kind::PtpClient) return sockerr::kNotOpened;
    if (progress(*s)) return 0;
    // Refused is "not yet", as in PPSSPP: the other player's game may open its side a moment later.
    if (s->state == PtpState::SynSent || Clock::now() < s->retry_at) return sockerr::kWouldBlock;
    if (s->native == kNoNativeSocket) {
        std::uint32_t error = 0;
        s->native = bound_socket(SocketType::Tcp, s->local_port, error);
        if (s->native == kNoNativeSocket) {
            s->retry_at = Clock::now() + kConnectRetry;
            return sockerr::kWouldBlock;
        }
        tune_stream(s->native);
    }
    std::uint32_t ip = 0;
    if (!address_of(s->peer, ip)) return sockerr::kInvalidAddr;
    const sockaddr_in to = make_address(ip, static_cast<std::uint16_t>(s->peer_port + config_.port_offset));
    if (::connect(s->native, reinterpret_cast<const sockaddr *>(&to), sizeof to) == 0 || connected(last_error())) {
        s->state = PtpState::Established;
        return 0;
    }
    if (connecting(last_error())) s->state = PtpState::SynSent;
    else reopen(*s);
    return sockerr::kWouldBlock;
}

std::int64_t DirectSockets::ptp_accept(int id, Mac &peer, std::uint16_t &port) {
    const Socket *s = find(id);
    if (s == nullptr) return as_status(sockerr::kInvalidSocketId);
    if (s->kind != Socket::Kind::PtpListen) return as_status(sockerr::kNotListened);
    sockaddr_in from{};
    socklen_t size = sizeof from;
    const auto native = static_cast<NativeSocket>(::accept(s->native, reinterpret_cast<sockaddr *>(&from), &size));
    if (native == kNoNativeSocket) return as_status(sockerr::kWouldBlock);
#if !defined(_WIN32)
    (void)::fcntl(native, F_SETFD, FD_CLOEXEC);
#endif
    Socket c;
    if (!mac_of(from.sin_addr.s_addr, c.peer)) { // not a player of this hall
        abort_native(native);
        return as_status(sockerr::kWouldBlock);
    }
    tune_stream(native);
    c.kind = Socket::Kind::PtpAccepted;
    c.native = native;
    c.local_port = s->local_port;
    c.peer_port = static_cast<std::uint16_t>(ntohs(from.sin_port) - config_.port_offset);
    c.state = PtpState::Established;
    const int new_id = add(c);
    if (new_id == 0) {
        abort_native(native);
        return as_status(sockerr::kNoSpace);
    }
    peer = c.peer;
    port = c.peer_port;
    return new_id;
}

std::uint32_t DirectSockets::ptp_send(int id, const std::uint8_t *data, std::uint32_t &length) {
    Socket *s = find(id);
    if (s == nullptr) return sockerr::kInvalidSocketId;
    if (!progress(*s)) return s->state == PtpState::SynSent ? sockerr::kWouldBlock : sockerr::kNotConnected;
    const auto sent = ::send(s->native, reinterpret_cast<const char *>(data), static_cast<socklen_t>(length), kNoSignal);
    if (sent > 0) { // part of it may have fitted: the game sends the rest, as with PPSSPP
        length = static_cast<std::uint32_t>(sent);
        return 0;
    }
    if (sent < 0 && would_block(last_error())) return sockerr::kWouldBlock;
    s->state = PtpState::Closed;
    return sockerr::kDisconnected;
}

std::uint32_t DirectSockets::ptp_recv(int id, std::uint8_t *buffer, std::uint32_t &length) {
    Socket *s = find(id);
    if (s == nullptr) return sockerr::kInvalidSocketId;
    // What arrived before the connection was lost can still be read.
    if (!progress(*s) && (s->state != PtpState::Closed || s->native == kNoNativeSocket || available(s->native) == 0)) {
        return s->state == PtpState::SynSent ? sockerr::kWouldBlock : sockerr::kNotConnected;
    }
    const auto n = ::recv(s->native, reinterpret_cast<char *>(buffer), static_cast<socklen_t>(length), 0);
    if (n > 0) {
        length = static_cast<std::uint32_t>(n);
        return 0;
    }
    if (n < 0 && would_block(last_error())) return sockerr::kWouldBlock;
    s->state = PtpState::Closed;
    return sockerr::kDisconnected;
}

std::uint32_t DirectSockets::ptp_flush(int id) {
    Socket *s = find(id);
    if (s == nullptr || s->kind == Socket::Kind::Pdp) return sockerr::kInvalidSocketId;
    return 0; // nothing is held back here (TCP_NODELAY)
}

std::uint32_t DirectSockets::ptp_close(int id) {
    const Socket *s = find(id);
    if (s == nullptr || s->kind == Socket::Kind::Pdp) return sockerr::kInvalidSocketId;
    if (s->native != kNoNativeSocket) {
        if (s->state == PtpState::Established && unacknowledged(s->native) > 0) closing_.push_back({s->native, Clock::now() + kCloseGrace});
        else abort_native(s->native);
    }
    std::erase_if(sockets_, [id](const Socket &x) { return x.id == id; });
    return 0;
}

std::vector<PtpStat> DirectSockets::ptp_stats() {
    std::vector<PtpStat> out;
    for (Socket &s : sockets_) {
        if (s.kind == Socket::Kind::Pdp) continue;
        (void)progress(s);
        PtpStat stat;
        stat.id = s.id;
        stat.local = config_.mac;
        stat.peer = s.peer;
        stat.local_port = s.local_port;
        stat.peer_port = s.peer_port;
        stat.state = s.state;
        if (s.kind != Socket::Kind::PtpListen && s.native != kNoNativeSocket) stat.recv_available = available(s.native);
        out.push_back(stat);
    }
    return out;
}

} // namespace mhf::psp::adhoc
