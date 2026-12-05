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
// the game derives its frustum from that matrix every frame. Approach and addresses from MH4UltimateDC (GPL-3.0,
// docs/research/widescreen.md, USA 1.3.0); the European 1.0's were found through each camera class's table of virtual
// functions.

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

    // Widens the view to `aspect` (width over height); nothing when it is the 3DS's own.
    static void install(ctr::CodeLibrary& code, ctr::GuestMemory& memory, ctr::Pica& pica, float aspect) {
        memory_ = &memory;
        pica.set_vertex_patch(&narrower_layouts);
        factor_ = kNative / aspect;
        originals_[0] = code.replace(kCameras[0], &projection<0>);
        originals_[1] = code.replace(kCameras[1], &projection<1>);
        originals_[2] = code.replace(kCameras[2], &projection<2>);
    }

private:
    // uMhCamera (play), uFreeCamera and uMotionCamera (cutscenes): getProjMatrix (USA 1.3.0: 0x00c46380, 0x002535f8,
    // 0x0032e338). It returns the matrix by value: the result's address in r0, the camera in r1.
    static constexpr std::array<std::uint32_t, 3> kCameras = {0x00c45d38, 0x002534c8, 0x0032e224};
    static constexpr std::uint32_t kCameraSystem = 0x01057294; // sCamera's instance: 8 viewports of 0x1a8 bytes at +0x18

    // A draw of the top screen's layouts: their projection's 1/200 across and 1/120 down.
    static void narrower_layouts(std::array<ctr::Pica::Vec4, 96>& floats) {
        float& across = floats[25][2];
        if (std::fabs(across - 0.005f) < 1e-7f && std::fabs(floats[24][3] - 1.0f / 120.0f) < 1e-7f) across *= factor_;
    }

    template <int I>
    static void projection(ctr::recomp::Context* ctx) {
        const std::uint32_t out = ctx->r[0];
        const std::uint32_t camera = ctx->r[1];
        // The original must run to its end before the matrix is changed: no time slice ends inside it.
        const std::int32_t budget = ctx->budget;
        constexpr std::int32_t kPlenty = std::numeric_limits<std::int32_t>::max() / 2;
        ctx->budget = kPlenty;
        if (originals_[I] != nullptr) originals_[I](ctx);
        ctx->budget = budget - (kPlenty - ctx->budget);
        if (ctx->exit != ctr::recomp::kExitNone || on_bottom_screen(camera)) return;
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
            const std::uint32_t system = memory_->read32(kCameraSystem);
            if (system == 0) return false;
            for (std::uint32_t i = 0; i < 8; ++i) {
                const std::uint32_t viewport = system + 0x18 + i * 0x1a8;
                if (memory_->read32(viewport + 0x04) == camera && memory_->read8(viewport + 0x16) == 1) return true;
            }
        } catch (const ctr::GuestFault&) {
        }
        return false;
    }

    static inline ctr::GuestMemory* memory_{};
    static inline float factor_{1.0f};
    static inline std::array<ctr::recomp::Code, 3> originals_{};
};

} // namespace mhf::mh4u
