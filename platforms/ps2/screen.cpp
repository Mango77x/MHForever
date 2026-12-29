#include "screen.hpp"

#include <SDL3/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL_opengl.h>
#if defined(__ANDROID__)
#include <EGL/egl.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace mhf::ps2 {
namespace {

#define MHF_GL_FUNCTIONS(X)                                                                                                   \
    X(ActiveTexture) X(AttachShader) X(BindFramebuffer) X(BindSampler) X(BindTexture) X(BindVertexArray) X(BlendColor)        \
    X(BlendFunc) X(Clear) X(ClearColor) X(CompileShader) X(CreateProgram) X(CreateShader) X(DeleteFramebuffers)               \
    X(DeleteTextures) X(Disable) X(DrawArrays) X(Enable) X(FramebufferTexture2D) X(GenFramebuffers) X(GenTextures)            \
    X(GenVertexArrays) X(GetProgramiv) X(GetUniformLocation) X(LinkProgram) X(PixelStorei) X(ReadPixels) X(ShaderSource)      \
    X(TexImage2D) X(TexParameteri) X(Uniform4f) X(UseProgram) X(Viewport)

struct Gl {
#define X(name) decltype(&::gl##name) name{};
    MHF_GL_FUNCTIONS(X)
#undef X
};

// A rectangle (left, bottom, right, top, from -1 to 1) with the texture's first row at its top.
constexpr const char* kVertex = R"(
uniform vec4 rect;
out vec2 at;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    at = vec2(corner.x, 1.0 - corner.y);
    gl_Position = vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0);
}
)";
constexpr const char* kFragment = R"(
in vec2 at;
uniform sampler2D image;
out vec4 color;
void main() { color = texture(image, at); }
)";
#if defined(MHF_GLES)
constexpr const char* kShaderStart = "#version 300 es\nprecision highp float;";
constexpr const char* kNoOpenGl = "OpenGL ES 3.0 is not available";
#else
constexpr const char* kShaderStart = "#version 330 core";
constexpr const char* kNoOpenGl = "OpenGL 3.3 is not available";
#endif

} // namespace

struct Screen::Impl {
    Gl gl;
    SDL_Window* window{};
    SDL_GLContext context{};
#if defined(__ANDROID__) // where an app has one window: the console's context has a surface of one pixel, never shown
    EGLDisplay display{EGL_NO_DISPLAY};
    EGLContext console_context{EGL_NO_CONTEXT};
    EGLSurface console_surface{EGL_NO_SURFACE};
#else
    SDL_Window* console_window{}; // never shown: the console's context needs a window of its own
    SDL_GLContext console_context{};
#endif
    GLuint program{}, vertices{}, overlay{};
    GLint rect{};
    float place[4]{};
    float dim{};
    bool overlay_shown{};

    // PS2X_GS_STATS (developers): how long a picture handed to the driver waits there, by the card's clock.
    struct Wait {
        PFNGLQUERYCOUNTERPROC counter{};
        PFNGLGETQUERYOBJECTUI64VPROC result{};
        PFNGLGETINTEGER64VPROC clock{};
        GLuint queries[16]{};
        GLint64 handed[16]{};
        unsigned made{}, read{}, count{};
        double sum{}, most{};
    } wait;

    void note_wait(bool swapped) {
        Wait& w = wait;
        if (w.counter == nullptr) return;
        const unsigned slot = w.made % 16;
        if (!swapped) {
            w.clock(GL_TIMESTAMP, &w.handed[slot]);
            return;
        }
        w.counter(w.queries[slot], GL_TIMESTAMP);
        ++w.made;
        if (w.made - w.read < 8) return; // long done
        GLuint64 when = 0;
        w.result(w.queries[w.read % 16], GL_QUERY_RESULT, &when);
        const double ms = static_cast<double>(static_cast<GLint64>(when) - w.handed[w.read % 16]) * 1e-6;
        ++w.read;
        w.sum += ms;
        w.most = std::max(w.most, ms);
        if (++w.count < 240) return;
        std::fprintf(stderr, "[blend] the driver shows a picture %.1f ms after it gets it (at most %.1f)\n", w.sum / w.count, w.most);
        w.sum = w.most = 0;
        w.count = 0;
    }

