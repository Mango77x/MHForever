#include "hunter_progress_wire.hpp"
#include "check.hpp"

#include <limits>
#include <string>

using namespace mhf::mhfu::progress;

int main() {
    const Snapshot s{2, 76543, {0, 7, 32, 47}, {1, 1104, 2101}, {{2, 300, 8, 82, 119}}};
    const Update first{1, 1, false, s};
    const auto wire = encode_update(first);
    MHF_CHECK(wire && decode_update(*wire) == first);
    if (!wire) return mhf::test::finish("test_mhfu_hunter_progress_wire");
    MHF_CHECK(!decode_update(*wire + " extra"));
    MHF_CHECK(!decode_update(*wire + "\n"));
    MHF_CHECK(!decode_update(*wire + " "));
    MHF_CHECK(!decode_update(std::string(max_progress_line + 1, '1')));
    for (const auto *bad : {
        "mhfu-progress 2 1 clear", "mhfu-progress 1 0 clear", "mhfu-progress 1 4294967296 clear",
        "mhfu-progress 1 1 clear extra", "mhfu-progress 1 1 snapshot 0 0 1 0 0 0 0",
        "mhfu-progress 1 1 snapshot 1 2 1 0 0 0 0",
        "mhfu-progress 1 1 snapshot 1 0 9 0 0 0 0", // HR does not match the quest list.
        "mhfu-progress 1 1 snapshot 1 0 1 0 49", // Overlong award count.
        "mhfu-progress 1 1 snapshot 1 0 1 0 2 7 7 0 0", // Duplicate award.
        "mhfu-progress 1 1 snapshot 1 0 1 0 1 48 0 0",
        "mhfu-progress 1 1 snapshot 1 0 1 0 0 1 2014 0", // Reserved quest.
        "mhfu-progress 1 1 snapshot 1 0 1 0 0 0 1 2 65536 0 0 0",
        "mhfu-progress 1 1 snapshot 1 0 1 0 0 0 1 2 0 0 0 0",
        "mhfu-progress 1 1 snapshot 1 0 1 0 0 0 1 2 1",
        "mhfu-progress 1 1 snapshot 1 0 1 -1 0 0 0",
    }) MHF_CHECK(!decode_update(bad));

    Receiver receiver(Layout::Eu101Candidate);
    MHF_CHECK(receiver.accept(*wire) && receiver.current() == first);
    MHF_CHECK(!receiver.accept(*wire)); // Replay.
    MHF_CHECK(!receiver.accept("malformed") && receiver.current() == first);
    const Update second{2, 3, true, s};
    const auto next = encode_update(second);
    MHF_CHECK(next && receiver.accept(*next) && receiver.current() == second);
    MHF_CHECK(receiver.accept("mhfu-progress 1 3 clear") && !receiver.current());
    MHF_CHECK(!receiver.accept(*wire) && !receiver.current()); // Old character cannot reappear.
    receiver.close();
    MHF_CHECK(!receiver.accept("mhfu-progress 1 4 clear"));
    Receiver unsupported(Layout::Unsupported);
    MHF_CHECK(!unsupported.accept(*wire));
    Receiver fresh(Layout::Eu101Candidate);
    MHF_CHECK(fresh.accept(*wire)); // New connection has its own sequence.

    Snapshot full;
    full.play_seconds = std::numeric_limits<std::uint32_t>::max();
    for (unsigned id = 0; id < award_count; ++id) full.awards.push_back(id);
    for (unsigned id = 1; id <= 22006; ++id) if (is_mapped_quest(id)) full.quests.push_back(id);
    MHF_CHECK(full.quests.size() == quest_count);
    full.hunter_rank = hunter_rank_for(full.quests);
    MHF_CHECK(full.hunter_rank == 9);
    for (unsigned id = 1; id < monster_slots; ++id) full.monsters.push_back({id, 65535, 65535, 65535, 65535});
    const Update maximum{std::numeric_limits<std::uint32_t>::max(), 3, true, full};
    const auto encoded = encode_update(maximum);
    MHF_CHECK(encoded && encoded->size() <= max_progress_line && decode_update(*encoded) == maximum);
    full.awards.push_back(48);
    MHF_CHECK(!encode_update({1, 1, true, full}));
    MHF_CHECK(!encode_update({1, 1, false, std::nullopt}));
    MHF_CHECK(!encode_update({1, 0, true, std::nullopt}));
    MHF_CHECK(decode_update("mhfu-progress 1 1 clear") == (Update{1, 0, false, std::nullopt}));
    return mhf::test::finish("test_mhfu_hunter_progress_wire");
}
