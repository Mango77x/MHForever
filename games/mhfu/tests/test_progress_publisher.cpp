#include "progress_publisher.hpp"
#include "check.hpp"

#include <utility>

using namespace mhf::mhfu::progress;

int main() {
    auto server = mhf::link::Server::start();
    MHF_CHECK(server != nullptr);
    if (!server) return mhf::test::finish("test_mhfu_progress_publisher");
    auto peer = mhf::link::connect(server->address());
    auto launcher = server->accept(2000);
    MHF_CHECK(peer && launcher);
    if (!peer || !launcher) return mhf::test::finish("test_mhfu_progress_publisher");
    Publisher publisher(std::move(peer));
    Snapshot s{2, 1, {0}, {1104}, {}};
    MHF_CHECK(!publisher.publish(0, true, s));
    MHF_CHECK(!launcher->receive(0));
    MHF_CHECK(publisher.clear());
    auto line = launcher->receive(2000);
    MHF_CHECK(line && decode_update(*line) == (Update{1, 0, false, std::nullopt}));
    MHF_CHECK(publisher.publish(3, false, s));
    line = launcher->receive(2000);
    MHF_CHECK(line && decode_update(*line) == (Update{2, 3, false, s}));
    MHF_CHECK(publisher.publish(3, true, s));
    line = launcher->receive(2000);
    MHF_CHECK(line && decode_update(*line) == (Update{3, 3, true, s}));
    Publisher absent(nullptr);
    MHF_CHECK(!absent.open() && !absent.clear());
    // Real loopback with the asynchronous mailbox. Wait for the first update
    // before submitting a burst, then require the final state, not every intermediate.
    auto async_peer = mhf::link::connect(server->address());
    auto async_launcher = server->accept(2000);
    MHF_CHECK(async_peer && async_launcher);
    if (!async_peer || !async_launcher) return mhf::test::finish("test_mhfu_progress_publisher");
    AsyncPublisher async(std::move(async_peer));
    MHF_CHECK(async.clear());
    line = async_launcher->receive(2000);
    MHF_CHECK(line && decode_update(*line) == (Update{1, 0, false, std::nullopt}));
    MHF_CHECK(!async.publish(0, true, s));
    for (unsigned i = 1; i <= 100; ++i) {
        s.play_seconds = i;
        MHF_CHECK(async.publish(3, false, s));
    }
    s.play_seconds = 101;
    MHF_CHECK(async.publish(3, true, s));
    bool final_seen = false;
    std::uint32_t last = 1;
    for (unsigned i = 0; i <= 100; ++i) {
        line = async_launcher->receive(2000);
        if (!line) break;
        const auto update = decode_update(*line);
        MHF_CHECK(update && update->sequence > last);
        if (!update) break;
        last = update->sequence;
        if (update->saved && update->snapshot == s) { final_seen = true; break; }
    }
    MHF_CHECK(final_seen);
    MHF_CHECK(async.clear());
    line = async_launcher->receive(2000);
    const auto cleared = line ? decode_update(*line) : std::nullopt;
    MHF_CHECK(cleared && cleared->sequence > last && !cleared->snapshot);
    async.stop();
    MHF_CHECK(!async.clear());
    MHF_CHECK(!async_launcher->receive(2000) && !async_launcher->open());
    AsyncPublisher unavailable(nullptr);
    MHF_CHECK(!unavailable.clear());
    return mhf::test::finish("test_mhfu_progress_publisher");
}
