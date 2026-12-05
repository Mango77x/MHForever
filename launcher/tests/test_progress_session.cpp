#include "progress_session.hpp"
#include "check.hpp"

#include <string>
#include <utility>

using namespace mhf::launcher;
namespace progress = mhf::mhfu::progress;
namespace local_link = mhf::link;

int main() {
    auto server = local_link::Server::start();
    MHF_CHECK(server != nullptr);
    if (!server) return mhf::test::finish("test_progress_session");

    // An unauthenticated peer is rejected by the real loopback transport.
    auto wrong = local_link::connect(std::to_string(server->port()) + ":invalid");
    auto game = local_link::connect(server->address());
    auto authenticated = server->accept(2000);
    MHF_CHECK(game != nullptr && authenticated != nullptr);
    if (!game || !authenticated) return mhf::test::finish("test_progress_session");
    wrong.reset();

    ProgressSession session(std::move(authenticated), "ULES01213", progress::Layout::Eu101Candidate);
    MHF_CHECK(session.open());
    MHF_CHECK(!session.poll());
    const progress::Snapshot snapshot{2, 76543, {0, 47}, {1104}, {{2, 300, 8, 82, 119}}};
    const auto first = progress::encode_update({1, 1, false, snapshot});
    const auto second = progress::encode_update({2, 3, true, snapshot});
    MHF_CHECK(first && second);
    if (!first || !second) return mhf::test::finish("test_progress_session");
    MHF_CHECK(game->send(*first));
    const auto event = session.poll(2000);
    MHF_CHECK(event.has_value());
    if (!event) return mhf::test::finish("test_progress_session");
    const auto &payload = (*event)["progress"];
    const auto &hunter = payload["hunter"];
    MHF_CHECK((*event)["type"].as_string() == "hunterProgress");
    MHF_CHECK((*event)["discId"].as_string() == "ULES01213");
    MHF_CHECK(payload["saved"].is_bool() && !payload["saved"].as_bool());
    MHF_CHECK(hunter["slot"].as_number() == 1 && hunter["hunterRank"].as_number() == 2);
    MHF_CHECK(hunter["playSeconds"].as_number() == 76543);
    MHF_CHECK(hunter["awards"].as_array().size() == 2 && hunter["quests"].as_array().size() == 1);
    MHF_CHECK(hunter["monsters"].as_array().size() == 1);
    if (hunter["monsters"].as_array().size() == 1)
        MHF_CHECK(hunter["monsters"].as_array()[0]["maxSize"].as_number() == 119);
    MHF_CHECK(!hunter.has("name") && !hunter.has("raw") && !event->has("token"));
    MHF_CHECK(Json::parse(event->dump()).has_value());

    MHF_CHECK(game->send(*second));
    const auto saved = session.poll(2000);
    MHF_CHECK(saved && (*saved)["progress"]["saved"].as_bool());
    MHF_CHECK(saved && (*saved)["progress"]["hunter"]["slot"].as_number() == 3);
    MHF_CHECK(game->send(*first)); // replay cannot restore slot 1
    MHF_CHECK(!session.poll(2000));
    MHF_CHECK(game->send("mhfu-progress 1 3 clear"));
    const auto clear = session.poll(2000);
    MHF_CHECK(clear && (*clear)["progress"].is_null());
    MHF_CHECK(game->send(*second));
    MHF_CHECK(!session.poll(2000));
    game.reset();
    const auto disconnected = session.poll(2000);
    MHF_CHECK(disconnected && (*disconnected)["progress"].is_null() && !session.open());
    MHF_CHECK(!session.poll());
    MHF_CHECK(session.close()["progress"].is_null());

    // A different disc cannot use the EU candidate receiver.
    auto other_game = local_link::connect(server->address());
    auto other_peer = server->accept(2000);
    MHF_CHECK(other_game && other_peer);
    ProgressSession unsupported(std::move(other_peer), "ULJM05500", progress::Layout::Eu101Candidate);
    MHF_CHECK(!unsupported.open() && !unsupported.poll());
    return mhf::test::finish("test_progress_session");
}
