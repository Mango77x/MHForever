// Two players on HunterVerse from start to end: each brings its VPN up with a certificate file, logs in to the ad hoc
// server that is only there, meets the other in a group and plays over datagrams and a stream, straight to each other.
//
// Needs a server: hunterverse_server/run.sh starts one. MHF_HUNTERVERSE_TEST has the two certificate files, "a:b";
// without it the test is skipped.

#include "adhoc_link_aemu.hpp"
#include "direct_sockets.hpp"
#include "hle_net.hpp"
#include "hunterverse.hpp"

#include "check.hpp"

#include <atomic>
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

// What a game does, with the PSP's own calls, while Bob waits in the group: joins, writes to everyone, gets an answer.
void guest(mhf::psp::Runtime &rt, mhf::psp::Context &ctx) {
    constexpr std::uint32_t at = 0x08A00000u;
    auto &memory = rt.memory();
    const auto call = [&](const char *library, std::uint32_t nid, std::initializer_list<std::uint32_t> args) {
        const auto *f = rt.find_hle(library, nid);
        MHF_CHECK(f != nullptr);
        if (f == nullptr) return 0xFFFFFFFFu;
        std::size_t i = 4;
        for (const std::uint32_t a : args) ctx.gpr[i++] = a;
        f->handler(rt, ctx);
        return ctx.gpr[2];
    };
    const auto text = [&](std::uint32_t address, const char *value, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) memory.store8(static_cast<std::uint32_t>(address + i), static_cast<std::uint8_t>(i < std::strlen(value) ? value[i] : 0));
    };
    memory.store32(at, 0);
    text(at + 4, "ULTEST001", 9);
    for (std::uint32_t i = 0; i < 6; ++i) memory.store8(at + 64 + i, 0xFF);
    text(at + 80, "hello", 5);
    MHF_CHECK(call("sceNetAdhoc", 0xE1D621D7u, {}) == 0);                       // sceNetAdhocInit
    MHF_CHECK(call("sceNetAdhocctl", 0xE26F226Eu, {0x2000, 0x30, at}) == 0);     // sceNetAdhocctlInit
    MHF_CHECK(call("sceNet", 0x0BF0A3AEu, {at + 72}) == 0);                      // sceNetGetLocalEtherAddr
    const std::uint32_t pdp = call("sceNetAdhoc", 0x6F92741Bu, {at + 72, 10001, 0x2000, 0}); // sceNetAdhocPdpCreate
    // At the start the VPN may still be on its way: no socket yet.
    const auto receive = [&](std::uint32_t id) {
        memory.store32(at + 120, 64);
        return call("sceNetAdhoc", 0xDFE53E03u, {id, at + 96, at + 104, at + 128, at + 120, 100'000, 0}); // sceNetAdhocPdpRecv, which also waits
    };
    MHF_CHECK(static_cast<std::int32_t>(pdp) > 0);
    GroupName hall{};
    std::memcpy(hall.data(), "HALL", 4);
    MHF_CHECK(mhf::psp::hle::net_state(rt).adhocctl->connect(hall) == 0); // as sceUtilityNetconf, which the game joins with
    std::uint32_t result = 1;
    for (int i = 0; i < 100 && result != 0; ++i) {
        mhf::psp::hle::net_state(rt).host_outbox.push_back({1, 2, 3}); // MHForever's own message: not for PPSSPP players
        MHF_CHECK(call("sceNetAdhoc", 0xABED3790u, {pdp, at + 64, 10002, at + 80, 5, 0, 1}) == 0); // sceNetAdhocPdpSend, to everyone
        result = receive(pdp);
    }
    MHF_CHECK(result == 0 && memory.load32(at + 120) == 6 && memory.load8(at + 128) == 'a');
    MHF_CHECK(memory.load8(at + 96 + 5) == 2); // from Bob's MAC
    MHF_CHECK(call("sceNetAdhoc", 0x7F27BB5Eu, {pdp, 0}) == 0);      // sceNetAdhocPdpDelete
    MHF_CHECK(call("sceNetAdhocctl", 0x34401D65u, {}) == 0);         // sceNetAdhocctlDisconnect
}

void play_through_the_calls(const std::string &profile, const std::string &other, const std::string &host) {
    Player bob(other, host, "Bob", 2);
    MHF_CHECK(bob.wait([&] { return bob.library.online(); }));
    GroupName hall{};
    std::memcpy(hall.data(), "HALL", 4);
    MHF_CHECK(bob.library.connect(hall) == 0);
    MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Connected; }));
    const int socket = static_cast<int>(bob.sockets.pdp_create(10002));
    std::atomic<bool> stop = false;
    int heard = 0, strange = 0;
    std::thread answers([&] {
        while (!stop) {
            (void)bob.library.poll();
            std::uint8_t in[64];
            std::uint32_t n = sizeof in;
            Mac from{};
            std::uint16_t port = 0;
            if (bob.sockets.pdp_recv(socket, from, port, in, n) == 0) {
                ++heard;
                if (n != 5 || std::memcmp(in, "hello", 5) != 0) ++strange;
                (void)bob.sockets.pdp_send(socket, from, port, bytes("answer"), 6);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
    {
        mhf::psp::RuntimeOptions options;
        options.adhoc_server = HunterVerse::kName;
        options.hunterverse_profile = profile;
        options.hunterverse_host = host;
        options.adhoc_nickname = "Alice";
        options.adhoc_product_code = "ULTEST001";
        options.adhoc_mac = {0x02, 0x4D, 0x48, 0x46, 0x00, 1};
        mhf::psp::Runtime rt(options);
        rt.start_adhoc_network();
        std::this_thread::sleep_for(std::chrono::seconds(2)); // a game takes longer to get to its hall
        constexpr mhf::psp::FunctionEntry entry{0x08800000u, &guest};
        const mhf::psp::Program program{"hunterverse fixture", entry.address, 0, {&entry, 1}, {}};
        MHF_CHECK(rt.run(program, "ms0:/network-test") == 0);
        std::printf("through the PSP's calls: %s\n", rt.adhoc_network_status().c_str());
    }
    stop = true;
    answers.join();
    MHF_CHECK(heard > 0 && strange == 0);
}

} // namespace

void play(const std::string &first, const std::string &second, const std::string &host);

int main() {
    const char *files = std::getenv("MHF_HUNTERVERSE_TEST"), *given = std::getenv("MHF_HUNTERVERSE_TEST_HOST");
    const std::string both = files != nullptr ? files : "", host = given != nullptr ? given : "";
    const auto colon = both.find(':');
    if (colon == std::string::npos) {
        std::puts("hunterverse: no MHF_HUNTERVERSE_TEST, skipped");
        return 77;
    }
    play(both.substr(0, colon), both.substr(colon + 1), host);
    if (mhf::test::failure_count() == 0) play_through_the_calls(both.substr(0, colon), both.substr(colon + 1), host);
    return mhf::test::finish("hunterverse");
}

void play(const std::string &first, const std::string &second, const std::string &host) {
    const auto start = Clock::now();
    // One after the other: the control client does not allow two logins at the same time.
    Player alice(first, host, "Alice", 1);
    MHF_CHECK(alice.wait([&] { return alice.library.online(); }));
    std::printf("first player online after %.1f s: %s\n", std::chrono::duration<double>(Clock::now() - start).count(), alice.hunterverse->status().c_str());
    Player bob(second, host, "Bob", 2);
    MHF_CHECK(bob.wait([&] { return bob.library.online(); }));
    if (mhf::test::failure_count() != 0) return;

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
}
