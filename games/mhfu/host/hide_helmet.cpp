#include "hide_helmet.hpp"

#include <mhf/psp/runtime.hpp>

#include <atomic>
#include <cstdint>

// The game shows a hunter without a helmet, or with one that has no model (a piercing), with their face as the head's
// model; the hair is a piece of its own and always there. Two answers make it do so: the head's model number, 0 for
// none, and whether the head's armor has a model. The hooks give those two answers where the game asks them to load or
// draw the hunter, and nowhere else: the equipment, what it is worth and what the others are sent are never touched,
// nor is the smithy's view of a helmet.

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
constexpr std::uint32_t kGamePlayerSlot = 0x28, kGamePlayers = 0x30, kGamePlayerStride = 0x8C, kPlayerSlots = 6;
constexpr std::uint32_t kPlayerSlot = 0x1E6; // u16 in Player
constexpr std::uint32_t kFirst = 0, kHead = 2; // the model's pieces: legs, hair, head, chest, arms, waist
constexpr int kV0 = 2, kV1 = 3, kS0 = 16, kS2 = 18, kS3 = 19, kS4 = 20, kS5 = 21;

std::atomic<bool> wanted{false}; // the player's choice
// What the loaded model was given. The choice becomes it only when a load begins, at the first piece: in between, the
// game must keep getting the answer that goes with the model it has.
bool enabled = false;

std::uint32_t game_sys(psp::Runtime &rt) {
    const auto &mem = rt.memory();
    const std::uint32_t game = mem.load32(*region::mh_game_sys_ptr);
    return game != 0 && mem.contains(game, kGamePlayers + kPlayerSlots * kGamePlayerStride) ? game : 0;
}

// Whether `slot` is this machine's hunter: 0 in the village and the halls, any of them in a quest with others.
bool own_slot(psp::Runtime &rt, std::uint32_t slot) {
    const std::uint32_t game = game_sys(rt);
    return game != 0 && slot == rt.memory().load8(game + kGamePlayerSlot);
}

bool own_player(psp::Runtime &rt, std::uint32_t player) {
    const auto &mem = rt.memory();
    return mem.contains(player + kPlayerSlot, 2) && own_slot(rt, mem.load16(player + kPlayerSlot));
}

// The head's model number, v0, of the hunter whose entry in GameSys is v1.
void on_model_of_slot(psp::Runtime &rt, psp::Context &ctx) {
    if (!enabled) return;
    const std::uint32_t game = game_sys(rt);
    if (game != 0 && ctx.gpr[kV1] == game + kGamePlayers + rt.memory().load8(game + kGamePlayerSlot) * kGamePlayerStride) ctx.gpr[kV0] = 0;
}

// The same from the equipment of the hunter in the village, always this machine's.
void on_model_of_player(psp::Runtime &, psp::Context &ctx) {
    if (enabled) ctx.gpr[kV0] = 0;
}

// One piece changed in the village: s0 the piece, s4 the model of what is now worn.
void on_model_of_piece(psp::Runtime &, psp::Context &ctx) {
    if (ctx.gpr[kS0] != kHead) return;
    enabled = wanted;
    if (enabled) ctx.gpr[kS4] = 0;
}

// v0, whether the armor has a model: s4 the hunter's slot, s3 the piece about to be loaded.
void on_flag_load(psp::Runtime &rt, psp::Context &ctx) {
    if (!own_slot(rt, ctx.gpr[kS4])) return;
    if (ctx.gpr[kS3] == kFirst) enabled = wanted;
    if (enabled && ctx.gpr[kS3] == kHead) ctx.gpr[kV0] = 0;
}

// The same for the head of the Player in s3 (its model's parts) and in s2 (a helmet's own effects).
void on_flag_parts(psp::Runtime &rt, psp::Context &ctx) {
    if (enabled && own_player(rt, ctx.gpr[kS3])) ctx.gpr[kV0] = 0;
}
void on_flag_effects(psp::Runtime &rt, psp::Context &ctx) {
    if (enabled && own_player(rt, ctx.gpr[kS2])) ctx.gpr[kV0] = 0;
}

// The same while the village changes the equipment: s5 the piece. The first of the four begins the change.
void on_flag_swap_begin(psp::Runtime &, psp::Context &ctx) {
    if (ctx.gpr[kS5] == kFirst) enabled = wanted;
    if (enabled && ctx.gpr[kS5] == kHead) ctx.gpr[kV0] = 0;
}
void on_flag_swap(psp::Runtime &, psp::Context &ctx) {
    if (enabled && ctx.gpr[kS5] == kHead) ctx.gpr[kV0] = 0;
}

} // namespace

void set_hide_helmet(bool on) { wanted = on; }

void attach_hide_helmet(psp::Runtime &rt, bool on) {
    enabled = wanted = on;
    if constexpr (kHideHelmetMapped) {
        rt.register_hook("mh_head_model_of_slot", &on_model_of_slot);
        rt.register_hook("mh_head_model_of_player", &on_model_of_player);
        rt.register_hook("mh_head_model_of_piece", &on_model_of_piece);
        rt.register_hook("mh_head_flag_load", &on_flag_load);
        rt.register_hook("mh_head_flag_parts", &on_flag_parts);
        rt.register_hook("mh_head_flag_effects", &on_flag_effects);
        rt.register_hook("mh_head_flag_swap_a", &on_flag_swap_begin);
        for (const char *name : {"mh_head_flag_swap_b", "mh_head_flag_swap_c", "mh_head_flag_swap_d"}) {
            rt.register_hook(name, &on_flag_swap);
        }
    }
}

} // namespace mhf::mhfu
