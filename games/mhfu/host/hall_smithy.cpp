#include "hall_smithy.hpp"

#include "mhf/psp/abi.hpp"
#include "mhf/psp/runtime.hpp"
#include "hall_smithy_text.hpp"
#include "key_quests.hpp"

#include <cstdio>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
using psp::Context;
using psp::Runtime;

// The text manager is also what runs the menus of the village and the hall.
constexpr std::uint32_t kMode = 0, kModeStarted = 8, kModeDelay = 0x1A, kModeTalk = 5, kModeSmithy = 0xB, kDelay = 0x14;
constexpr std::uint32_t kTalkEntry = 0x2C, kTalkPage = 0x3C, kTalkPages = 0x3E; // entry {u32 who, u32 offset}, u16, u16
constexpr std::uint32_t kTalkBase = 0x12D8C;                                    // what the entry's offset is from
constexpr std::uint32_t kSmithy = 0x40;                                         // the smithy's task: its Player first
constexpr std::uint32_t kSmithyStep = 0x20, kSmithyMenu = 0x21;                 // u8; the steps:
constexpr std::uint8_t kStepTalk = 1, kStepMenu = 2, kStepGoodbye = 3;
constexpr std::uint32_t kPlayerFacing = 0x2F4, kNpcId = 0x480; // who the hunter can talk to, and which of them it is
constexpr std::uint8_t kHallFelyne = 0x14;                     // the one waiting for its master, not the quest giver
constexpr std::uint32_t kFocusState = 0x810, kWindowCloses = 3;
constexpr std::uint32_t kGameSysName = 0x4A0;
constexpr std::uint32_t kTalkBlock = 0x1000, kMostPages = 32, kLongestPage = 512;

struct {
    std::filesystem::path folder;
    LocalPlayer local_player = nullptr;
    std::uint32_t block = 0; // {entry, conversation}, in guest memory
    bool no_memory = false;
} g;

std::filesystem::path heard_file(psprecomp::GuestMemory &m) {
    const std::uint32_t sys = m.load32(region::mh_game_sys_ptr.value_or(0));
    if (sys == 0 || !m.contains(sys + kGameSysName, 16)) return {};
    std::string key;
    for (std::uint32_t i = 0; i < 16; ++i) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", static_cast<unsigned>(m.load8(sys + kGameSysName + i)));
        key += hex;
    }
    return g.folder / ("hunter-" + key + ".txt");
}

// The conversation the game has chosen: from its page to the first of type 0. Nothing when it cannot be read.
std::optional<std::vector<TalkPage>> read_talk(psprecomp::GuestMemory &m, std::uint32_t town) {
    const std::uint32_t entry = m.load32(town + kTalkEntry), base = m.load32(town + kTalkBase);
    if (!m.contains(entry, 8)) return std::nullopt;
    const std::uint32_t pages = base + m.load32(entry + 4), count = m.load16(town + kTalkPages);
    std::vector<TalkPage> talk;
    for (std::uint32_t page = m.load16(town + kTalkPage); page < count && talk.size() < kMostPages; ++page) {
        if (!m.contains(pages + 8 * page, 8)) return std::nullopt;
        TalkPage &read = talk.emplace_back();
        read.type = m.load32(pages + 8 * page);
        for (std::uint32_t at = pages + m.load32(pages + 8 * page + 4);; ++at) {
            if (read.text.size() == kLongestPage || !m.contains(at)) return std::nullopt;
            const std::uint8_t letter = m.load8(at);
            if (letter == 0) break;
            read.text += static_cast<char>(letter);
        }
        if (read.type == kTalkLast) return talk;
    }
    return std::nullopt;
}

