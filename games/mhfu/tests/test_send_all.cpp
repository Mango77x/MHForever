// Everything on the results screen into the Item Box (games/mhfu/host/send_all_logic.hpp): nothing lost, nothing twice.
// A made-up box and item ids: no game data.

#include "check.hpp"
#include "send_all_logic.hpp"

#include <algorithm>
#include <map>
#include <vector>

using namespace mhf::mhfu;

int main() {
    // A box with room for so many of each item, which gives back what does not fit, as the game's routine does.
    std::map<std::uint16_t, int> room{{1, 99}, {2, 3}, {3, 0}}, box;
    std::vector<std::uint16_t> asked;
    const auto add = [&](std::uint16_t item, std::uint16_t count) {
        asked.push_back(item);
        const int fits = std::min<int>(count, room[item]);
        room[item] -= fits;
        box[item] += fits;
        return static_cast<std::uint32_t>(count - fits);
    };

    std::vector<ResultStack> stacks{{1, 5}, {0, 0}, {2, 10}, {3, 4}, {1, 2}};
    SendAllResult r = send_all(stacks, add);
    MHF_CHECK(r.sent == 3 && r.left == 2);
    MHF_CHECK(box[1] == 7 && box[2] == 3 && box[3] == 0);
    MHF_CHECK(stacks[0] == (ResultStack{}) && stacks[4] == (ResultStack{})); // all of it went: the slot is empty
    MHF_CHECK(stacks[2] == (ResultStack{2, 7}));                             // what did not fit stays on the screen
    MHF_CHECK(stacks[3] == (ResultStack{3, 4}));

    // Pressed again: only what stayed is asked for, and nothing is added twice.
    asked.clear();
    r = send_all(stacks, add);
    MHF_CHECK(r.sent == 0 && r.left == 2 && asked == (std::vector<std::uint16_t>{2, 3}));
    MHF_CHECK(box[1] == 7 && box[2] == 3);

    // The game's routine keeps 99 at most and drops the rest: a larger stack, or a count of none, is left alone.
    std::vector<ResultStack> odd{{1, 100}, {1, 0}, {1, -1}};
    asked.clear();
    r = send_all(odd, add);
    MHF_CHECK(asked.empty() && r.sent == 0 && r.left == 3 && odd[0] == (ResultStack{1, 100}));

    // An answer that makes no sense takes nothing off the screen.
    std::vector<ResultStack> one{{1, 5}};
    r = send_all(one, [](std::uint16_t, std::uint16_t) { return 0xFFFFu; });
    MHF_CHECK(r.sent == 0 && r.left == 1 && one[0] == (ResultStack{1, 5}));

    // An empty screen.
    std::vector<ResultStack> none(32);
    r = send_all(none, add);
    MHF_CHECK(r.sent == 0 && r.left == 0);

    return mhf::test::finish("mhfu_send_all");
}
