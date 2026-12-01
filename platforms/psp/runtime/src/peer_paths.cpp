#include "peer_paths.hpp"
#include "relay_writer.hpp"
#include "postoffice_client.h"
#include "../aemu_postoffice_packets.h"

#include <rtc/rtc.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>

namespace mhf::psp::adhoc {
namespace {
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using namespace std::chrono_literals;
constexpr auto kFresh = 2s;
constexpr auto kPeriod = 300ms;
constexpr std::size_t kMaxPeers = 3, kHeader = 17;
constexpr std::string_view kLabel = "mhf-ptp-v1/";
enum Kind : char { Hello = 'H', Echo = 'E', Sdp = 'S' };

void put32(std::string &text, std::uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) text.push_back(static_cast<char>(n >> (8 * i)));
}
std::uint32_t get32(std::string_view text, std::size_t pos) {
    std::uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i) n |= std::uint32_t(static_cast<unsigned char>(text[pos + i])) << (8 * i);
    return n;
}
std::string message(Kind kind, std::uint32_t sender, std::uint32_t target, std::uint32_t seq) {
    std::string s = "MHP1";
    s.push_back(kind);
    put32(s, sender);
    put32(s, target);
    put32(s, seq);
    return s;
}
int ms(Clock::duration d) { return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(d).count()); }

struct Samples {
    std::deque<std::pair<Time, int>> replies;
    Time sent{}, last{};
    std::uint32_t seq = 0;
    int longest_gap = -1;
    std::uint32_t next(Time now) {
        if (sent != Time{} && now - sent < kFresh) return 0;
        sent = now;
        if (++seq == 0) ++seq;
        return seq;
    }
    void echo(std::uint32_t id, Time now) {
        if (!id || id != seq || sent == Time{} || now - sent > kFresh) return;
        if (last != Time{}) longest_gap = std::max(longest_gap, ms(now - last));
        replies.emplace_back(now, ms(now - sent));
        if (replies.size() > 20) replies.pop_front();
        last = now;
        sent = {};
    }
    int p95(Time now) const {
        if (now - last >= kFresh) return -1;
        std::array<int, 20> sorted;
        std::size_t n = 0;
        for (const auto &[at, value] : replies) if (now - at < 8s) sorted[n++] = value;
        if (n < 4) return -1;
        std::sort(sorted.begin(), sorted.begin() + n);
        return sorted[(95*n + 99)/100 - 1];
    }
};

struct Incoming {
    std::shared_ptr<rtc::DataChannel> channel;
    std::uint16_t source{}, destination{};
    Time arrived{};
};
struct Inbox {
    std::mutex mutex;
    std::deque<Incoming> channels;
};
bool port_number(std::string_view s, std::uint16_t &port) {
    const auto parsed = std::from_chars(s.data(), s.data() + s.size(), port);
    return parsed.ec == std::errc{} && parsed.ptr == s.data() + s.size() && port;
}
void incoming(const std::weak_ptr<Inbox> &weak, const std::shared_ptr<rtc::DataChannel> &channel) {
    const auto label = channel->label();
    const auto slash = label.find('/', kLabel.size());
    const auto r = channel->reliability();
    auto box = weak.lock();
    Incoming item{channel, 0, 0, Clock::now()};
    if (box && !r.unordered && !r.maxPacketLifeTime && !r.maxRetransmits &&
        label.starts_with(kLabel) && slash != label.npos) {
        const std::string_view view(label);
        if (port_number(view.substr(kLabel.size(), slash - kLabel.size()), item.source) &&
            port_number(view.substr(slash + 1), item.destination)) {
            std::lock_guard lock(box->mutex);
            if (box->channels.size() < 16) {
                box->channels.push_back(std::move(item));
                return;
            }
        }
    }
    channel->close();
}

struct Link {
    std::uint32_t epoch = 0;
    bool willing = false, remote_ready = false, failed = false;
    Time seen{}, last_sdp{};
    Samples relay, direct;
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> probe;
    std::shared_ptr<Inbox> inbox;
    bool better(Time now) const {
        const int a = relay.p95(now), b = direct.p95(now);
        return !failed && probe && probe->isOpen() && b >= 0 && a >= b + 2;
    }
    void start(bool offer, const std::string &stun, const std::string &bind_address) {
        static std::once_flag init;
        std::call_once(init, [] { rtc::SetThreadPoolSize(4); });
        rtc::Configuration cfg;
        cfg.disableAutoNegotiation = true;
        cfg.maxMessageSize = 16384;
        if (!bind_address.empty()) cfg.bindAddress = bind_address;
        if (!stun.empty() && stun.starts_with("stun:")) cfg.iceServers.emplace_back(stun);
        pc = std::make_shared<rtc::PeerConnection>(cfg);
        inbox = std::make_shared<Inbox>();
        pc->onDataChannel([box = std::weak_ptr<Inbox>(inbox)](auto ch) { incoming(box, ch); });
        rtc::DataChannelInit channel;
        channel.negotiated = true;
        channel.id = 0;
        probe = pc->createDataChannel("mhf-quality-v1", channel);
        if (offer) pc->setLocalDescription(rtc::Description::Type::Offer);
    }
    void probe_direct(Time now, bool tick) {
        if (!probe->isOpen()) return;
        for (int i = 0; i < 8; ++i) {
            auto msg = probe->receive();
            if (!msg) break;
            auto *s = std::get_if<std::string>(&*msg);
            if (!s || s->size() != 5) continue;
            if ((*s)[0] == 'E') direct.echo(get32(*s, 1), now);
            else if ((*s)[0] == 'P') { (*s)[0] = 'E'; probe->send(std::move(*s)); }
        }
        if (tick) {
            if (const auto seq = direct.next(now)) {
                std::string ping = "P";
                put32(ping, seq);
                probe->send(std::move(ping));
            }
        }
    }
};
} // namespace

