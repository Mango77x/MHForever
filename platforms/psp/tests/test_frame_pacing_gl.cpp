#include "check.hpp"
#include "gl_backend.hpp"

#include <SDL3/SDL.h>

#include <cstdio>

namespace {

int exercise(SDL_Window *window) {
    using namespace mhf::psp;
    psprecomp::GuestMemory memory(32u * 1024u * 1024u);
    OverlayImage overlay;
    LiveSettings live;
    auto backend = make_gl_backend(window, 1, memory, TextureFilter::Auto, &overlay, 30, &live);
    if (!backend) return 77;

    live.frame_pacing.start(FramePacingCapture::Clock::now());
    const auto present = [&] { backend->present(psprecomp::GuestMemory::kVramPhysicalBase, 512, 3); };
    present();
    backend->tick(); // redraw only
    present();
    auto result = live.frame_pacing.finish();
    MHF_CHECK(result.has_value());
    if (result) {
        MHF_CHECK(result->intervals == 1 && result->interpolated == 0);
        MHF_CHECK(result->diagnostics[PacingEvent::Disabled] == 1);
        MHF_CHECK(result->diagnostics[PacingEvent::Generated] == 0);
    }

    live.fps = 60;
    overlay.continuous = true;
    live.frame_pacing.start(FramePacingCapture::Clock::now());
    present(); // menu swap, applies 60 FPS
    present();
    backend->tick();
    MHF_CHECK(!live.frame_pacing.finish());

    overlay.continuous = false;
    live.frame_pacing.start(FramePacingCapture::Clock::now());
    present();
    present();
    result = live.frame_pacing.finish();
    MHF_CHECK(result.has_value());
    if (result) {
        MHF_CHECK(result->intervals == 1 && result->interpolated == 0);
        MHF_CHECK(result->diagnostics[PacingEvent::NoRenderTarget] == 1);
        MHF_CHECK(result->diagnostics[PacingEvent::Disabled] == 0);
        MHF_CHECK(result->diagnostics[PacingEvent::NonInterpolatedSwapFailed] == 0);
    }
    return mhf::test::finish("frame pacing OpenGL");
}

} // namespace

int main() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL video unavailable: %s\n", SDL_GetError());
        return 77;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *window = SDL_CreateWindow("Frame pacing test", 480, 272, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    const int result = window ? exercise(window) : 77;
    if (window) SDL_DestroyWindow(window);
    else std::fprintf(stderr, "OpenGL window unavailable: %s\n", SDL_GetError());
    SDL_Quit();
    return result;
}
