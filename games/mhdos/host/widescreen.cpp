// Widescreen: the 3D shows more to the sides, and the 2D keeps its shape.
//
// The console's picture stays 512 pixels across and is shown wider, so the camera is widened by as much. The renderer
// narrows the 2D (GSGpuRenderer::SetWide) toward the middle; the quest HUD's parts are kept at their own edge by telling
// it, inside the game's list of drawing packets, where each part starts and ends.

#include "widescreen.hpp"

#include "hooks.hpp"

#include "game_overrides.h"
#include "ps2_runtime_macros.h"
#include "runtime/gs/gs_gpu_renderer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace mhf::mhdos {
namespace {

std::atomic<float> g_wide{1.0f};

constexpr float kMiddle = 256.0f; // of the picture's width

constexpr std::uint32_t kSetPerspective = 0x2EC670; // (slot, near, far, field of view, aspect)
constexpr std::uint32_t kBuildPlanes = 0x2F9480;    // (planes, field of view, aspect, near, far): what is not in view
constexpr std::uint32_t kSetViewport = 0x2EC950;    // (matrix, x, y, width, height, ...): where the 3D goes
constexpr std::uint32_t kProjectPoint = 0x2EE910;   // (out, point): a place in the world on the screen, for names and marks

// Floating-point arguments start at f12.
void set_perspective(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    ctx->f[15] *= g_wide;
    Hook<kSetPerspective>::original(rdram, ctx, runtime);
}

void build_planes(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    if (const float wide = g_wide; wide > 1.0f) ctx->f[13] = 1.0f / (ctx->f[13] * wide); // the game divides by it
    Hook<kBuildPlanes>::original(rdram, ctx, runtime);
}

// A picture in a menu (the hunter being dressed) moves toward the middle with the 2D around it.
void set_viewport(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    if (const float wide = g_wide; wide > 1.0f) {
        const float middle = static_cast<float>(static_cast<std::int32_t>(getRegU32(ctx, 5))) + static_cast<float>(static_cast<std::int32_t>(getRegU32(ctx, 7))) / 2.0f;
        const float moved = kMiddle + (middle - kMiddle) / wide;
        SET_GPR_S32(ctx, 5, static_cast<std::int32_t>(getRegU32(ctx, 5)) + static_cast<std::int32_t>(std::lround(moved - middle)));
    }
    Hook<kSetViewport>::original(rdram, ctx, runtime);
}

// Something to do when a function of the game's returns. It may be left halfway, for another thread of the console's, and
// go on later without us: it is sent back to an address of ours, which does it and goes on to the caller.
struct Return {
    void (*then)(std::uint8_t* rdram, std::uint32_t value) = nullptr;
    std::uint32_t value = 0;
    std::uint32_t caller = 0;
};
std::vector<Return> g_returns;
constexpr std::uint32_t kReturn = 0x10000C; // inside the program's first function, where nothing jumps

void returned(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* /*runtime*/) {
    if (g_returns.empty()) return;
    const Return r = g_returns.back();
    g_returns.pop_back();
    r.then(rdram, r.value);
    ctx->pc = r.caller;
}

void call(PS2Runtime::RecompiledFunction original, Return r, std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    if (g_returns.size() > 16) g_returns.clear(); // the game dropped a thread halfway
    r.caller = getRegU32(ctx, 31);
    g_returns.push_back(r);
    SET_GPR_U32(ctx, 31, kReturn);
    original(rdram, ctx, runtime);
    if (ctx->pc == kReturn) returned(rdram, ctx, runtime);
}

// Adds a packet to the game's list, as its own functions do: the memory comes from the frame's pool, and the last packet,
// which ended the list, now goes on to this one.
constexpr std::uint32_t kPoolNext = 0x219080, kPoolEnd = 0x21907C;
constexpr std::uint32_t kList = 0x2189B0, kLastAddress = kList + 0x34, kLastPacket = kList + 0x38;

void mark(std::uint8_t* rdram, std::uint32_t label) {
    const std::uint32_t last = read32(rdram, kLastPacket);
    const std::uint32_t kind = read32(rdram, kLastAddress) >> 28; // 1 and 2 are linked in other ways
    if (last == 0 || kind == 1 || kind == 2 || kind > 5 || ((read32(rdram, last) >> 28) & 7u) != 7u) return;
    const std::uint32_t at = (read32(rdram, kPoolNext) + 15u) & ~15u;
    if (at + 0x30u > read32(rdram, kPoolEnd)) return;
    write32(rdram, kPoolNext, at + 0x30u);
    const std::uint32_t packet[12] = {
        0xF0000002u, 0, 0x13000000u, 0x50000002u, // DMA: the end, two quadwords; VIF: when the VU1 is done, to the GS
        0x00008001u, 0x10000000u, 0xEu, 0,        // GIF: one register by number
        label, 0, 0x62u, 0,                       // LABEL
    };
    std::memcpy(rdram + (at & 0x1FFFFFFu), packet, sizeof packet);
    const std::uint32_t address = at & 0x0FFFFFFFu;
    write32(rdram, last, (read32(rdram, last) & 0xFFFFu) | 0x20000000u);
    write32(rdram, last + 4, address);
    write32(rdram, kLastAddress, address);
    write32(rdram, kLastPacket, at);
}

void mark_edge(std::uint8_t* rdram, std::uint32_t edge) { mark(rdram, ps2_gs_mark::EdgeLabel + edge); }

// A place in the world was put on the screen: widened as the camera is, and told to the renderer, whose pictures in between
// move only the 2D that goes with one.
void placed(std::uint8_t* rdram, std::uint32_t point) {
    const float x = kMiddle + (read_float(rdram, point) - kMiddle) * g_wide, y = read_float(rdram, point + 4);
    write_float(rdram, point, x);
    const auto coordinate = [](float at) {
        return static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(std::clamp(at, -4096.0f, 4096.0f))) - ps2_gs_mark::kPlaceFrom, 0, 0xFFF));
    };
    mark(rdram, ps2_gs_mark::PlaceLabel | coordinate(x) << 12 | coordinate(y));
}

