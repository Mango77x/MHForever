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
    return mhf::test::finish("test_mhfu_progress_publisher");
}
