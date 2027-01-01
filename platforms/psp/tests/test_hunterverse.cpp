// Two players on HunterVerse from start to end: each brings its VPN up with a certificate file, logs in to the ad hoc
// server that is only there, meets the other in a group and plays over datagrams and a stream, straight to each other.
//
// Needs a server: hunterverse_server/run.sh starts one. MHF_HUNTERVERSE_TEST has the two certificate files, "a:b";
// without it the test is skipped.

#include "adhoc_link_aemu.hpp"
#include "direct_sockets.hpp"
#include "hunterverse.hpp"

#include "check.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

namespace {

using namespace mhf::psp::adhoc;
using Clock = std::chrono::steady_clock;

struct Player {
    Mac mac;
    std::shared_ptr<HunterVerse> hunterverse;
    AemuLink link;
    Adhocctl library;
    DirectSockets sockets;

    Player(const std::string &profile, const std::string &host, const char *nick, std::uint8_t last)
        : mac{0x02, 0x4D, 0x48, 0x46, 0x00, last}, hunterverse(std::make_shared<HunterVerse>(profile, host)), link([&] {
              AemuLink::Config c;
              c.hunterverse = hunterverse;
              c.product_code = "ULTEST001";
              c.nickname = nick;
              c.mac = mac;
              return c;
          }()),
          library(&link),
          sockets({hunterverse->shared_network(), [this] { return hunterverse->server_address(); }, [this] { return library.peers(); }, mac, 0}) {
        (void)library.init();
    }
    bool wait(const std::function<bool()> &done, int seconds = 20) {
        const auto end = Clock::now() + std::chrono::seconds(seconds);
        while (Clock::now() < end) {
            (void)library.poll();
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return done();
    }
};

const std::uint8_t *bytes(const char *s) { return reinterpret_cast<const std::uint8_t *>(s); }

} // namespace

int main() {
    const char *files = std::getenv("MHF_HUNTERVERSE_TEST"), *given = std::getenv("MHF_HUNTERVERSE_TEST_HOST");
    const std::string both = files != nullptr ? files : "", host = given != nullptr ? given : "";
    const auto colon = both.find(':');
    if (colon == std::string::npos) {
        std::puts("hunterverse: no MHF_HUNTERVERSE_TEST, skipped");
        return 77;
    }
    const auto start = Clock::now();
    // One after the other: the control client does not allow two logins at the same time.
    Player alice(both.substr(0, colon), host, "Alice", 1);
    MHF_CHECK(alice.wait([&] { return alice.library.online(); }));
    std::printf("first player online after %.1f s: %s\n", std::chrono::duration<double>(Clock::now() - start).count(), alice.hunterverse->status().c_str());
    Player bob(both.substr(colon + 1), host, "Bob", 2);
    MHF_CHECK(bob.wait([&] { return bob.library.online(); }));
    if (mhf::test::failure_count() != 0) return mhf::test::finish("hunterverse");

    GroupName hall{};
    std::memcpy(hall.data(), "HALL", 4);
    MHF_CHECK(alice.library.connect(hall) == 0);
    MHF_CHECK(alice.wait([&] { return alice.library.state() == State::Connected; }));
    MHF_CHECK(bob.library.scan() == 0);
    MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Disconnected && !bob.library.groups().empty(); }));
    MHF_CHECK(bob.library.connect(hall) == 0);
    MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Connected && bob.library.peers().size() == 1; }));
    MHF_CHECK(alice.wait([&] { return alice.library.peers().size() == 1; }));
    // The server gave out the address the other has on the VPN: what PPSSPP players need to reach us.
    MHF_CHECK(!alice.library.peers().empty() && alice.library.peers()[0].id == bob.hunterverse->network().local_address(0));
    MHF_CHECK(!bob.library.peers().empty() && bob.library.peers()[0].id == alice.hunterverse->network().local_address(0));

    // Datagrams, both ways, up to one that the VPN has to split.
    const int a = static_cast<int>(alice.sockets.pdp_create(10001)), b = static_cast<int>(bob.sockets.pdp_create(10002));
    MHF_CHECK(a > 0 && b > 0);
    std::uint8_t out[4000], in[4096];
    for (std::size_t i = 0; i < sizeof out; ++i) out[i] = static_cast<std::uint8_t>(i * 7);
    for (const std::uint32_t size : {1u, 100u, 1400u, 4000u}) {
        Mac from{};
        std::uint16_t port = 0;
        std::uint32_t n = 0;
        MHF_CHECK(alice.sockets.pdp_send(a, bob.mac, 10002, out, size) == 0);
        MHF_CHECK(bob.wait([&] { n = sizeof in; return bob.sockets.pdp_recv(b, from, port, in, n) == 0; }, 5));
        MHF_CHECK(n == size && from == alice.mac && port == 10001 && std::memcmp(in, out, size) == 0);
        MHF_CHECK(bob.sockets.pdp_send(b, alice.mac, 10001, out, size) == 0);
        MHF_CHECK(alice.wait([&] { n = sizeof in; return alice.sockets.pdp_recv(a, from, port, in, n) == 0; }, 5));
        MHF_CHECK(n == size && from == bob.mac && port == 10002);
    }

    // A stream.
    const int listen = static_cast<int>(alice.sockets.ptp_listen(10003)), c = static_cast<int>(bob.sockets.ptp_open(10004, alice.mac, 10003));
    MHF_CHECK(listen > 0 && c > 0);
    MHF_CHECK(bob.wait([&] { return bob.sockets.ptp_connect(c) == 0; }, 5));
    Mac from{};
    std::uint16_t port = 0;
    std::int64_t accepted = 0;
    MHF_CHECK(alice.wait([&] { return (accepted = alice.sockets.ptp_accept(listen, from, port)) > 0; }, 5));
    MHF_CHECK(from == bob.mac && port == 10004);
    std::uint32_t n = 5;
    MHF_CHECK(bob.sockets.ptp_send(c, bytes("quest"), n) == 0 && n == 5);
    MHF_CHECK(alice.wait([&] { n = sizeof in; return alice.sockets.ptp_recv(static_cast<int>(accepted), in, n) == 0; }, 5));
    MHF_CHECK(n == 5 && std::memcmp(in, "quest", 5) == 0);
    std::printf("%s\n", bob.hunterverse->status().c_str());
    return mhf::test::finish("hunterverse");
}