void project_point(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    call(Hook<kProjectPoint>::original, {placed, getRegU32(ctx, 4)}, rdram, ctx, runtime);
}

enum Edge : std::uint32_t { Middle = 0, Left = 1, Right = 2 };
Edge g_edge = Middle; // of the part of the HUD being drawn

void end_part(std::uint8_t* rdram, std::uint32_t /*value*/) {
    g_edge = Middle;
    mark_edge(rdram, Middle);
}

// The village's code and the quests' take turns at this place in memory: which is there now, and the village's number.
constexpr std::uint32_t kOverlay = 0x6AF204, kVillage = 4;

template <std::uint32_t Address, Edge Side>
struct Part {
    static void draw(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
        const bool here = Address < kOverlay || read32(rdram, kOverlay) == kVillage;
        if (g_wide <= 1.0f || !here) return Hook<Address>::original(rdram, ctx, runtime);
        g_edge = Side;
        mark_edge(rdram, Side);
        call(Hook<Address>::original, {end_part}, rdram, ctx, runtime);
    }
    static void install(PS2Runtime& runtime) { Hook<Address>::install(runtime, draw); }
};

// Text is only kept here, with the pen's place, and drawn after everything else, when the marks no longer count: the pen
// is moved to where narrowing toward the middle puts the text at the edge.
constexpr std::uint32_t kPrint = 0x2E6AB0, kFont = 0x581940, kPenX = 0x50;
constexpr float kPenMiddle = 320.0f; // the pen counts 640 across, not the picture's 512

void set_pen(std::uint8_t* rdram, std::uint32_t x) {
    const auto pen = static_cast<std::uint16_t>(x);
    std::memcpy(rdram + ((read32(rdram, kFont) + kPenX) & 0x1FFFFFFu), &pen, sizeof pen);
}

void print(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    if (g_edge == Middle) return Hook<kPrint>::original(rdram, ctx, runtime);
    const std::uint32_t pen = read32(rdram, read32(rdram, kFont) + kPenX) & 0xFFFFu;
    const auto shift = static_cast<std::int32_t>(std::lround(kPenMiddle * (g_wide - 1.0f)));
    set_pen(rdram, pen + static_cast<std::uint32_t>(g_edge == Left ? -shift : shift));
    call(Hook<kPrint>::original, {set_pen, pen}, rdram, ctx, runtime);
}

void apply(PS2Runtime& runtime) {
    runtime.registerFunction(kReturn, returned);
    Hook<kSetPerspective>::install(runtime, set_perspective);
    Hook<kBuildPlanes>::install(runtime, build_planes);
    Hook<kSetViewport>::install(runtime, set_viewport);
    Hook<kProjectPoint>::install(runtime, project_point);
    Hook<kPrint>::install(runtime, print);
    Part<0x34E7D0, Left>::install(runtime);  // the clock, health and stamina
    Part<0x6F70F0, Left>::install(runtime);  // the village's clock
    Part<0x7900E0, Left>::install(runtime);  // what the hunter stands at, under it
    Part<0x3503F0, Left>::install(runtime);  // the weapon's sharpness
    Part<0x351090, Left>::install(runtime);  // the bowgun's clip
    Part<0x352B50, Left>::install(runtime);  // and its ammunition
    Part<0x34DE80, Left>::install(runtime);  // the party
    Part<0x34B530, Right>::install(runtime); // the map
    Part<0x34B610, Right>::install(runtime); // the item in hand
    Part<0x34DC60, Right>::install(runtime); // and its name
    Part<0x34D760, Right>::install(runtime); // the frame and the buttons of a gunner's ammunition list
}

} // namespace

void set_wide(float stretch) { g_wide = stretch; }

} // namespace mhf::mhdos

PS2_REGISTER_GAME_OVERRIDE("Monster Hunter Dos: widescreen", "SLPM_662.80", 0, 0, mhf::mhdos::apply)
