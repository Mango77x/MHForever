// The ad hoc control library against a real PSP ad hoc server (aemu_postoffice's reference server, or any other): two
// players log in, one creates a group, the other scans, finds it and joins; they see each other; one leaves.
//
// Then the sockets over the same server's relay: datagrams both ways (and one that does not fit), a stream between a listening
// socket and a connecting one, and the end of the stream when one side closes.
//
// Needs a server, so it only runs when MHF_ADHOC_TEST_SERVER is set ("host" or "host:port"); otherwise CTest reports it as skipped.
// The server must relay chat ("adhocctl_enable_chat" in aemu_postoffice's config.json, off by default).
// Not part of the game data tests: it uses made-up product codes and nicknames.

#include "adhoc_link_aemu.hpp"
#include "adhoc_sockets.hpp"
#include "adhocctl.hpp"

#include "check.hpp"
#include "network_probe.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace mhf::psp::adhoc;
using Clock = std::chrono::steady_clock;

struct Player {
    Player(const std::string &server, const char *nick, std::uint8_t last)
        : link([&] {
              AemuLink::Config c;
              c.host = server;
              c.product_code = "ULTEST001";
              c.nickname = nick;
              c.mac = Mac{0x02, 0x4D, 0x48, 0x46, 0x00, last};
              return c;
          }()),
          library(&link) {
        (void)library.init();
    }
    // Polls until `done` holds or the time runs out.
    bool wait(const std::function<bool()> &done, int seconds = 10) {
        const auto end = Clock::now() + std::chrono::seconds(seconds);
        while (Clock::now() < end) {
            events_seen += library.poll().size();
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return done();
    }
    AemuLink link;
    Adhocctl library;
    std::size_t events_seen = 0;
};

GroupName group(const char *name) {
    GroupName g{};
    std::memcpy(g.data(), name, std::min<std::size_t>(std::strlen(name), g.size()));
    return g;
}

} // namespace