struct PeerPaths::Impl {
    Mac self{};
    std::string stun, bind_address, roster;
    std::uint32_t epoch = std::random_device{}() | 1u;
    std::map<Mac, Link> links;
    RelayWriter writer;
    bool allow = false;
    Time poll_at{}, tick_at{};

    void membership(const std::vector<Peer> &peers, bool opt_in) {
        // Disable direct immediately on a roster change, before a new PSP connection can select it.
        if (allow == opt_in && peers.size() == links.size() &&
            std::all_of(peers.begin(), peers.end(), [&](const Peer &p) { return links.contains(p.mac); })) return;
        std::vector<Mac> members{self};
        if (peers.size() <= kMaxPeers) for (const auto &p : peers) if (p.mac != self) members.push_back(p.mac);
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());
        std::string signature;
        for (const auto &mac : members) signature.append(reinterpret_cast<const char *>(mac.data()), mac.size());
        if (allow == opt_in && signature == roster) return;
        roster = std::move(signature);
        allow = opt_in;
        std::erase_if(links, [&](const auto &pair) { return !std::binary_search(members.begin(), members.end(), pair.first); });
        for (const auto &mac : members) if (mac != self) links.try_emplace(mac);
        for (auto &[mac, link] : links) { link.willing = false; link.remote_ready = false; }
        tick_at = {};
    }
    bool willing(Time now) const {
        return allow && !links.empty() && std::all_of(links.begin(), links.end(), [&](const auto &p) {
            return p.second.willing && now - p.second.seen < kFresh;
        });
    }
    bool ready(Time now) const {
        return willing(now) && std::all_of(links.begin(), links.end(), [&](const auto &p) { return p.second.better(now); });
    }
    bool agreed(Time now) const {
        return ready(now) && std::all_of(links.begin(), links.end(), [](const auto &p) { return p.second.remote_ready; });
    }
    bool send(void *socket, const Mac &mac, const std::string &s) {
        if (s.size() > AEMU_POSTOFFICE_PDP_BLOCK_MAX) return true;
        aemu_postoffice_pdp header{};
        std::memcpy(header.addr, mac.data(), mac.size());
        header.port = PeerPaths::kSignalPort;
        header.size = static_cast<std::uint32_t>(s.size());
        return writer.send(header, {reinterpret_cast<const std::uint8_t *>(s.data()), s.size()}, [&](auto bytes, auto n) {
            return ::pdp_write_some(socket, reinterpret_cast<const char *>(bytes), static_cast<int>(n));
        }) >= 0;
    }
    bool receive(void *socket, const Mac &mac, Link &link, std::string_view data, Time now) {
        if (data.size() < kHeader || !data.starts_with("MHP1")) return true;
        const auto sender = get32(data, 5), target = get32(data, 9), seq = get32(data, 13);
        const auto kind = data[4];
        if (!sender || (target != epoch && !(kind == Hello && !target))) return true;
        const auto body = data.substr(kHeader);
        if (kind == Hello) {
            if (body.empty() || body.size() > 1 + 6 * (kMaxPeers + 1)) return true;
            if (link.epoch != sender) { link = {}; link.epoch = sender; }
            link.seen = now;
            const bool same = body.substr(1) == roster;
            link.willing = same && (body[0] & 1);
            link.remote_ready = same && target == epoch && (body[0] & 2);
            return !seq || send(socket, mac, message(Echo, epoch, sender, seq));
        }
        if (link.epoch != sender) return true;
        if (kind == Echo && body.empty()) link.relay.echo(seq, now);
        if (kind == Sdp && !body.empty() && willing(now) && !link.failed && link.pc && !link.pc->remoteDescription()) {
            const bool answer = self < mac;
            link.pc->setRemoteDescription(rtc::Description(std::string(body), answer ? rtc::Description::Type::Answer : rtc::Description::Type::Offer));
            if (!answer) link.pc->setLocalDescription(rtc::Description::Type::Answer);
        }
        return true;
    }
};

