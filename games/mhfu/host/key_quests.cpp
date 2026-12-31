#include "key_quests.hpp"

#include "game_ui.hpp"

#include <array>
#include <atomic>
#include <string_view>

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
constexpr std::uint32_t kQuestFlags = 0, kQuestNumber = 0x18, kKeyQuest = 1u << 26;
constexpr std::uint32_t kDetailsPage = 0x6A; // page zero has the reward line and space for the label
constexpr std::uint32_t kFontSize = 0x12C; // the adjacent width and height bytes
constexpr std::uint8_t kLabelSize = 10;
constexpr std::uint32_t kLabelX = 378, kLabelBelowTitle = 20; // to the right of the reward amount
constexpr std::uint32_t kLabelBytes = 32;
// In the order of the game's quest text tables.
constexpr std::array<std::string_view, 6> kLabels{
    "キークエスト", "Key Quest", "Schlüsselquest", "Quête obligatoire", "Misión clave", "Missione chiave",
};
static_assert([] {
    for (const auto label : kLabels) if (label.size() >= kLabelBytes) return false;
    return true;
}());

std::uint32_t labels = 0;
std::atomic<bool> enabled{false};

void on_quest_title(psp::Runtime &rt, psp::Context &ctx) {
    if (!enabled) return;
    auto &mem = rt.memory();
    const auto quest = ctx.gpr[20]; // the selected quest's header in the counter's details screen
    const auto counter = ctx.gpr[21];
    const auto font = ctx.gpr[4];
    if (!counter || !mem.contains(counter, kDetailsPage + 1) || mem.load8(counter + kDetailsPage) != 0 ||
        !quest || !mem.contains(quest, kQuestNumber + 2) ||
        (mem.load32(quest + kQuestFlags) & kKeyQuest) == 0 ||
        !font || !mem.contains(font, kFontSize + 2)) return;
    const auto number = mem.load16(quest + kQuestNumber);
    if (!(number >= 1000 && number < 4000) && !(number >= 10000 && number < 12000)) return;

    psp::Context draw = ctx;
    draw.set_gpr(5, kLabelX);
    draw.set_gpr(6, ctx.gpr[6] + kLabelBelowTitle);
    draw.set_gpr(7, 1); // shadow
    draw.set_gpr(8, GameUi::kYellow);
    draw.set_gpr(9, labels + game_language(mem) * kLabelBytes);
    draw.set_gpr(10, 1);
    draw.set_gpr(11, 1);
    const auto size = mem.load16(font + kFontSize);
    mem.store16(font + kFontSize, kLabelSize | (kLabelSize << 8));
    rt.call(draw, *region::mh_key_quest_print);
    mem.store16(font + kFontSize, size);
}

} // namespace

std::uint32_t game_language(psprecomp::GuestMemory &mem) {
    if constexpr (region::mh_key_quest_language_sys.has_value() && region::mh_key_quest_language_offset.has_value()) {
        const auto system = mem.load32(*region::mh_key_quest_language_sys);
        const auto offset = *region::mh_key_quest_language_offset;
        if (system && mem.contains(system, offset + 4)) {
            const auto selected = mem.load32(system + offset);
            if (selected < kLabels.size()) return selected;
        }
    }
    return region::mh_wiki_text_ja.has_value() ? 0u : 1u; // Japanese disc or English (including FUComplete)
}

void set_key_quests(bool on) { enabled = on; }

void attach_key_quests(psp::Runtime &rt) {
    if (!region::mh_key_quest_print) return;
    const auto block = rt.allocate_kernel_block("key quest labels", static_cast<std::uint32_t>(kLabels.size()) * kLabelBytes);
    if (!block) return;
    labels = *block;
    for (std::uint32_t i = 0; i < kLabels.size(); ++i) {
        const auto label = kLabels[i];
        const auto address = labels + i * kLabelBytes;
        for (std::uint32_t j = 0; j < label.size(); ++j) {
            rt.memory().store8(address + j, static_cast<std::uint8_t>(label[j]));
        }
        rt.memory().store8(address + static_cast<std::uint32_t>(label.size()), 0);
    }
    rt.register_hook("mh_key_quest_title", &on_quest_title);
}

} // namespace mhf::mhfu