    // With the window's context current, whose textures and buffers it shares. False when it cannot be made.
    bool make_console_context() {
#if defined(__ANDROID__)
        display = eglGetCurrentDisplay();
        const EGLint wanted[] = {EGL_RENDERABLE_TYPE, 0x40 /* OpenGL ES 3 */, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                                 EGL_BLUE_SIZE, 8, EGL_NONE};
        const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        EGLConfig config{};
        EGLint found = 0;
        if (eglChooseConfig(display, wanted, &config, 1, &found) == EGL_FALSE || found == 0) return false;
        console_context = eglCreateContext(display, config, eglGetCurrentContext(), version);
        if (console_context == EGL_NO_CONTEXT) return false;
        console_surface = eglCreatePbufferSurface(display, config, size);
        return console_surface != EGL_NO_SURFACE;
#else
        SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
        console_window = SDL_CreateWindow("MHForever", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (console_window != nullptr) console_context = SDL_GL_CreateContext(console_window);
        SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
        SDL_GL_MakeCurrent(window, context);
        return console_context != nullptr;
#endif
    }

    // On the console's thread.
    void use_console_context() {
#if defined(__ANDROID__)
        eglMakeCurrent(display, console_surface, console_surface, console_context);
#else
        SDL_GL_MakeCurrent(console_window, console_context);
#endif
    }

    void drop_console_context() {
#if defined(__ANDROID__)
        if (console_context != EGL_NO_CONTEXT) eglDestroyContext(display, console_context);
        if (console_surface != EGL_NO_SURFACE) eglDestroySurface(display, console_surface);
#else
        if (console_context != nullptr) SDL_GL_DestroyContext(console_context);
        if (console_window != nullptr) SDL_DestroyWindow(console_window);
#endif
    }

    void texture_filter(GLint filter) {
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    // Into the framebuffer bound now.
    void draw(const GSGpuRenderer::Picture& picture, float stretch, int width, int height) {
        gl.Disable(GL_SCISSOR_TEST);
        gl.Disable(GL_DEPTH_TEST);
        gl.Disable(GL_BLEND);
        gl.Viewport(0, 0, width, height);
        gl.ClearColor(0, 0, 0, 1);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        gl.UseProgram(program);
        gl.BindVertexArray(vertices);
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindSampler(0, 0);
        if (picture.texture != 0) {
            const float window = static_cast<float>(width) / static_cast<float>(height);
            const float shape = 4.0f / 3.0f * stretch;
            const float x = std::min(1.0f, shape / window), y = std::min(1.0f, window / shape);
            gl.BindTexture(GL_TEXTURE_2D, picture.texture);
            texture_filter(GL_LINEAR);
            gl.Uniform4f(rect, -x, -y, x, y);
            gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        if (!overlay_shown) return;
        gl.Enable(GL_BLEND);
        gl.BindTexture(GL_TEXTURE_2D, overlay);
        if (dim > 0) { // what is there, scaled by a constant
            gl.BlendColor(0, 0, 0, 1 - dim);
            gl.BlendFunc(GL_ZERO, GL_CONSTANT_ALPHA);
            gl.Uniform4f(rect, -1, -1, 1, 1);
            gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl.Uniform4f(rect, place[0] * 2 - 1, 1 - place[3] * 2, place[2] * 2 - 1, 1 - place[1] * 2);
        gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        gl.Disable(GL_BLEND);
    }
};

Screen::Screen(void* window) : impl_(std::make_unique<Impl>()) {
    Impl& d = *impl_;
    d.window = static_cast<SDL_Window*>(window);
    d.context = SDL_GL_CreateContext(d.window);
    if (d.context == nullptr) throw std::runtime_error(std::string(kNoOpenGl) + ": " + SDL_GetError());
    SDL_GL_MakeCurrent(d.window, d.context);
    if (!d.make_console_context()) throw std::runtime_error(std::string("No second OpenGL context: ") + SDL_GetError());
    SDL_GL_SetSwapInterval(1);

    bool all = true;
#define X(name)                                                                                                                \
    d.gl.name = reinterpret_cast<decltype(d.gl.name)>(SDL_GL_GetProcAddress("gl" #name));                                      \
    all = all && d.gl.name != nullptr;
    MHF_GL_FUNCTIONS(X)
#undef X
    if (!all) throw std::runtime_error(kNoOpenGl);
    using GetString = const unsigned char*(APIENTRY*)(GLenum);
    if (const auto get_string = reinterpret_cast<GetString>(SDL_GL_GetProcAddress("glGetString")); get_string != nullptr)
        std::fprintf(stderr, "[gl] %s\n", reinterpret_cast<const char*>(get_string(GL_RENDERER))); // for a report, and the launcher

    const auto shader = [&](GLenum kind, const char* text) {
        const GLuint id = d.gl.CreateShader(kind);
        const char* parts[] = {kShaderStart, text};
        d.gl.ShaderSource(id, 2, parts, nullptr);
        d.gl.CompileShader(id);
        return id;
    };
    d.program = d.gl.CreateProgram();
    d.gl.AttachShader(d.program, shader(GL_VERTEX_SHADER, kVertex));
    d.gl.AttachShader(d.program, shader(GL_FRAGMENT_SHADER, kFragment));
    d.gl.LinkProgram(d.program);
    GLint linked = 0;
    d.gl.GetProgramiv(d.program, GL_LINK_STATUS, &linked);
    if (linked == 0) throw std::runtime_error("OpenGL did not take the window's shaders");
    d.rect = d.gl.GetUniformLocation(d.program, "rect");
    d.gl.GenVertexArrays(1, &d.vertices); // empty, but core OpenGL draws nothing without one
#if !defined(MHF_GLES)
    if (std::getenv("PS2X_GS_STATS") != nullptr) {
        const auto make = reinterpret_cast<PFNGLGENQUERIESPROC>(SDL_GL_GetProcAddress("glGenQueries"));
        d.wait.counter = reinterpret_cast<PFNGLQUERYCOUNTERPROC>(SDL_GL_GetProcAddress("glQueryCounter"));
        d.wait.result = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VPROC>(SDL_GL_GetProcAddress("glGetQueryObjectui64v"));
        d.wait.clock = reinterpret_cast<PFNGLGETINTEGER64VPROC>(SDL_GL_GetProcAddress("glGetInteger64v"));
        if (make == nullptr || d.wait.result == nullptr || d.wait.clock == nullptr) d.wait.counter = nullptr;
        if (d.wait.counter != nullptr) make(16, d.wait.queries);
    }
#endif
}

Screen::~Screen() {
    Impl& d = *impl_;
    d.drop_console_context();
    if (d.context != nullptr) SDL_GL_DestroyContext(d.context);
}

std::unique_ptr<GSGpuRenderer> Screen::make_renderer(int scale) {
    Impl* d = impl_.get();
    return MakeGSGlRenderer(
        scale, [](const char* name) { return reinterpret_cast<void*>(SDL_GL_GetProcAddress(name)); },
        [d] { d->use_console_context(); });
}

float Screen::refresh_rate() const {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(impl_->window));
    return mode != nullptr ? mode->refresh_rate : 0.0f;
}

void Screen::set_overlay(const std::vector<std::uint32_t>& pixels, int width, int height, const float place[4], float dim) {
    Impl& d = *impl_;
    d.overlay_shown = !pixels.empty() && width > 0 && height > 0;
    if (!d.overlay_shown) return;
    std::copy_n(place, 4, d.place);
    d.dim = dim;
    if (d.overlay == 0) d.gl.GenTextures(1, &d.overlay);
    d.gl.ActiveTexture(GL_TEXTURE0);
    d.gl.BindTexture(GL_TEXTURE_2D, d.overlay);
    d.gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    d.gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    d.texture_filter(GL_LINEAR);
}

void Screen::present(const GSGpuRenderer::Picture& picture, float stretch, int window_width, int window_height) {
    if (window_width <= 0 || window_height <= 0) return;
    impl_->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    impl_->draw(picture, stretch, window_width, window_height);
    impl_->note_wait(false);
    SDL_GL_SwapWindow(impl_->window);
    impl_->note_wait(true);
}

bool Screen::dump(const std::string& path, const GSGpuRenderer::Picture& picture, float stretch, int width, int height) {
    Impl& d = *impl_;
    GLuint texture = 0, framebuffer = 0;
    d.gl.GenTextures(1, &texture);
    d.gl.BindTexture(GL_TEXTURE_2D, texture);
    d.gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    d.gl.GenFramebuffers(1, &framebuffer);
    d.gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    d.gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    d.draw(picture, stretch, width, height);
    std::vector<unsigned char> rows(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    d.gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
    d.gl.ReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
    for (std::size_t i = 0; i < rows.size() / 4; ++i) std::copy_n(rows.data() + i * 4, 3, rows.data() + i * 3); // the file has no alpha
    d.gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    d.gl.DeleteFramebuffers(1, &framebuffer);
    d.gl.DeleteTextures(1, &texture);
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << ' ' << height << "\n255\n";
    for (int y = height; y-- > 0;) { // OpenGL's first row is the bottom one
        out.write(reinterpret_cast<const char*>(rows.data()) + static_cast<std::ptrdiff_t>(y) * width * 3, static_cast<std::streamsize>(width) * 3);
    }
    return static_cast<bool>(out);
}

} // namespace mhf::ps2
