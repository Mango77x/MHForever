// The ad hoc control library as a state machine (no network, no guest): joining a group, the peers the server announces,
// scans, handlers and what happens when the server goes away. Plus the address parsing of the server link.

#include "adhoc_link_aemu.hpp"
#include "adhocctl.hpp"
#include "relay_writer.hpp"

#include <algorithm>

#include "check.hpp"
#include "mhf/psp/runtime.hpp"

#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace {

using namespace mhf::psp::adhoc;

// A server that says what the test tells it to.
class FakeLink final : public AdhocLink {
public:
    void request_connect(const GroupName &group) override { connects.push_back(group); }
    void request_disconnect() override { ++disconnects; }
    void request_scan() override { ++scans; }
    void request_chat(const std::string &message) override { chats.push_back(message); }
    std::vector<LinkEvent> take_events() override {
        std::vector<LinkEvent> out;
        out.swap(queued);
        return out;
    }
    [[nodiscard]] bool online() const override { return up; }

    LinkEvent &say(LinkEvent::Kind kind) {
        queued.emplace_back();
        queued.back().kind = kind;
        return queued.back();
    }

    std::vector<GroupName> connects;
    std::vector<std::string> chats;
    int disconnects = 0, scans = 0;
    bool up = true;
    std::vector<LinkEvent> queued;
};

GroupName group(const char *name) {
    GroupName g{};
    std::memcpy(g.data(), name, std::min<std::size_t>(std::strlen(name), g.size()));
    return g;
}

Mac mac(std::uint8_t last) { return Mac{0x02, 0, 0, 0, 0, last}; }

} // namespace

