// The game's ways to its online play. Its servers are gone and nothing stands in for them yet, a PSP cannot be connected
// to this computer as to a PS2, and the network settings are another program of the disc's: the game would wait for them
// forever. Choosing any of them says so instead.

#include "hooks.hpp"
#include "player.hpp"

#include "game_overrides.h"
#include "ps2_runtime_macros.h"

#include <chrono>

namespace {

using mhf::mhdos::Hook;
using mhf::mhdos::read32;

// Which overlay is loaded at each of the two places, and the one these menus belong to.
constexpr std::uint32_t kMenuOverlay = 0x8FAE04, kMenus = 6;
constexpr std::uint32_t kSelectOverlay = 0x6AF204, kSelect = 2;

// The menus: called once a frame with the buttons held and those just pressed.
constexpr std::uint32_t kMenuTask = 0x8FB700;
constexpr std::uint32_t kMenuState = 0x933380, kStep = 0x04, kMenuCursor = 0x24, kModeCursor = 0x28;
constexpr std::uint32_t kChoosingMenu = 3, kConnect = 5; // the game menu's last entry
constexpr std::uint32_t kChoosingMode = 5, kCity = 0;

// The network options: called once a frame with the buttons just pressed.
constexpr std::uint32_t kNetworkOptions = 0x6B9050;
constexpr std::uint32_t kNetworkState = 0x6D21A0, kNetworkCursor = 0x28, kConnectionSettings = 3;

constexpr std::uint32_t kConfirm = 0x20 | 0x8000; // Circle, and Start in the game menu

void say(const char* title, const char* reason, const char* detail) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point again{};
    if (Clock::now() < again) return;
    again = Clock::now() + std::chrono::seconds(5);
    mhf::ps2::notify(title, reason, detail);
}

void menu_task(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    const std::uint32_t pressed = getRegU32(ctx, 5);
    if (read32(rdram, kMenuOverlay) == kMenus && (pressed & kConfirm) != 0) {
        const std::uint32_t menu = read32(rdram, kMenuState), step = read32(rdram, menu + kStep);
        if (step == kChoosingMode && read32(rdram, menu + kModeCursor) == kCity) {
            SET_GPR_U32(ctx, 5, pressed & ~kConfirm);
            say("City", "Online play is not available yet", "Choose Village to play offline.");
        } else if (step == kChoosingMenu && read32(rdram, menu + kMenuCursor) == kConnect) {
            SET_GPR_U32(ctx, 5, pressed & ~kConfirm);
            say("Connect", "Not available", "Connecting a PSP is not supported.");
        }
    }
    Hook<kMenuTask>::original(rdram, ctx, runtime);
}

void network_options(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    const std::uint32_t pressed = getRegU32(ctx, 4);
    if (read32(rdram, kSelectOverlay) == kSelect && (pressed & kConfirm) != 0
        && read32(rdram, read32(rdram, kNetworkState) + kNetworkCursor) == kConnectionSettings) {
        SET_GPR_U32(ctx, 4, pressed & ~kConfirm);
        say("Connection settings", "Not available", "Online play is not available yet.");
    }
    Hook<kNetworkOptions>::original(rdram, ctx, runtime);
}

void apply(PS2Runtime& runtime) {
    Hook<kMenuTask>::install(runtime, menu_task);
    Hook<kNetworkOptions>::install(runtime, network_options);
}

} // namespace

PS2_REGISTER_GAME_OVERRIDE("Monster Hunter Dos: online play", "SLPM_662.80", 0, 0, apply)
