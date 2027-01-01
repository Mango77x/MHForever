// The direct sockets (HunterVerse): two players of this program with each other, and with a player that is plain UDP and
// TCP sockets, which is what PPSSPP is on the wire without a relay. Each has an address of its own in 127.0.0.0/8.

#include "direct_sockets.hpp"
#include "hunterverse.hpp"

#include "check.hpp"

#include <cstdio>
#include <functional>
#include <string>
#include <thread>

#if defined(_WIN32) || defined(__APPLE__)
int main() { // only 127.0.0.1 is there
    std::puts("direct sockets: skipped on this system");
    return 0;
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using namespace mhf::psp::adhoc;

std::uint32_t ip(const char *text) { return ::inet_addr(text); }
Mac mac(std::uint8_t last) { return Mac{0x02, 0x4D, 0x48, 0x46, 0x00, last}; }
const std::uint8_t *bytes(const char *s) { return reinterpret_cast<const std::uint8_t *>(s); }

std::vector<Peer> group(std::initializer_list<int> members) {
    std::vector<Peer> out;
    for (const int m : members) {
        Peer p;
        p.mac = mac(static_cast<std::uint8_t>(m));
        p.id = ip(("127.0.77." + std::to_string(m)).c_str());
        out.push_back(p);
    }
    return out;
}

struct Player {
    std::vector<Peer> peers;
    DirectSockets sockets;
    Player(int me, std::initializer_list<int> others)
        : peers(group(others)), sockets({std::make_shared<SystemNetwork>(ip(("127.0.77." + std::to_string(me)).c_str())),
                                         [] { return ip("127.0.77.99"); }, [this] { return peers; }, mac(static_cast<std::uint8_t>(me)), 0}) {}
};

bool eventually(const std::function<bool()> &done) {
    for (int i = 0; i < 300; ++i) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

// Another program's socket at 127.0.77.<who>:port.
int plain(int type, int who, std::uint16_t port) {
    const int s = ::socket(AF_INET, type, 0);
    const int on = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    timeval limit{3, 0};
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ip(("127.0.77." + std::to_string(who)).c_str());
    a.sin_port = htons(port);
    MHF_CHECK(::bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    return s;
}
sockaddr_in at(int who, std::uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ip(("127.0.77." + std::to_string(who)).c_str());
    a.sin_port = htons(port);
    return a;
}

void datagrams() {
    Player a(1, {2}), b(2, {1});
    const int sa = static_cast<int>(a.sockets.pdp_create(20001)), sb = static_cast<int>(b.sockets.pdp_create(20002));
    MHF_CHECK(sa > 0 && sb > 0);
    MHF_CHECK(a.sockets.pdp_create(20001) == as_status(sockerr::kPortInUse));
    Mac from{};
    std::uint16_t port = 0;
    std::uint8_t buffer[64];
    std::uint32_t n = sizeof buffer;
    MHF_CHECK(b.sockets.pdp_recv(sb, from, port, buffer, n) == sockerr::kWouldBlock);
    MHF_CHECK(a.sockets.pdp_send(sa, mac(2), 20002, bytes("hunt"), 4) == 0);
    n = 2; // no room: it stays
    MHF_CHECK(eventually([&] { n = 2; return b.sockets.pdp_recv(sb, from, port, buffer, n) == sockerr::kNotEnoughSpace; }));
    MHF_CHECK(n == 4);
    n = sizeof buffer;
    MHF_CHECK(b.sockets.pdp_recv(sb, from, port, buffer, n) == 0);
    MHF_CHECK(n == 4 && from == mac(1) && port == 20001 && std::string(buffer, buffer + 4) == "hunt");
    MHF_CHECK(a.sockets.pdp_send(sa, mac(9), 20002, bytes("gone"), 4) == 0); // a player who left
    MHF_CHECK(a.sockets.pdp_delete(sa) == 0 && a.sockets.pdp_delete(sa) == sockerr::kInvalidSocketId);
    MHF_CHECK(a.sockets.empty());
}

void datagrams_with_ppsspp() {
    Player a(1, {3});
    const int s = static_cast<int>(a.sockets.pdp_create(20011)), other = plain(SOCK_DGRAM, 3, 20012), stranger = plain(SOCK_DGRAM, 4, 20012);
    MHF_CHECK(a.sockets.pdp_send(s, mac(3), 20012, bytes("hello"), 5) == 0);
    char text[64];
    sockaddr_in from{};
    socklen_t size = sizeof from;
    MHF_CHECK(::recvfrom(other, text, sizeof text, 0, reinterpret_cast<sockaddr *>(&from), &size) == 5); // nothing added
    MHF_CHECK(from.sin_addr.s_addr == ip("127.0.77.1") && ntohs(from.sin_port) == 20011);
    const sockaddr_in to = at(1, 20011);
    (void)::sendto(stranger, "x", 1, 0, reinterpret_cast<const sockaddr *>(&to), sizeof to); // not in the hall: dropped
    (void)::sendto(other, "", 0, 0, reinterpret_cast<const sockaddr *>(&to), sizeof to);
    (void)::sendto(other, "reply", 5, 0, reinterpret_cast<const sockaddr *>(&to), sizeof to);
    Mac who{};
    std::uint16_t port = 0;
    std::uint8_t buffer[64];
    std::uint32_t n = 0;
    MHF_CHECK(eventually([&] { n = sizeof buffer; return a.sockets.pdp_recv(s, who, port, buffer, n) == 0; }));
    MHF_CHECK(n == 5 && who == mac(3) && port == 20012);
    ::close(other);
    ::close(stranger);
}

void streams() {
    Player a(1, {2}), b(2, {1});
    const int c = static_cast<int>(a.sockets.ptp_open(20021, mac(2), 20022));
    MHF_CHECK(c > 0);
    for (int i = 0; i < 20; ++i) { // nobody listens yet: not an error
        MHF_CHECK(a.sockets.ptp_connect(c) == sockerr::kWouldBlock);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const int l = static_cast<int>(b.sockets.ptp_listen(20022));
    MHF_CHECK(l > 0);
    MHF_CHECK(eventually([&] { return a.sockets.ptp_connect(c) == 0; }));
    Mac peer{};
    std::uint16_t port = 0;
    std::int64_t in = 0;
    MHF_CHECK(eventually([&] { return (in = b.sockets.ptp_accept(l, peer, port)) > 0; }));
    MHF_CHECK(peer == mac(1) && port == 20021);
    std::uint32_t n = 5;
    MHF_CHECK(a.sockets.ptp_send(c, bytes("quest"), n) == 0 && n == 5);
    MHF_CHECK(eventually([&] {
        for (const PtpStat &s : b.sockets.ptp_stats()) {
            if (s.id == in) return s.recv_available == 5 && s.state == PtpState::Established;
        }
        return false;
    }));
    std::uint8_t buffer[16];
    n = sizeof buffer;
    MHF_CHECK(b.sockets.ptp_recv(static_cast<int>(in), buffer, n) == 0 && n == 5);
    n = sizeof buffer;
    MHF_CHECK(b.sockets.ptp_recv(static_cast<int>(in), buffer, n) == sockerr::kWouldBlock);
    // What was sent just before the close arrives.
    n = 4;
    MHF_CHECK(a.sockets.ptp_send(c, bytes("last"), n) == 0);
    MHF_CHECK(a.sockets.ptp_close(c) == 0);
    a.sockets.pump_writes();
    MHF_CHECK(eventually([&] { n = sizeof buffer; return b.sockets.ptp_recv(static_cast<int>(in), buffer, n) == 0; }));
    MHF_CHECK(n == 4);
    MHF_CHECK(eventually([&] { a.sockets.pump_writes(); n = sizeof buffer; return b.sockets.ptp_recv(static_cast<int>(in), buffer, n) == sockerr::kDisconnected; }));
    // The same ports again at once, as for the next quest.
    MHF_CHECK(b.sockets.ptp_close(static_cast<int>(in)) == 0);
    const int again = static_cast<int>(a.sockets.ptp_open(20021, mac(2), 20022));
    MHF_CHECK(again > 0 && eventually([&] { return a.sockets.ptp_connect(again) == 0; }));
}

void streams_with_ppsspp() {
    Player a(1, {3});
    const int listening = plain(SOCK_STREAM, 3, 20032);
    MHF_CHECK(::listen(listening, 1) == 0);
    const int c = static_cast<int>(a.sockets.ptp_open(20031, mac(3), 20032));
    MHF_CHECK(eventually([&] { return a.sockets.ptp_connect(c) == 0; }));
    sockaddr_in from{};
    socklen_t size = sizeof from;
    const int other = ::accept(listening, reinterpret_cast<sockaddr *>(&from), &size);
    MHF_CHECK(other >= 0 && ntohs(from.sin_port) == 20031);
    std::uint32_t n = 3;
    char text[16];
    MHF_CHECK(a.sockets.ptp_send(c, bytes("abc"), n) == 0 && ::recv(other, text, sizeof text, 0) == 3);

    const int l = static_cast<int>(a.sockets.ptp_listen(20033)), stranger = plain(SOCK_STREAM, 4, 20034), friendly = plain(SOCK_STREAM, 3, 20034);
    const sockaddr_in to = at(1, 20033);
    Mac who{};
    std::uint16_t port = 0;
    MHF_CHECK(::connect(stranger, reinterpret_cast<const sockaddr *>(&to), sizeof to) == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    MHF_CHECK(a.sockets.ptp_accept(l, who, port) == as_status(sockerr::kWouldBlock)); // turned away
    MHF_CHECK(::connect(friendly, reinterpret_cast<const sockaddr *>(&to), sizeof to) == 0);
    MHF_CHECK(eventually([&] { return a.sockets.ptp_accept(l, who, port) > 0; }));
    MHF_CHECK(who == mac(3) && port == 20034);
    for (const int s : {listening, other, stranger, friendly}) ::close(s);
}

void hunterverse_server() {
    HunterVerse named(std::make_shared<SystemNetwork>(), "127.0.0.1:4000"), unnamed(std::make_shared<SystemNetwork>(), "");
    std::uint32_t address = 0;
    std::uint16_t port = 0;
    MHF_CHECK(named.server(address, port) && address == ip("127.0.0.1") && port == 4000 && named.server_address() == address);
    MHF_CHECK(!unnamed.server(address, port)); // no VPN of ours, no address: nothing to go by
    HunterVerse missing("/nonexistent/hunter.ovpn", "");
    MHF_CHECK(missing.network().state() == HostNetwork::State::Failed && !missing.status().empty());
    MHF_CHECK(missing.control_socket() == -1);
}

} // namespace

int main() {
    datagrams();
    datagrams_with_ppsspp();
    streams();
    streams_with_ppsspp();
    hunterverse_server();
    return mhf::test::finish("direct sockets");
}
#endif