int main() {
    // Discover writes its result after the timeout in the PSP parameter block.
    {
        mhf::psp::Runtime rt;
        mhf::psp::Context ctx{};
        const auto call = [&](std::uint32_t nid) {
            const auto *function = rt.find_hle("sceNetAdhocDiscover", nid);
            MHF_CHECK(function != nullptr);
            if (function) function->handler(rt, ctx);
            MHF_CHECK(ctx.gpr[2] == 0);
        };
        constexpr std::uint32_t params = 0x08A00000u;
        auto &memory = rt.memory();
        memory.store32(params + 12, 60);          // timeout in seconds
        memory.store32(params + 16, 0xDEADBEEF); // result, set on completion
        ctx.gpr[4] = params;
        call(0x941B3877u); // InitStart
        MHF_CHECK(memory.load32(params + 12) == 60);
        MHF_CHECK(memory.load32(params + 16) == 0xDEADBEEF);
        call(0xA423A21Bu); // RequestSuspend
        call(0x52DE1B97u); // Update
        MHF_CHECK(memory.load32(params + 12) == 60);
        MHF_CHECK(memory.load32(params + 16) == 1); // cancelled
    }

    // Nothing works before sceNetAdhocctlInit; Init works once.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.connect(group("room")) == error::kNotInitialized);
        MHF_CHECK(c.scan() == error::kNotInitialized);
        MHF_CHECK(c.add_handler(0x08800000u, 1) == static_cast<std::int64_t>(error::kNotInitialized));
        MHF_CHECK(c.init() == 0);
        MHF_CHECK(c.init() == error::kAlreadyInitialized);
        MHF_CHECK(c.state() == State::Disconnected);
        MHF_CHECK(c.term() == 0 && !c.initialized());
    }

    // Handlers: ids, the limit, removal.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        for (int i = 0; i < 4; ++i) MHF_CHECK(c.add_handler(0x08800000u + static_cast<std::uint32_t>(i), 7) == i);
        MHF_CHECK(c.add_handler(0x08900000u, 7) == static_cast<std::int64_t>(error::kTooManyHandlers));
        MHF_CHECK(c.del_handler(1) == 0);
        MHF_CHECK(c.del_handler(1) == error::kIdNotFound);
        MHF_CHECK(c.handlers().size() == 3);
        MHF_CHECK(c.add_handler(0x08900000u, 9) == 4); // ids are not reused
    }

    // Joining a group: peers come before the server says the join is done; then the handlers hear CONNECT.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        MHF_CHECK(c.connect(group("PSP_GRP")) == 0);
        MHF_CHECK(link.connects.size() == 1 && link.connects[0] == group("PSP_GRP"));
        MHF_CHECK(c.connect(group("other")) == error::kAlreadyConnected); // a join is under way
        MHF_CHECK(c.poll().empty() && c.state() == State::Disconnected);

        auto &first = link.say(LinkEvent::Kind::Connect);
        first.mac = mac(1);
        first.nickname = "Rathalos";
        first.id = 10;
        auto &second = link.say(LinkEvent::Kind::Connect);
        second.mac = mac(2);
        second.nickname = "Rathian";
        second.id = 11;
        link.say(LinkEvent::Kind::LeaderMac).mac = mac(1);
        const auto notes = c.poll();
        MHF_CHECK(notes.size() == 1 && notes[0].event == kEventConnect && notes[0].error == 0);
        MHF_CHECK(c.state() == State::Connected);
        MHF_CHECK(c.peers().size() == 2 && c.peers()[0].nickname == "Rathalos" && c.peers()[1].mac == mac(2));
        MHF_CHECK(c.leader() == mac(1));
        MHF_CHECK(c.connect(group("PSP_GRP")) == error::kAlreadyConnected);
        MHF_CHECK(c.scan() == error::kAlreadyConnected);

        // A peer that is already known is updated, not repeated; one that leaves is removed.
        auto &again = link.say(LinkEvent::Kind::Connect);
        again.mac = mac(2);
        again.nickname = "Rathian II";
        again.id = 11;
        link.say(LinkEvent::Kind::Disconnect).id = 10;
        MHF_CHECK(c.poll().empty());
        MHF_CHECK(c.peers().size() == 1 && c.peers()[0].nickname == "Rathian II");

        // Leaving: the handlers hear DISCONNECT on the next poll, and the group is empty.
        MHF_CHECK(c.disconnect() == 0);
        MHF_CHECK(link.disconnects == 1 && c.state() == State::Disconnected && c.peers().empty());
        const auto left = c.poll();
        MHF_CHECK(left.size() == 1 && left[0].event == kEventDisconnect);
    }

    // Another server (another link) takes over only while in no group, joining none and not scanning; the handlers stay
    // and the next join goes to the new one.
    {
        FakeLink first, second;
        Adhocctl c(&first);
        MHF_CHECK(c.init() == 0);
        MHF_CHECK(c.add_handler(0x08800000u, 1) == 0);
        MHF_CHECK(c.idle() && c.set_link(&second));
        MHF_CHECK(c.connect(group("PSP_GRP")) == 0);
        MHF_CHECK(first.connects.empty() && second.connects.size() == 1);
        MHF_CHECK(!c.idle() && !c.set_link(&first)); // joining
        second.say(LinkEvent::Kind::Connect).mac = mac(1);
        second.say(LinkEvent::Kind::LeaderMac).mac = mac(1);
        MHF_CHECK(c.poll().size() == 1 && c.state() == State::Connected);
        MHF_CHECK(!c.set_link(&first)); // in a group
        MHF_CHECK(c.disconnect() == 0);
        MHF_CHECK(c.scan() == 0 && !c.set_link(&first)); // scanning
        second.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.idle() && c.set_link(&first) && c.handlers().size() == 1 && c.groups().empty());
        MHF_CHECK(c.scan() == 0 && first.scans == 1);
    }

    // A scan lists the groups the server knows, once it says it is complete; the group list survives until the next scan.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        MHF_CHECK(c.scan() == 0 && link.scans == 1 && c.state() == State::Scanning);
        MHF_CHECK(c.scan() == error::kBusy);
        auto &g1 = link.say(LinkEvent::Kind::Scan);
        g1.group = group("AAA");
        g1.mac = mac(5);
        auto &g2 = link.say(LinkEvent::Kind::Scan);
        g2.group = group("BBB");
        g2.mac = mac(6);
        MHF_CHECK(c.poll().empty());
        link.say(LinkEvent::Kind::ScanComplete);
        const auto notes = c.poll();
        MHF_CHECK(notes.size() == 1 && notes[0].event == kEventScan);
        MHF_CHECK(c.state() == State::Disconnected && c.groups().size() == 2 && c.groups()[1].leader == mac(6));
        // Scan results that arrive when no scan is running are ignored.
        link.say(LinkEvent::Kind::Scan).group = group("CCC");
        MHF_CHECK(c.poll().empty() && c.groups().size() == 2);
    }

    // A cancelled request can still send untagged scan packets on the same link.
    for (bool reinitialize : {false, true}) {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0 && c.scan() == 0);
        if (reinitialize) {
            MHF_CHECK(c.term() == 0 && c.init() == 0);
        } else {
            MHF_CHECK(c.disconnect() == 0);
        }
        MHF_CHECK(c.scan() == error::kBusy && link.scans == 1);
        link.say(LinkEvent::Kind::Scan).group = group("OLD");
        link.say(LinkEvent::Kind::ScanComplete);
        MHF_CHECK(c.poll().empty() && c.groups().empty());
        MHF_CHECK(c.scan() == 0 && link.scans == 2);
        link.say(LinkEvent::Kind::Scan).group = group("NEW");
        link.say(LinkEvent::Kind::ScanComplete);
        MHF_CHECK(c.poll().size() == 1);
        MHF_CHECK(c.groups().size() == 1 && c.groups().front().name == group("NEW"));
    }
    // Losing the server: a group in progress ends with DISCONNECT, a scan with SCAN.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0 && c.connect(group("PSP_GRP")) == 0);
        link.say(LinkEvent::Kind::LeaderMac).mac = mac(1);
        MHF_CHECK(c.poll().size() == 1 && c.state() == State::Connected);
        link.say(LinkEvent::Kind::Error);
        const auto notes = c.poll();
        MHF_CHECK(notes.size() == 1 && notes[0].event == kEventDisconnect && c.state() == State::Disconnected);
        MHF_CHECK(c.scan() == 0);
        link.say(LinkEvent::Kind::Error);
        const auto scan_notes = c.poll();
        MHF_CHECK(scan_notes.size() == 1 && scan_notes[0].event == kEventScan && c.state() == State::Disconnected);
    }

    // Changing rooms while a scan is in flight must not expose public or previous-room halls.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        const GroupName hall = group("MHPSP000");
        c.add_hall_prefix({'M', 'H', 'P', 'S', 'P', '0'});
        MHF_CHECK(c.scan() == 0);
        link.say(LinkEvent::Kind::Scan).group = hall;
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 1);

        MHF_CHECK(c.scan() == 0);
        link.say(LinkEvent::Kind::Scan).group = group("PUBLIC01");
        (void)c.poll();
        c.set_room("K7QF29XM");
        MHF_CHECK(c.groups().empty());
        link.say(LinkEvent::Kind::Scan).group = private_name(c.room(), hall);
        link.say(LinkEvent::Kind::ScanComplete);
        const auto cancelled = c.poll();
        MHF_CHECK(cancelled.size() == 1 && cancelled[0].event == kEventScan);
        MHF_CHECK(c.groups().empty() && c.idle());

        MHF_CHECK(c.scan() == 0);
        link.say(LinkEvent::Kind::Scan).group = private_name(c.room(), hall);
        (void)c.poll();
        c.set_room("k7qf-29xm"); // same normalized room: preserve this scan
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 1 && c.groups()[0].name == hall);

        MHF_CHECK(c.connect(hall) == 0);
        link.say(LinkEvent::Kind::LeaderMac).mac = mac(2);
        (void)c.poll();
        c.set_room("");
        MHF_CHECK(c.state() == State::Connected && c.joined_room() == "K7QF29XM");
        MHF_CHECK(c.groups().empty() && c.leader() == mac(2));
        MHF_CHECK(c.disconnect() == 0 && c.leader() == Mac{});
    }

    // A failed refresh invalidates both the published and the incomplete lists.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0 && c.scan() == 0);
        link.say(LinkEvent::Kind::Scan).group = group("OLD");
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 1 && c.scan() == 0);
        link.say(LinkEvent::Kind::Scan).group = group("PARTIAL");
        link.say(LinkEvent::Kind::Error);
        link.say(LinkEvent::Kind::ScanComplete);
        const auto notes = c.poll();
        MHF_CHECK(notes.size() == 1 && notes[0].event == kEventScan);
        MHF_CHECK(c.groups().empty() && c.idle());
        MHF_CHECK(c.scan() == 0);
        link.say(LinkEvent::Kind::Scan).group = group("FRESH");
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 1 && c.groups()[0].name == group("FRESH"));
    }

    // No server configured: the library works, a scan finds nothing at once, a join never completes.
    {
        Adhocctl c(nullptr);
        MHF_CHECK(c.init() == 0 && !c.online());
        MHF_CHECK(c.scan() == 0);
        const auto notes = c.poll();
        MHF_CHECK(notes.size() == 1 && notes[0].event == kEventScan && c.groups().empty());
        MHF_CHECK(c.connect(group("PSP_GRP")) == 0 && c.state() == State::Disconnected);
    }

    // The server address: "host" or "host:port".
    {
        std::string host;
        std::uint16_t port = 0;
        MHF_CHECK(AemuLink::split_address("socom.cc", host, port) && host == "socom.cc" && port == 27312);
        MHF_CHECK(AemuLink::split_address("192.168.1.5:27400", host, port) && host == "192.168.1.5" && port == 27400);
        MHF_CHECK(!AemuLink::split_address("", host, port));
        MHF_CHECK(!AemuLink::split_address("host:", host, port));
        MHF_CHECK(!AemuLink::split_address(":27312", host, port));
        MHF_CHECK(!AemuLink::split_address("host:abc", host, port));
        MHF_CHECK(!AemuLink::split_address("host:70000", host, port));
        MHF_CHECK(!AemuLink::split_address("host:0", host, port));
    }

    // Room codes: Crockford base32, dashes and spaces ignored, letters that look like digits read as those digits.
    {
        MHF_CHECK(normalize_room_code("k7qf-29xm") == "K7QF29XM");
        MHF_CHECK(normalize_room_code("K7QF 29XM") == "K7QF29XM");
        MHF_CHECK(normalize_room_code("OIL00000") == "01100000");
        MHF_CHECK(normalize_room_code("K7QF29X").empty());   // too short
        MHF_CHECK(normalize_room_code("K7QF29XMM").empty()); // too long
        MHF_CHECK(normalize_room_code("K7QF29XU").empty());  // U is not in the alphabet
        MHF_CHECK(normalize_room_code("").empty());
    }

    // The virtual MAC as the launcher passes it to the game programs.
    {
        std::array<std::uint8_t, 6> parsed{};
        MHF_CHECK(mhf::psp::parse_adhoc_mac("02:AB:cd:EF:01:23", parsed));
        MHF_CHECK((parsed == std::array<std::uint8_t, 6>{0x02, 0xAB, 0xCD, 0xEF, 0x01, 0x23}));
        MHF_CHECK(mhf::psp::parse_adhoc_mac("02-00-00-00-00-01", parsed) && parsed[5] == 1);
        MHF_CHECK(!mhf::psp::parse_adhoc_mac("02:AB:CD:EF:01", parsed));
        MHF_CHECK(!mhf::psp::parse_adhoc_mac("02.AB.CD.EF.01.23", parsed));
        MHF_CHECK(!mhf::psp::parse_adhoc_mac("", parsed));
    }

    // A private name: "F", five characters from the code and the game's prefix, then the hall number.
    {
        const GroupName name = private_name("K7QF29XM", group("MHP2Q011"));
        MHF_CHECK(name[0] == 'F' && name[6] == '1' && name[7] == '1');
        MHF_CHECK(name == private_name("K7QF29XM", group("MHP2Q011")));      // the same for every player
        MHF_CHECK(name != private_name("K7QF29XN", group("MHP2Q011")));      // another room
        MHF_CHECK(name != private_name("K7QF29XM", group("MHP2A011")));      // the other mode
        MHF_CHECK(name != private_name("K7QF29XM", group("MHP2Q012")));      // another hall
        for (const char ch : name) MHF_CHECK(ch != 0);
    }

    // In a private room the game joins the renamed hall, and a scan shows only that room's halls, under the game's names.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        c.set_room("k7qf-29xm");
        MHF_CHECK(c.room() == "K7QF29XM");
        c.add_hall_prefix({'M', 'H', 'P', '2', 'Q', '0'});
        MHF_CHECK(c.scan() == 0);
        const auto report = [&](const GroupName &name, std::uint8_t leader) {
            auto &e = link.say(LinkEvent::Kind::Scan);
            e.group = name;
            e.mac = mac(leader);
        };
        report(group("MHP2Q001"), 1);                                // a public hall
        report(private_name("K7QF29XM", group("MHP2Q003")), 2);      // our room's hall 3
        report(private_name("AAAAAAAA", group("MHP2Q004")), 3);      // someone else's room
        report(private_name("K7QF29XM", group("MHP2A005")), 4);      // our room, a prefix not known yet
        link.say(LinkEvent::Kind::ScanComplete);
        MHF_CHECK(c.poll().size() == 1);
        MHF_CHECK(c.groups().size() == 1 && c.groups()[0].name == group("MHP2Q003") && c.groups()[0].leader == mac(2));

        MHF_CHECK(c.connect(group("MHP2A005")) == 0);
        MHF_CHECK(link.connects.size() == 1 && link.connects[0] == private_name("K7QF29XM", group("MHP2A005")));
        link.say(LinkEvent::Kind::LeaderMac).mac = mac(4);
        MHF_CHECK(c.poll().size() == 1 && c.state() == State::Connected);
        MHF_CHECK(c.disconnect() == 0);
        (void)c.poll();

        // The prefix it joined with is known now.
        MHF_CHECK(c.scan() == 0);
        report(private_name("K7QF29XM", group("MHP2A005")), 4);
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 1 && c.groups()[0].name == group("MHP2A005"));

        // Back to the public halls: everything the server reports, under its own names.
        c.set_room("");
        MHF_CHECK(c.room().empty());
        MHF_CHECK(c.scan() == 0);
        report(group("MHP2Q001"), 1);
        report(private_name("K7QF29XM", group("MHP2Q003")), 2);
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 2 && c.groups()[0].name == group("MHP2Q001"));
        MHF_CHECK(c.connect(group("MHP2Q001")) == 0 && link.connects.back() == group("MHP2Q001"));

        // A code that is not valid means the public halls.
        c.set_room("nope");
        MHF_CHECK(c.room().empty());
    }

    // Freedom's halls ("MHPSP0" and two digits) go private the same way, without meeting Freedom Unite's of the same code.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        c.set_room("K7QF29XM");
        c.add_hall_prefix({'M', 'H', 'P', 'S', 'P', '0'});
        MHF_CHECK(private_name("K7QF29XM", group("MHPSP000")) != private_name("K7QF29XM", group("MHP2Q000")));
        MHF_CHECK(c.scan() == 0);
        const auto report = [&](const GroupName &name, std::uint8_t leader) {
            auto &e = link.say(LinkEvent::Kind::Scan);
            e.group = name;
            e.mac = mac(leader);
        };
        report(group("MHPSP000"), 1);                           // a public hall
        report(private_name("K7QF29XM", group("MHPSP000")), 2); // our room's
        report(private_name("K7QF29XM", group("MHP2Q001")), 3); // the same code's, in the other game
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == 1 && c.groups()[0].name == group("MHPSP000") && c.groups()[0].leader == mac(2));
        MHF_CHECK(c.connect(group("MHPSP000")) == 0);
        MHF_CHECK(link.connects.size() == 1 && link.connects[0] == private_name("K7QF29XM", group("MHPSP000")));
    }

    // The server's chat: only in a group, at most what the protocol's field holds, and no event for the game.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0);
        const auto hear = [&](const char *name, const char *text) {
            auto &e = link.say(LinkEvent::Kind::Chat);
            e.nickname = name;
            e.message = text;
        };
        hear("Early", "nobody is in a hall");
        MHF_CHECK(c.poll().empty() && c.take_chat().empty() && !c.send_chat("hello"));
        MHF_CHECK(c.connect(group("MHP2Q001")) == 0);
        link.say(LinkEvent::Kind::LeaderMac).mac = mac(1);
        (void)c.poll();
        MHF_CHECK(c.send_chat("hello") && !c.send_chat("") && c.send_chat(std::string(100, 'x')));
        MHF_CHECK(link.chats.size() == 2 && link.chats[0] == "hello" && link.chats[1].size() == kChatBytes);
        hear("Ana", "hi");
        MHF_CHECK(c.poll().empty());
        const auto heard = c.take_chat();
        MHF_CHECK(heard.size() == 1 && heard[0].nickname == "Ana" && heard[0].text == "hi" && c.take_chat().empty());
        for (int i = 0; i < 200; ++i) hear("Ana", "again");
        (void)c.poll();
        MHF_CHECK(c.take_chat().size() == 64);
    }

    // Group names in logs: Freedom Unite's halls as they are, the Japanese release's Shift-JIS bytes in hex.
    {
        MHF_CHECK(printable(group("MHP2Q011")) == "MHP2Q011");
        MHF_CHECK(printable(group("")) == "");
        const GroupName shift_jis = {'\x8F', '\x57', '\x89', '\xEF', '\x8F', '\x8A', '0', '1'};
        MHF_CHECK(printable(shift_jis) == "\\x8FW\\x89\\xEF\\x8F\\x8A01");
    }

    {
        RelayWriter writer;
        std::vector<std::uint8_t> wire;
        int room = 0;
        const auto write = [&](const std::uint8_t *bytes, std::size_t n) {
            if (room <= 0) return room;
            const auto sent = std::min(n, static_cast<std::size_t>(room));
            wire.insert(wire.end(), bytes, bytes + sent);
            room -= static_cast<int>(sent);
            return static_cast<int>(sent);
        };
        const std::uint8_t first[]{11, 22, 33}, second[]{44, 55};
        MHF_CHECK(writer.send(std::uint32_t{3}, first, write) == 0 && !writer.remaining());
        room = 1;
        MHF_CHECK(writer.send(std::uint32_t{3}, first, write) == 1 && writer.remaining() == 6);
        for (int i = 0; i < 200; ++i) MHF_CHECK(writer.send(std::uint32_t{2}, second, write) == 0);
        room = 4;
        MHF_CHECK(writer.drain(write) == 0 && writer.remaining() == 2);
        room = 5;
        MHF_CHECK(writer.send(std::uint32_t{2}, second, write) == 1 && writer.remaining() == 3);
        room = 3;
        MHF_CHECK(writer.drain(write) == 1 && !writer.remaining());
        MHF_CHECK(wire == (std::vector<std::uint8_t>{3, 0, 0, 0, 11, 22, 33, 2, 0, 0, 0, 44, 55}));
        room = 1;
        MHF_CHECK(writer.send(std::uint32_t{3}, first, write) == 1);
        room = -1;
        MHF_CHECK(writer.drain(write) < 0 && !writer.remaining());
    }

    // A server that announces players and groups without end: the lists have one.
    {
        FakeLink link;
        Adhocctl c(&link);
        MHF_CHECK(c.init() == 0 && c.scan() == 0);
        const auto numbered = [](std::uint32_t i) {
            return Mac{2, 0, static_cast<std::uint8_t>(i >> 24), static_cast<std::uint8_t>(i >> 16), static_cast<std::uint8_t>(i >> 8),
                       static_cast<std::uint8_t>(i)};
        };
        for (std::uint32_t i = 0; i < 20000; ++i) link.say(LinkEvent::Kind::Scan).mac = numbered(i);
        link.say(LinkEvent::Kind::ScanComplete);
        (void)c.poll();
        MHF_CHECK(c.groups().size() == Adhocctl::kMaxGroups);
        MHF_CHECK(c.connect(group("room")) == 0);
        for (std::uint32_t i = 0; i < 20000; ++i) link.say(LinkEvent::Kind::Connect).mac = numbered(i);
        link.say(LinkEvent::Kind::LeaderMac);
        (void)c.poll();
        MHF_CHECK(c.state() == State::Connected && c.peers().size() == Adhocctl::kMaxPeers);
        // One of them again, with another name: still taken.
        auto &again = link.say(LinkEvent::Kind::Connect);
        again.mac = numbered(0);
        again.nickname = "again";
        (void)c.poll();
        MHF_CHECK(c.peers().size() == Adhocctl::kMaxPeers && c.peers().front().nickname == "again");
    }

    return mhf::test::finish("psp_adhocctl");
}