void change_talk(Runtime &rt, std::uint32_t town) {
    if (g.block == 0 && !g.no_memory) {
        g.block = rt.allocate_kernel_block("hall smithy's words", kTalkBlock).value_or(0);
        g.no_memory = g.block == 0;
    }
    psprecomp::GuestMemory &m = rt.memory();
    if (g.block == 0 || m.load32(town + kTalkEntry) == g.block) return;
    const auto own = read_talk(m, town);
    if (!own) return;
    std::error_code ec;
    const std::filesystem::path heard = heard_file(m);
    const bool known = !heard.empty() && std::filesystem::exists(heard, ec);
    const auto talk = hall_smithy_talk(known ? std::span<const TalkPage>() : std::span<const TalkPage>(*own),
                                       kHallSmithyWords[game_language(m)]);
    if (talk.size() + 8 > kTalkBlock) return;
    m.store32(g.block, kHallFelyne);
    m.store32(g.block + 4, g.block + 8 - m.load32(town + kTalkBase));
    m.copy_in(g.block + 8, talk);
    m.store32(town + kTalkEntry, g.block);
    m.store16(town + kTalkPage, 0);
    m.store16(town + kTalkPages, static_cast<std::uint16_t>(known ? 1 : own->size() + 1));
}

void remember_talk(psprecomp::GuestMemory &m) {
    std::error_code ec;
    const std::filesystem::path heard = heard_file(m);
    if (heard.empty() || std::filesystem::exists(heard, ec)) return;
    std::filesystem::create_directories(g.folder, ec);
    if (!std::ofstream(heard)) std::fprintf(stderr, "[hall-smithy] cannot write %s\n", heard.string().c_str());
}

// The smithy's own end: the goodbye it would say first is a page of the smith's words, which the Felyne does not have,
// and it takes the camera off who speaks, where it is not in the hall (the game then crashed).
void close_smithy(Runtime &rt, const Context &ctx, std::uint32_t town) {
    psprecomp::GuestMemory &m = rt.memory();
    const auto call = [&](std::uint32_t function, std::uint32_t a0, std::uint32_t a1) {
        Context c = ctx;
        c.gpr[4] = a0;
        c.gpr[5] = a1;
        rt.call(c, function);
    };
    call(*region::mh_hall_smithy_face, m.load32(town + kSmithy), 0);
    call(*region::mh_hall_smithy_model_free, town + kSmithy, 0);
    call(*region::mh_hall_smithy_window, town, kWindowCloses);
    const std::uint32_t focus = m.load32(*region::mh_hall_smithy_focus_ptr);
    if (m.contains(focus + kFocusState)) {
        if (const auto state = m.load8(focus + kFocusState); state == 1 || state == 2) call(*region::mh_hall_smithy_focus_end, focus, 0);
    }
    m.store8(town + kModeStarted, 0);
    m.store32(town + kMode, 0);
    m.store16(town + kModeDelay, kDelay);
    m.store8(town + kSmithy + kSmithyStep, 0);
}

} // namespace

void set_hall_smithy(std::filesystem::path folder, LocalPlayer local_player) {
    g.folder = std::move(folder);
    g.local_player = local_player;
}

void hall_smithy_update(Runtime &rt, const Context &ctx) {
    if constexpr (kHallSmithyMapped) {
        psprecomp::GuestMemory &m = rt.memory();
        const std::uint32_t town = m.load32(*region::mh_text_manager_ptr);
        if (g.local_player == nullptr || town == 0 || !m.contains(town, kTalkBase + 4)) return;
        const std::uint32_t mode = m.load32(town + kMode);
        if (mode != kModeTalk && mode != kModeSmithy) return;
        const std::uint32_t player = g.local_player(m);
        const std::uint32_t npc = player != 0 ? m.load32(player + kPlayerFacing) : 0;
        if (npc == 0 || !m.contains(npc + kNpcId) || m.load8(npc + kNpcId) != kHallFelyne) return;
        if (mode == kModeTalk) {
            m.store8(town + kSmithy + kSmithyStep, 0);
            m.store8(town + kSmithy + kSmithyMenu, 0);
            m.store32(town + kMode, kModeSmithy);
            return;
        }
        switch (m.load8(town + kSmithy + kSmithyStep)) {
        case kStepTalk: change_talk(rt, town); break;
        case kStepMenu: remember_talk(m); break;
        case kStepGoodbye: close_smithy(rt, ctx, town); break;
        default: break;
        }
    }
}

} // namespace mhf::mhfu
