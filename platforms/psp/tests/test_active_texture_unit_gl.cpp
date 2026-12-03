// Exercise the selector against driver state using generated textures and a hidden window.
#include "active_texture_unit.hpp"
#include "check.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <array>
#include <cstdio>

namespace {

int exercise() {
    const auto active = reinterpret_cast<PFNGLACTIVETEXTUREPROC>(SDL_GL_GetProcAddress("glActiveTexture"));
    const auto gen = reinterpret_cast<void (APIENTRY *)(GLsizei, GLuint *)>(SDL_GL_GetProcAddress("glGenTextures"));
    const auto bind = reinterpret_cast<void (APIENTRY *)(GLenum, GLuint)>(SDL_GL_GetProcAddress("glBindTexture"));
    const auto get = reinterpret_cast<void (APIENTRY *)(GLenum, GLint *)>(SDL_GL_GetProcAddress("glGetIntegerv"));
    if (!(active && gen && bind && get)) {
        std::fprintf(stderr, "OpenGL texture entry points unavailable; skipping\n");
        return 77;
    }

    std::array<GLuint, 5> textures{};
    gen(static_cast<GLsizei>(textures.size()), textures.data());
    mhf::psp::ActiveTextureUnit selector;
    unsigned dispatches = 0;
    const auto select = [&](GLenum unit) {
        selector.select(unit, [&](GLenum requested) {
            ++dispatches;
            active(requested);
        });
    };

    // Start elsewhere so the first request must reach the driver even for unit zero.
    active(GL_TEXTURE3);
    for (unsigned i = 0; i < textures.size(); ++i) {
        select(GL_TEXTURE0 + i);
        select(GL_TEXTURE0 + i);
        bind(GL_TEXTURE_2D, textures[i]);
    }
    for (int i = 4; i >= 0; --i) {
        select(GL_TEXTURE0 + i);
        GLint unit = 0, binding = 0;
        get(GL_ACTIVE_TEXTURE, &unit);
        get(GL_TEXTURE_BINDING_2D, &binding);
        MHF_CHECK(unit == GL_TEXTURE0 + i);
        MHF_CHECK(binding != 0 && static_cast<GLuint>(binding) == textures[i]);
    }
    MHF_CHECK(dispatches == 9);
    return mhf::test::finish("OpenGL texture units");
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
    auto *window = SDL_CreateWindow("Texture units", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    int result = 77;
    if (context) {
        result = exercise();
        SDL_GL_DestroyContext(context);
    } else {
        std::fprintf(stderr, "OpenGL context unavailable: %s\n", SDL_GetError());
    }
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