int main() {
    const char *server = std::getenv("MHF_ADHOC_TEST_SERVER");
    if (server == nullptr || server[0] == '\0') {
        std::printf("psp_adhocctl_server: no MHF_ADHOC_TEST_SERVER, skipped\n");
        return 77;
    }

    // The aemu client does not allow two sessions to be created at the same time (it shares a table of slots), so the second
    // player starts once the first is logged in. In the game there is one.
    Player alice(server, "Alice", 1);
    MHF_CHECK(alice.wait([&] { return alice.library.online(); }));
    Player bob(server, "Bob", 2);
    MHF_CHECK(bob.wait([&] { return bob.library.online(); }));

    // Alice creates the group by joining it.
    const std::string name = "G" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch()).count() % 100000);
    MHF_CHECK(alice.library.connect(group(name.c_str())) == 0);
    MHF_CHECK(alice.wait([&] { return alice.library.state() == State::Connected; }));
    MHF_CHECK(alice.library.peers().empty());

    // Bob scans, finds the group, joins it.
    MHF_CHECK(bob.library.scan() == 0);
    MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Disconnected && !bob.library.groups().empty(); }));
    bool found = false;
    for (const ScanGroup &g : bob.library.groups()) found = found || g.name == group(name.c_str());
    MHF_CHECK(found);
    MHF_CHECK(bob.library.connect(group(name.c_str())) == 0);
    MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Connected; }));

    // They see each other.
    MHF_CHECK(bob.wait([&] { return bob.library.peers().size() == 1; }));
    MHF_CHECK(!bob.library.peers().empty() && bob.library.peers()[0].nickname == "Alice");
    MHF_CHECK(alice.wait([&] { return alice.library.peers().size() == 1; }));
    MHF_CHECK(!alice.library.peers().empty() && alice.library.peers()[0].nickname == "Bob");
    MHF_CHECK(!alice.library.peers().empty() && alice.library.peers()[0].mac == (Mac{0x02, 0x4D, 0x48, 0x46, 0x00, 2}));

    // The server's chat: to the others in the group, not back to who wrote it, the longest message whole.
    {
        const std::string longest = "\xC3\xA9" + std::string(kChatBytes - 2, 'x');
        std::vector<ChatMessage> heard;
        const auto hears = [&](std::size_t count) {
            return bob.wait([&] {
                for (auto &m : bob.library.take_chat()) heard.push_back(std::move(m));
                return heard.size() == count;
            });
        };
        MHF_CHECK(alice.library.send_chat("On y va ?"));
        MHF_CHECK(hears(1));
        // The server takes one message a second from a player, and answers a faster one with a message of its own.
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        MHF_CHECK(alice.library.send_chat(longest));
        MHF_CHECK(hears(2));
        MHF_CHECK(heard.size() == 2 && heard[0].nickname == "Alice" && heard[0].text == "On y va ?" && heard[1].text == longest);
        (void)alice.library.poll();
        MHF_CHECK(alice.library.take_chat().empty());
    }

    // Doing nothing keeps the connection: the server drops a client that is silent for 30 s, so the pings must be doing their job.
    if (std::getenv("MHF_ADHOC_TEST_KEEPALIVE") != nullptr) {
        const auto idle_end = Clock::now() + std::chrono::seconds(45);
        while (Clock::now() < idle_end) {
            alice.events_seen += alice.library.poll().size();
            bob.events_seen += bob.library.poll().size();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        MHF_CHECK(alice.library.state() == State::Connected && alice.library.online());
        MHF_CHECK(bob.library.state() == State::Connected && bob.library.online());
    }

    // Bob leaves; Alice notices.
    MHF_CHECK(bob.library.disconnect() == 0);
    MHF_CHECK(alice.wait([&] { return alice.library.peers().empty(); }));
    MHF_CHECK(alice.library.state() == State::Connected);

    // ---- sockets over the relay (the next port up from the server's)
    MHF_CHECK(bob.library.connect(group(name.c_str())) == 0);
    MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Connected; }));
    MHF_CHECK(alice.wait([&] { return alice.library.peers().size() == 1; }));
    std::string host;
    std::uint16_t port = 0;
    MHF_CHECK(AemuLink::split_address(server, host, port));
    const Mac alice_mac{0x02, 0x4D, 0x48, 0x46, 0x00, 1}, bob_mac{0x02, 0x4D, 0x48, 0x46, 0x00, 2};
    Sockets::Config alice_config, bob_config;
    alice_config.host = bob_config.host = host;
    alice_config.relay_port = bob_config.relay_port = static_cast<std::uint16_t>(port + 1);
    alice_config.mac = alice_mac;
    bob_config.mac = bob_mac;
    Sockets alice_net(alice_config), bob_net(bob_config);
    // Retries `attempt` until it answers (not "would block") or the time runs out.
    const auto until = [](const std::function<std::uint32_t()> &attempt, int seconds = 10) {
        const auto end = Clock::now() + std::chrono::seconds(seconds);
        std::uint32_t result = sockerr::kWouldBlock;
        while (Clock::now() < end) {
            result = attempt();
            if (result != sockerr::kWouldBlock) return result;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return result;
    };

    // Datagrams.
    const auto a_pdp = alice_net.pdp_create(1000), b_pdp = bob_net.pdp_create(2000);
    MHF_CHECK(a_pdp > 0 && b_pdp > 0);
    MHF_CHECK(alice_net.pdp_create(1000) == as_status(sockerr::kPortInUse));
    // A datagram sent before the other socket exists on the relay is lost, as on any UDP: give both a moment to log in.
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    const std::uint8_t hello[] = {'h', 'e', 'l', 'l', 'o'};
    MHF_CHECK(until([&] { return alice_net.pdp_send(static_cast<int>(a_pdp), bob_mac, 2000, hello, sizeof(hello)); }) == 0);
    std::uint8_t buffer[64] = {};
    Mac from{};
    std::uint16_t from_port = 0;
    std::uint32_t length = sizeof(buffer);
    MHF_CHECK(until([&] {
        length = sizeof(buffer);
        return bob_net.pdp_recv(static_cast<int>(b_pdp), from, from_port, buffer, length);
    }) == 0);
    MHF_CHECK(length == 5 && std::memcmp(buffer, "hello", 5) == 0 && from == alice_mac && from_port == 1000);
    // A datagram that does not fit says how big it is, and stays for a bigger buffer.
    const std::uint8_t big[40] = {1};
    MHF_CHECK(until([&] { return bob_net.pdp_send(static_cast<int>(b_pdp), alice_mac, 1000, big, sizeof(big)); }) == 0);
    std::uint8_t small[8] = {};
    length = sizeof(small);
    MHF_CHECK(until([&] {
        length = sizeof(small);
        return alice_net.pdp_recv(static_cast<int>(a_pdp), from, from_port, small, length);
    }) == sockerr::kNotEnoughSpace);
    MHF_CHECK(length == 40);
    length = sizeof(buffer);
    MHF_CHECK(alice_net.pdp_recv(static_cast<int>(a_pdp), from, from_port, buffer, length) == 0 && length == 40 && from_port == 2000);
    MHF_CHECK(alice_net.pdp_recv(static_cast<int>(a_pdp), from, from_port, buffer, length) == sockerr::kWouldBlock);

    // Synthetic PDP probes on one clock. Intentional omissions are tracked separately
    // from unsuccessful submissions and accepted probes not observed by the deadline.
    if (std::getenv("MHF_ADHOC_TEST_JITTER") != nullptr) {
        constexpr unsigned count = 60;
        mhf::test::ProbeSamples<count> delay, variation;
        std::array<bool, count> submitted{}, observed{};
        std::array<Clock::time_point, count> timestamps{};
        unsigned omitted = 0, blocked = 0, errors = 0, received = 0;
        std::optional<double> previous;
        const auto start = Clock::now();
        unsigned sequence = 0;
        while (Clock::now() < start + std::chrono::seconds(5)) {
            if (sequence < count && Clock::now() >= start + std::chrono::milliseconds(
                    33 * sequence + mhf::test::probe_delay_ms(sequence))) {
                const unsigned i = sequence++;
                if (mhf::test::omit_probe(i)) {
                    ++omitted;
                } else {
                    const std::uint8_t packet = static_cast<std::uint8_t>(i);
                    timestamps[i] = Clock::now();
                    const auto status = alice_net.pdp_send(static_cast<int>(a_pdp), bob_mac, 2000, &packet, 1);
                    if (status == 0) submitted[i] = true;
                    else if (status == sockerr::kWouldBlock) ++blocked;
                    else ++errors;
                }
            }
            // Bound work per iteration, even if unrelated datagrams arrive.
            for (unsigned n = 0; n < count; ++n) {
                std::uint8_t in[64]{};
                std::uint32_t got = sizeof(in);
                Mac who{};
                std::uint16_t who_port = 0;
                if (bob_net.pdp_recv(static_cast<int>(b_pdp), who, who_port, in, got) != 0) break;
                const unsigned i = in[0];
                if (got != 1 || who != alice_mac || who_port != 1000 ||
                    i >= count || !submitted[i] || observed[i]) continue;
                observed[i] = true;
                ++received;
                const double ms = std::chrono::duration<double, std::milli>(Clock::now() - timestamps[i]).count();
                delay.add(ms);
                if (previous) variation.add(std::abs(ms - *previous));
                previous = ms;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto accepted_count = static_cast<unsigned>(std::count(submitted.begin(), submitted.end(), true));
        std::printf("[PDP probes] scheduled=%u omitted=%u accepted=%u blocked=%u errors=%u observed=%u unobserved=%u\n",
                    sequence, omitted, accepted_count, blocked, errors, received, accepted_count - received);
        const auto report = [](const char *label, const auto &samples) {
            if (samples.size())
                std::printf("%s: n=%zu median=%.2f ms p95=%.2f ms\n", label, samples.size(),
                            *samples.percentile(0.5), *samples.percentile(0.95));
            else std::printf("%s: unavailable\n", label);
        };
        report("PDP application delivery delay", delay);
        report("PDP successive delay variation", variation);
        MHF_CHECK(sequence == count && omitted == 12);
        MHF_CHECK(errors == 0 && received > 0);
        if (std::getenv("MHF_ADHOC_TEST_STRICT") != nullptr)
            MHF_CHECK(accepted_count == count - omitted && received == accepted_count);
    }

    // A stream: Bob listens, Alice opens and connects, Bob accepts; both talk; Alice closes, Bob sees it end.
    const auto listener = bob_net.ptp_listen(3000);
    MHF_CHECK(listener > 0);
    const auto client = alice_net.ptp_open(0, bob_mac, 3000);
    MHF_CHECK(client > 0);
    // The pairing needs both sides at it: Alice connects while Bob accepts.
    std::int64_t accepted = 0;
    Mac peer{};
    std::uint16_t peer_port = 0;
    bool connected = false;
    const auto end = Clock::now() + std::chrono::seconds(15);
    while (Clock::now() < end && (!connected || accepted <= 0)) {
        if (!connected) connected = alice_net.ptp_connect(static_cast<int>(client)) == 0;
        if (accepted <= 0) {
            const auto r = bob_net.ptp_accept(static_cast<int>(listener), peer, peer_port);
            if (r > 0) accepted = r;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    MHF_CHECK(connected && accepted > 0);
    MHF_CHECK(peer == alice_mac);
    std::uint32_t sent = 4;
    MHF_CHECK(alice_net.ptp_send(static_cast<int>(client), reinterpret_cast<const std::uint8_t *>("ping"), sent) == 0 && sent == 4);
    length = sizeof(buffer);
    MHF_CHECK(until([&] {
        length = sizeof(buffer);
        return bob_net.ptp_recv(static_cast<int>(accepted), buffer, length);
    }) == 0);
    MHF_CHECK(length == 4 && std::memcmp(buffer, "ping", 4) == 0);
    sent = 4;
    MHF_CHECK(bob_net.ptp_send(static_cast<int>(accepted), reinterpret_cast<const std::uint8_t *>("pong"), sent) == 0);
    length = sizeof(buffer);
    MHF_CHECK(until([&] {
        length = sizeof(buffer);
        return alice_net.ptp_recv(static_cast<int>(client), buffer, length);
    }) == 0);
    MHF_CHECK(length == 4 && std::memcmp(buffer, "pong", 4) == 0);
    // Delay the reader, then verify the entire stream across partial sends and receives.
    if (connected && accepted > 0) {
        std::vector<std::uint8_t> expected(256 * 1024), received(expected.size());
        std::uint32_t pattern = 1;
        for (auto &byte : expected) {
            pattern = pattern * 1664525u + 1013904223u;
            byte = static_cast<std::uint8_t>(pattern >> 24);
        }
        std::size_t written = 0, read = 0;
        unsigned send_blocked = 0, recv_blocked = 0;
        std::uint32_t peak_pending = 0;
        const auto transfer_start = Clock::now();
        const auto resume = Clock::now() + std::chrono::milliseconds(250);
        const auto deadline = resume + std::chrono::seconds(15);
        while (read < received.size() && Clock::now() < deadline) {
            if (written < expected.size()) {
                auto count = static_cast<std::uint32_t>(std::min<std::size_t>(written < 128 ? 7 : 8192, expected.size() - written));
                const auto status = alice_net.ptp_send(static_cast<int>(client), expected.data() + written, count);
                MHF_CHECK(status == 0 || status == sockerr::kWouldBlock);
                if (status == 0) written += count;
                else if (status == sockerr::kWouldBlock) ++send_blocked;
                else break;
            }
            // Pending local frame bytes, not kernel queue occupancy.
            for (const auto &stat : alice_net.ptp_stats())
                peak_pending = std::max(peak_pending, stat.send_pending);
            alice_net.pump_writes();
            if (Clock::now() >= resume) {
                auto count = static_cast<std::uint32_t>(std::min<std::size_t>(4093, received.size() - read));
                const auto status = bob_net.ptp_recv(static_cast<int>(accepted), received.data() + read, count);
                MHF_CHECK(status == 0 || status == sockerr::kWouldBlock);
                if (status == 0) read += count;
                else if (status == sockerr::kWouldBlock) ++recv_blocked;
                else break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::printf("[PTP transfer] sent=%zu received=%zu send_would_block=%u recv_would_block=%u peak_pending_frame_bytes=%u elapsed_ms=%.2f\n",
                    written, read, send_blocked, recv_blocked, peak_pending,
                    std::chrono::duration<double, std::milli>(Clock::now() - transfer_start).count());
        MHF_CHECK(written == expected.size() && read == received.size() && received == expected);
    }
    MHF_CHECK(bob_net.ptp_stats().size() == 2); // the listener and the connection
    length = 6;
    MHF_CHECK(alice_net.ptp_send(client, reinterpret_cast<const std::uint8_t *>("ending"), length) == 0 && length == 6);
    MHF_CHECK(until([&] {
        const auto stats = bob_net.ptp_stats();
        return std::any_of(stats.begin(), stats.end(), [&](const PtpStat &s) {
            return s.id == accepted && s.recv_available == 6;
        }) ? 0u : sockerr::kWouldBlock;
    }) == 0);
    MHF_CHECK(alice_net.ptp_close(static_cast<int>(client)) == 0);
    // A flush that observes the closed peer must also update the guest-visible socket state.
    MHF_CHECK(until([&] {
        const auto status = bob_net.ptp_flush(static_cast<int>(accepted));
        return status == 0 ? sockerr::kWouldBlock : status;
    }) == sockerr::kDisconnected);
    const auto stats = bob_net.ptp_stats();
    const auto connection = std::find_if(stats.begin(), stats.end(), [&](const PtpStat &s) { return s.id == accepted; });
    MHF_CHECK(connection != stats.end() && connection->state == PtpState::Closed);
    length = 2;
    MHF_CHECK(bob_net.ptp_recv(accepted, buffer, length) == 0 && length == 2);
    length = 4;
    MHF_CHECK(bob_net.ptp_recv(accepted, buffer + 2, length) == 0 && length == 4);
    MHF_CHECK(std::memcmp(buffer, "ending", 6) == 0);
    length = sizeof(buffer);
    MHF_CHECK(until([&] {
        length = sizeof(buffer);
        return bob_net.ptp_recv(static_cast<int>(accepted), buffer, length);
    }) == sockerr::kNotConnected);
    MHF_CHECK(bob_net.ptp_close(static_cast<int>(accepted)) == 0 && bob_net.ptp_close(static_cast<int>(listener)) == 0);
    MHF_CHECK(alice_net.pdp_delete(static_cast<int>(a_pdp)) == 0 && alice_net.pdp_delete(static_cast<int>(a_pdp)) == sockerr::kInvalidSocketId);

    // Three clients in the same hall, with a departure and explicit rejoin.
    {
        Player carol(server, "Carol", 4);
        MHF_CHECK(carol.wait([&] { return carol.library.online(); }));
        MHF_CHECK(carol.library.connect(group(name.c_str())) == 0);
        for (Player *p : {&alice, &bob, &carol})
            MHF_CHECK(p->wait([&] { return p->library.state() == State::Connected && p->library.peers().size() == 2; }));
        MHF_CHECK(carol.library.disconnect() == 0);
        for (Player *p : {&alice, &bob})
            MHF_CHECK(p->wait([&] { return p->library.peers().size() == 1; }));
        MHF_CHECK(carol.wait([&] { return carol.library.state() == State::Disconnected; }));
        MHF_CHECK(carol.library.connect(group(name.c_str())) == 0);
        for (Player *p : {&alice, &bob, &carol})
            MHF_CHECK(p->wait([&] { return p->library.state() == State::Connected && p->library.peers().size() == 2; }));
        // Destroy the connected control session without a hall leave.
    }
    for (Player *p : {&alice, &bob})
        MHF_CHECK(p->wait([&] { return p->library.peers().size() == 1; }));
    {
        // A fresh login with the same identity must be able to join again.
        Player carol(server, "Carol", 4);
        MHF_CHECK(carol.wait([&] { return carol.library.online(); }));
        MHF_CHECK(carol.library.connect(group(name.c_str())) == 0);
        for (Player *p : {&alice, &bob, &carol})
            MHF_CHECK(p->wait([&] { return p->library.state() == State::Connected && p->library.peers().size() == 2; }));
        MHF_CHECK(carol.library.disconnect() == 0);
        for (Player *p : {&alice, &bob})
            MHF_CHECK(p->wait([&] { return p->library.peers().size() == 1; }));
    }

    // ---- a private room (docs/14-rooms-and-friends.md section 3): Alice and Bob share a room code and meet in a hall;
    // Carol, in the public halls, does not see it, and joining the hall of the same number puts her somewhere else.
    {
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch()).count();
        const std::string code = "TEST" + std::to_string(1000 + now % 9000);
        const std::string hall = "MHP2Q0" + std::to_string(10 + now % 14);
        const HallPrefix prefix = {'M', 'H', 'P', '2', 'Q', '0'};
        MHF_CHECK(alice.library.disconnect() == 0 && bob.library.disconnect() == 0); // both left the group of the sockets
        (void)alice.wait([&] { return false; }, 1);
        (void)bob.wait([&] { return false; }, 1);
        for (Player *p : {&alice, &bob}) {
            p->library.set_room(code);
            p->library.add_hall_prefix(prefix);
        }
        MHF_CHECK(alice.library.room() == code);

        MHF_CHECK(alice.library.connect(group(hall.c_str())) == 0);
        MHF_CHECK(alice.wait([&] { return alice.library.state() == State::Connected; }));

        MHF_CHECK(bob.library.scan() == 0);
        MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Disconnected && !bob.library.groups().empty(); }));
        MHF_CHECK(bob.library.groups().size() == 1 && bob.library.groups()[0].name == group(hall.c_str()));
        MHF_CHECK(bob.library.connect(group(hall.c_str())) == 0);
        MHF_CHECK(bob.wait([&] { return bob.library.state() == State::Connected && bob.library.peers().size() == 1; }));
        MHF_CHECK(!bob.library.peers().empty() && bob.library.peers()[0].nickname == "Alice");

        Player carol(server, "Carol", 3);
        MHF_CHECK(carol.wait([&] { return carol.library.online(); }));
        carol.library.add_hall_prefix(prefix);
        MHF_CHECK(carol.library.scan() == 0);
        MHF_CHECK(carol.wait([&] { return carol.library.state() == State::Disconnected && !carol.library.groups().empty(); }));
        bool sees_hall = false, sees_private = false;
        for (const ScanGroup &g : carol.library.groups()) {
            sees_hall = sees_hall || g.name == group(hall.c_str());
            sees_private = sees_private || g.name == private_name(code, group(hall.c_str()));
        }
        MHF_CHECK(!sees_hall && sees_private); // the server has the group, under a name her game never asks for
        MHF_CHECK(carol.library.connect(group(hall.c_str())) == 0);
        MHF_CHECK(carol.wait([&] { return carol.library.state() == State::Connected; }));
        MHF_CHECK(carol.wait([&] { return false; }, 2) || carol.library.peers().empty());
        MHF_CHECK(alice.wait([&] { return alice.library.peers().size() == 1; })); // Bob, and not Carol
        MHF_CHECK(!alice.library.peers().empty() && alice.library.peers()[0].nickname == "Bob");
        MHF_CHECK(carol.library.disconnect() == 0 && alice.library.disconnect() == 0 && bob.library.disconnect() == 0);
    }

    return mhf::test::finish("psp_adhocctl_server");
}