PeerPaths::PeerPaths(const Mac &self, const std::string &stun, const std::string &bind_address) : impl_(std::make_unique<Impl>()) {
    impl_->self = self;
    impl_->stun = stun;
    impl_->bind_address = bind_address;
}
PeerPaths::~PeerPaths() = default;

bool PeerPaths::poll(void *socket, const std::vector<Peer> &peers, bool opt_in) {
    auto &s = *impl_;
    s.membership(peers, opt_in);
    const auto now = Clock::now();
    if (now < s.poll_at) return true;
    s.poll_at = now + 2ms;
    if (s.writer.drain([&](auto bytes, auto n) { return ::pdp_write_some(socket, reinterpret_cast<const char *>(bytes), static_cast<int>(n)); }) < 0) return false;
    std::array<char, AEMU_POSTOFFICE_PDP_BLOCK_MAX> buf;
    for (int i = 0; i < 16; ++i) {
        Mac mac{};
        int port = 0, size = static_cast<int>(buf.size());
        const int rc = ::pdp_recv(socket, reinterpret_cast<char *>(mac.data()), &port, buf.data(), &size, true);
        if (rc == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) return false;
        if (rc != AEMU_POSTOFFICE_CLIENT_OK) break;
        const auto it = s.links.find(mac);
        if (it == s.links.end() || port != kSignalPort) continue;
        try {
            if (!s.receive(socket, mac, it->second, {buf.data(), static_cast<std::size_t>(size)}, now)) return false;
        } catch (const std::exception &) { it->second.failed = true; }
    }
    const bool tick = now >= s.tick_at;
    if (tick) s.tick_at = now + kPeriod;
    const bool negotiate = s.willing(now), ready = tick && s.ready(now);
    for (auto &[mac, link] : s.links) {
        if (tick) {
            auto hello = message(Hello, s.epoch, link.epoch, link.relay.next(now));
            hello.push_back(static_cast<char>((s.allow ? 1 : 0) | (ready ? 2 : 0)));
            if (!s.send(socket, mac, hello + s.roster)) return false;
            if (link.inbox) {
                std::lock_guard lock(link.inbox->mutex);
                std::erase_if(link.inbox->channels, [&](const Incoming &in) {
                    if (now - in.arrived < 5s && !in.channel->isClosed()) return false;
                    in.channel->close();
                    return true;
                });
            }
        }
        if (!negotiate || link.failed) continue;
        try {
            if (!link.pc) link.start(s.self < mac, s.stun, s.bind_address);
            link.probe_direct(now, tick);
            if (tick && !link.probe->isOpen() && now - link.last_sdp >= 1s &&
                link.pc->gatheringState() == rtc::PeerConnection::GatheringState::Complete) {
                if (const auto desc = link.pc->localDescription()) {
                    if (!s.send(socket, mac, message(Sdp, s.epoch, link.epoch, 0) + desc->generateSdp())) return false;
                    link.last_sdp = now;
                }
            }
        } catch (const std::exception &) { link.failed = true; }
    }
    return true;
}

std::shared_ptr<PeerStream> PeerPaths::connect(std::uint16_t source, const Mac &mac, std::uint16_t port) {
    const auto it = impl_->links.find(mac);
    if (!source || !port || it == impl_->links.end() || !impl_->agreed(Clock::now())) return {};
    auto &link = it->second;
    try {
        auto channel = link.pc->createDataChannel(std::string(kLabel) + std::to_string(source) + "/" + std::to_string(port));
        return std::make_shared<PeerStream>(link.pc, std::move(channel));
    } catch (const std::exception &) { link.failed = true; return {}; }
}
std::shared_ptr<PeerStream> PeerPaths::accept(std::uint16_t port, Mac &peer, std::uint16_t &source) {
    if (!impl_->agreed(Clock::now())) return {};
    for (auto &[mac, link] : impl_->links) {
        std::lock_guard lock(link.inbox->mutex);
        auto &items = link.inbox->channels;
        const auto it = std::find_if(items.begin(), items.end(), [port](const auto &in) { return in.destination == port && in.channel->isOpen(); });
        if (it == items.end()) continue;
        peer = mac;
        source = it->source;
        auto stream = std::make_shared<PeerStream>(link.pc, std::move(it->channel));
        items.erase(it);
        return stream;
    }
    return {};
}
std::vector<PathQuality> PeerPaths::quality() const {
    const auto now = Clock::now();
    const bool direct = impl_->agreed(now);
    std::vector<PathQuality> out;
    for (const auto &[mac, link] : impl_->links) out.push_back({mac, link.relay.p95(now), link.direct.p95(now),
        std::max(link.relay.longest_gap, link.direct.longest_gap), direct});
    return out;
}
} // namespace mhf::psp::adhoc
