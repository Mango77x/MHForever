#include "peer_paths.hpp"
#include "adhoc_sockets.hpp"
#include <rtc/rtc.hpp>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>

namespace mhf::psp::adhoc {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t kWindow = 65536, kChunk = 8192;
enum Record : std::uint8_t { Ready = 1, Data, Credit, Finish, Finished };
}

struct PeerStream::Impl {
    // An established stream survives roster changes and owns its association until close.
    std::shared_ptr<rtc::PeerConnection> owner;
    std::shared_ptr<rtc::DataChannel> channel;
    std::deque<rtc::binary> frames;
    std::size_t unread = 0, offset = 1, credit = kWindow, grant = 0;
    bool ready = false, failed = false, ended = false, closing = false, acknowledged = false;
    Clock::time_point started = Clock::now();

    bool control(Record kind, std::uint32_t value = 0) {
        std::uint8_t bytes[5] = {kind};
        for (unsigned i = 0; i < 4; ++i) bytes[i + 1] = static_cast<std::uint8_t>(value >> (i * 8));
        try {
            channel->send(reinterpret_cast<const std::byte *>(bytes), kind == Credit ? 5 : 1);
            return true; // send(false) is also accepted, into the SCTP buffer
        } catch (const std::exception &) { failed = true; return false; }
    }

    bool record(rtc::binary &f) {
        if (f.empty()) return false;
        switch (std::to_integer<unsigned>(f[0])) {
        case Ready:
            if (ready || f.size() != 1) return false;
            ready = true;
            return true;
        case Data:
            if (!ready || ended || f.size() <= 1 || f.size() - 1 > std::min(kChunk, kWindow - unread)) return false;
            unread += f.size() - 1;
            frames.push_back(std::move(f));
            return true;
        case Credit: {
            if (!ready || f.size() != 5) return false;
            std::uint32_t n = 0;
            for (unsigned i = 0; i < 4; ++i) n |= std::to_integer<std::uint32_t>(f[i + 1]) << (8 * i);
            if (!n || n > kWindow - credit) return false;
            credit += n;
            return true;
        }
        case Finish:
            if (f.size() != 1 || ended) return false;
            ended = true;
            return control(Finished);
        case Finished:
            if (f.size() != 1 || !closing) return false;
            acknowledged = true;
            return true;
        default: return false;
        }
    }

    void poll() {
        for (int i = 0; i < 32 && !failed; ++i) {
            auto msg = channel->receive();
            if (!msg) break;
            auto *frame = std::get_if<rtc::binary>(&*msg);
            if (!frame || !record(*frame)) failed = true;
        }
        if (channel->isClosed() && !channel->availableAmount()) ended = true;
    }
};

PeerStream::PeerStream(std::shared_ptr<rtc::PeerConnection> owner, std::shared_ptr<rtc::DataChannel> channel)
    : impl_(std::make_unique<Impl>()) {
    impl_->owner = std::move(owner);
    impl_->channel = std::move(channel);
}
PeerStream::~PeerStream() { impl_->channel->close(); }
bool PeerStream::confirm() { return impl_->ready = impl_->control(Ready); }
std::uint32_t PeerStream::status() {
    auto &s = *impl_;
    s.poll();
    if (s.failed || s.ended) return sockerr::kDisconnected;
    if (s.ready) return 0;
    return Clock::now() - s.started < std::chrono::seconds(5) ? sockerr::kWouldBlock : sockerr::kConnectionRefused;
}
std::uint32_t PeerStream::send(std::span<const std::uint8_t> bytes, std::uint32_t &length) {
    auto &s = *impl_;
    if (const auto error = status()) return error;
    const auto n = std::min({bytes.size(), s.credit, kChunk});
    if (!n || pending() >= kWindow) return sockerr::kWouldBlock;
    rtc::binary frame(n + 1);
    frame[0] = std::byte{Data};
    std::memcpy(frame.data() + 1, bytes.data(), n);
    try { s.channel->send(std::move(frame)); }
    catch (const std::exception &) { s.failed = true; return sockerr::kDisconnected; }
    length = static_cast<std::uint32_t>(n);
    s.credit -= n;
    return 0;
}
std::uint32_t PeerStream::recv(std::span<std::uint8_t> bytes, std::uint32_t &length) {
    auto &s = *impl_;
    s.poll();
    if (!s.unread) return s.failed || s.ended ? sockerr::kDisconnected : sockerr::kWouldBlock;
    std::size_t copied = 0;
    while (copied < bytes.size() && !s.frames.empty()) {
        auto &f = s.frames.front();
        auto n = std::min(bytes.size() - copied, f.size() - s.offset);
        std::memcpy(bytes.data() + copied, f.data() + s.offset, n);
        copied += n;
        s.offset += n;
        if (s.offset == f.size()) { s.frames.pop_front(); s.offset = 1; }
    }
    s.unread -= copied;
    s.grant += copied;
    if (!s.failed && !s.ended && s.grant && (s.grant >= kChunk || !s.unread)) {
        s.control(Credit, static_cast<std::uint32_t>(s.grant));
        s.grant = 0;
    }
    length = static_cast<std::uint32_t>(copied);
    return 0;
}
std::uint32_t PeerStream::flush() {
    if (const auto error = status()) return error;
    return pending() ? sockerr::kWouldBlock : 0;
}
std::uint32_t PeerStream::pending() const { return static_cast<std::uint32_t>(impl_->channel->bufferedAmount()); }
std::uint32_t PeerStream::available() { impl_->poll(); return static_cast<std::uint32_t>(impl_->unread); }
void PeerStream::finish() { impl_->closing = true; impl_->control(Finish); }
bool PeerStream::finished() {
    impl_->poll();
    return impl_->acknowledged || impl_->channel->isClosed() || impl_->failed;
}
} // namespace mhf::psp::adhoc
