// What an ad hoc server or another player sends is not to be trusted: an empty datagram must not hold up the ones after
// it, bytes that make no sense end the session and nothing else, and a server that never stops talking does not fill the
// memory. The server is a socket of this machine; no other is contacted.

#include "adhoc_link_aemu.hpp"
#include "adhoc_sockets.hpp"
#include "adhocctl.hpp"
#include "check.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace mhf::psp::adhoc;
using Bytes = std::vector<std::uint8_t>;
using Clock = std::chrono::steady_clock;

// Takes every connection, waits for the client's first bytes and sends `answer` (over and over with `endless`), then
// holds the connection until the end.
class Server {
public:
    Server(Bytes answer, bool endless = false) : answer_(std::move(answer)), endless_(endless) {
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof at;
        MHF_CHECK(::bind(listener_, reinterpret_cast<sockaddr *>(&at), sizeof at) == 0 && ::listen(listener_, 8) == 0);
        MHF_CHECK(::getsockname(listener_, reinterpret_cast<sockaddr *>(&at), &size) == 0);
        port = ntohs(at.sin_port);
        thread_ = std::thread([this] { run(); });
    }
    ~Server() {
        stop_ = true;
        thread_.join();
        ::close(listener_);
    }
    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    std::uint16_t port = 0;
    std::atomic<std::size_t> sent{0};

private:
    void run() {
        std::vector<int> clients;
        while (!stop_) {
            pollfd wait{listener_, POLLIN, 0};
            if (::poll(&wait, 1, 5) == 1) {
                const int client = ::accept(listener_, nullptr, nullptr);
                if (client < 0) continue;
                char hello[512];
                pollfd first{client, POLLIN, 0};
                if (::poll(&first, 1, 1000) == 1) (void)::recv(client, hello, sizeof hello, 0);
                put(client);
                clients.push_back(client);
            }
            if (endless_) {
                for (const int client : clients) put(client);
            }
        }
        for (const int client : clients) ::close(client);
    }
    void put(int client) {
        const auto n = ::send(client, answer_.data(), answer_.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) sent += static_cast<std::size_t>(n);
    }

    Bytes answer_;
    bool endless_;
    int listener_ = -1;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

void put32(Bytes &out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

// A datagram as the relay passes it on: address (8 bytes), port, size, data.
void datagram(Bytes &out, const Bytes &data) {
    out.insert(out.end(), {2, 0, 0, 0, 0, 7, 0, 0, 0x10, 0x27});
    put32(out, static_cast<std::uint32_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}

Sockets::Config relay(const Server &server) {
    Sockets::Config config;
    config.host = "127.0.0.1";
    config.relay_port = server.port;
    config.mac = {2, 0, 0, 0, 0, 1};
    return config;
}

// Receives for up to `ms`; true once something came, into `got`.
bool receive(Sockets &sockets, int id, Bytes &got, int ms) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    do {
        got.assign(2048, 0);
        auto length = static_cast<std::uint32_t>(got.size());
        Mac from{};
        std::uint16_t port = 0;
        const auto result = sockets.pdp_recv(id, from, port, got.data(), length);
        if (result == 0) {
            MHF_CHECK(length <= got.size());
            got.resize(std::min<std::size_t>(length, got.size()));
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (Clock::now() < end);
    return false;
}

} // namespace

int main() {
    // An empty datagram, then one with data: the data arrives.
    {
        Bytes stream;
        const Bytes hello{1, 2, 3, 4, 5};
        datagram(stream, {});
        datagram(stream, hello);
        datagram(stream, {});
        datagram(stream, {9});
        const Server server(stream);
        Sockets sockets(relay(server));
        const int id = static_cast<int>(sockets.pdp_create(2500));
        MHF_CHECK(id > 0);
        Bytes got;
        MHF_CHECK(receive(sockets, id, got, 3000) && got == hello);
        MHF_CHECK(receive(sockets, id, got, 1000) && got == Bytes{9});
        MHF_CHECK(!receive(sockets, id, got, 20));
    }

    // Datagrams and stream blocks with bytes changed, and plain noise.
    std::minstd_rand random(1);
    for (int round = 0; round < 24; ++round) {
        Bytes stream;
        for (int i = 0; i < 40; ++i) datagram(stream, Bytes(random() % 1500, static_cast<std::uint8_t>(i)));
        const std::size_t changes = round < 4 ? 0 : round < 16 ? 1 + random() % 8 : stream.size();
        for (std::size_t i = 0; i < changes; ++i) stream[random() % stream.size()] = static_cast<std::uint8_t>(random() >> 8);
        const Server server(stream);
        Sockets sockets(relay(server));
        const int id = static_cast<int>(sockets.pdp_create(2500));
        const auto ptp = sockets.ptp_open(3000, {2, 0, 0, 0, 0, 7}, 3001);
        MHF_CHECK(id > 0 && ptp > 0);
        Bytes got;
        int arrived = 0;
        const auto end = Clock::now() + std::chrono::milliseconds(60);
        while (Clock::now() < end) {
            arrived += receive(sockets, id, got, 1) ? 1 : 0;
            if (sockets.ptp_connect(static_cast<int>(ptp)) == 0) {
                got.assign(700, 0);
                auto length = static_cast<std::uint32_t>(got.size());
                if (sockets.ptp_recv(static_cast<int>(ptp), got.data(), length) == 0) MHF_CHECK(length <= got.size());
            }
        }
        if (changes == 0) MHF_CHECK(arrived >= 39); // one of random size 0 may be among them
    }

    // The control connection: noise, and packets that make sense in no order that does.
    for (int round = 0; round < 24; ++round) {
        Bytes stream(4000);
        for (auto &b : stream) b = static_cast<std::uint8_t>(round % 2 == 0 ? random() >> 8 : (random() >> 8) % 8);
        const Server server(stream);
        AemuLink::Config config;
        config.host = "127.0.0.1:" + std::to_string(server.port);
        config.product_code = "ULES01213";
        config.nickname = "test";
        config.mac = {2, 0, 0, 0, 0, 1};
        AemuLink link(config);
        Adhocctl control(&link);
        MHF_CHECK(control.init() == 0);
        (void)control.connect({'r', 'o', 'o', 'm'});
        const auto end = Clock::now() + std::chrono::milliseconds(40);
        while (Clock::now() < end) {
            (void)control.poll();
            if (control.idle()) (void)control.scan();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    // A server that never stops announcing groups, while the game does not listen: the queue has an end, and nothing of
    // it is lost (the rest waits in the connection).
    {
        Bytes stream;
        for (int i = 0; i < 2000; ++i) stream.insert(stream.end(), {4, 'h', 'a', 'l', 'l', 0, 0, 0, 0, 2, 0, 0, 0, 0, 9});
        const Server server(stream, true);
        AemuLink::Config config;
        config.host = "127.0.0.1:" + std::to_string(server.port);
        AemuLink link(config);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const auto first = link.take_events().size();
        MHF_CHECK(first > 0 && first <= AemuLink::kMaxQueued);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        MHF_CHECK(!link.take_events().empty()); // and it goes on
        MHF_CHECK(link.online());
    }
    return mhf::test::finish("test_adhoc_damaged");
}
