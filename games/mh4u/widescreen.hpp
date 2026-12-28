#pragma once

// Monster Hunter 4 Ultimate wider than the 3DS's top screen (docs/15-mh4u-plan.md, M9): the cameras' projections are
// widened by the ratio of the window's shape to the top screen's (more to the sides, the same height: Hor+), and the
// window stretches the top screen to that shape. The picture keeps its 400 x 240 pixels at the chosen scale. The 2D
// layouts drawn into it (the HUD, menus, dialogs) are drawn narrower by the same factor, so that they keep their
// proportions once stretched, centred: their vertex shader takes the layout's orthographic projection in uniforms
// c24 to c27, whose c25.z is 2 / the screen's width (1/200 on the top screen), and the GPU changes that one number
// in the copy of the uniforms each such draw is shaded with (Pica::set_vertex_patch).
//
// The cameras' getProjMatrix() is virtual, so the title reaches it through the code library's lookup, where
// CodeLibrary::replace puts ours: it runs the original and divides the matrix's first element. Culling follows, since
// the game derives its frustum from that matrix every frame. It is function 19 of each camera class's table of virtual
// functions; scripts/mh4u_addresses.py finds each release's (addresses.hpp).

#include "addresses.hpp"
#include "code_library.hpp"
#include "guest_memory.hpp"
#include "pica.hpp"
#include "recomp_abi.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace mhf::mh4u {

class Widescreen {
public:
    static constexpr float kNative = 400.0f / 240.0f;

    // Puts the cameras' functions in place, once, before the title runs; set() then says how wide, at any time.
    static void install(ctr::CodeLibrary& code, ctr::GuestMemory& memory, const Addresses& at) {
        memory_ = &memory;
        at_ = at;
        // One a mod changed has no recompiled code to run first, and stays as the mod left it.
        const auto widen = [&](int i, ctr::recomp::Code wider) {
            if (code.lookup(at.cameras[i]) != nullptr) originals_[i] = code.replace(at.cameras[i], wider);
        };
        widen(0, &projection<0>);
        widen(1, &projection<1>);
        widen(2, &projection<2>);
    }

    // Widens the view to `aspect` (width over height), or leaves it as the 3DS has it when it is the 3DS's own. Called
    // between two runs of the title, by the thread that runs it.
    static void set(ctr::Pica& pica, float aspect) {
        const bool wider = aspect != kNative;
        factor_ = wider ? kNative / aspect : 1.0f;
        pica.set_vertex_patch(!wider ? nullptr : at_.more_layouts ? &narrower_layouts_and_text : &narrower_layouts);
        pica.set_layout_width(wider && at_.more_layouts ? factor_ : 0.0f);
    }

    // The share of the top screen's width the layouts have.
    static float layout_width() { return factor_; }

private:
    // The cameras' getProjMatrix (addresses.hpp) returns the matrix by
    // value: the result's address in r0, the camera in r1.

    // A draw of the top screen's layouts: their projection's 1/200 across and 1/120 down.
    static void narrower_layouts(std::array<ctr::Pica::Vec4, 96>& floats) {
        float& across = floats[25][2];
        if (std::fabs(across - 0.005f) < 1e-7f && std::fabs(floats[24][3] - 1.0f / 120.0f) < 1e-7f) across *= factor_;
    }

    // 3 Ultimate draws its text, dialogs and touch-screen-like windows with more shaders than its HUD. Those have the
    // same projection in two rows of their own, the screen's height in one and its width in the next, whose origin is the
    // left edge: the whole row is narrowed, about the middle. One, whose geometry shader makes each sprite of a point, has
    // both in c12, the two scales and the two origins. Rows left from an earlier draw do no harm to one that does not
    // read them.
    static void narrower_layouts_and_text(std::array<ctr::Pica::Vec4, 96>& floats) {
        narrower_layouts(floats);
        const auto is = [](float value, float wanted) { return std::fabs(std::fabs(value) - wanted) < 1e-7f; };
        constexpr float kDown = 1.0f / 120.0f, kAcross = 0.005f;
        for (const std::size_t row : {8, 14, 18}) {
            const auto& down = floats[row];
            auto& across = floats[row + 1];
            if ((is(down[2], kDown) && is(across[3], kAcross)) || (is(down[3], kDown) && is(across[2], kAcross))) {
                for (float& v : across) v *= factor_;
            }
        }
        if (is(floats[12][2], kAcross) && is(floats[12][3], kDown)) {
            floats[12][0] *= factor_;
            floats[12][2] *= factor_;
        }
    }

    template <int I>
    static void projection(ctr::recomp::Context* ctx) {
        const std::uint32_t out = ctx->r[0];
        const std::uint32_t camera = ctx->r[1];
        // Asked by the interface to put a mark over something: its layouts are drawn narrower, so the place it works out
        // with the title's own matrix is where the thing is in the wider picture.
        const bool for_interface = ctx->r[14] >= at_.interface_begin && ctx->r[14] < at_.interface_end;
        // The original must run to its end before the matrix is changed: no time slice ends inside it.
        const std::int32_t budget = ctx->budget;
        constexpr std::int32_t kPlenty = std::numeric_limits<std::int32_t>::max() / 2;
        ctx->budget = kPlenty;
        if (originals_[I] != nullptr) originals_[I](ctx);
        ctx->budget = budget - (kPlenty - ctx->budget);
        if (ctx->exit != ctr::recomp::kExitNone || factor_ == 1.0f || for_interface || on_bottom_screen(camera)) return;
        try {
            const std::uint32_t bits = memory_->read32(out);
            float m00 = 0;
            std::memcpy(&m00, &bits, 4);
            m00 *= factor_;
            std::uint32_t scaled = 0;
            std::memcpy(&scaled, &m00, 4);
            memory_->write32(out, scaled);
        } catch (const ctr::GuestFault&) {
        }
    }

    // The touch screen has a camera of its own (viewport 7), which keeps its shape.
    static bool on_bottom_screen(std::uint32_t camera) {
        try {
            const std::uint32_t system = memory_->read32(at_.camera); // sCamera
            if (system == 0) return false;
            for (std::uint32_t i = 0; i < 8; ++i) {
                const std::uint32_t viewport = system + at_.viewports + i * at_.viewport_size;
                if (memory_->read32(viewport + 0x04) == camera && memory_->read8(viewport + at_.viewport_display) == 1) return true;
            }
        } catch (const ctr::GuestFault&) {
        }
        return false;
    }

    static inline ctr::GuestMemory* memory_{};
    static inline Addresses at_{};
    static inline float factor_{1.0f};
    static inline std::array<ctr::recomp::Code, 3> originals_{};
};

} // namespace mhf::mh4u
