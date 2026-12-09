// Compiles and links every program of the PSP renderer in a real context: OpenGL 3.3 Core on Windows and Linux, OpenGL
// ES 3.0 on Android, where the stages are rewritten as gl_backend.cpp does. On Android this is a program the app can
// start like a game (cmake/game_program.cmake), so a device or the emulator checks its own driver without game data;
// it also writes what it found to the log (adb logcat -s mhf). Exits with 77 (CTest's SKIP_RETURN_CODE) when no such
// context can be made.

#include "gl_shader_programs.hpp"

#include "check.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <cstdio>
#include <string>

namespace {

constexpr int kSkipCode = 77;

void report(const std::string &line) {
    std::fprintf(stderr, "[gl_shaders_gl] %s\n", line.c_str());
#if defined(__ANDROID__)
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[gl_shaders_gl] %s", line.c_str());
#endif
}

struct GlShaderApi {
    PFNGLCREATESHADERPROC CreateShader{};
    PFNGLDELETESHADERPROC DeleteShader{};
    PFNGLSHADERSOURCEPROC ShaderSource{};
    PFNGLCOMPILESHADERPROC CompileShader{};
    PFNGLGETSHADERIVPROC GetShaderiv{};
    PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog{};
    PFNGLCREATEPROGRAMPROC CreateProgram{};
    PFNGLDELETEPROGRAMPROC DeleteProgram{};
    PFNGLATTACHSHADERPROC AttachShader{};
    PFNGLLINKPROGRAMPROC LinkProgram{};
    PFNGLGETPROGRAMIVPROC GetProgramiv{};
    PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog{};
    const GLubyte *(APIENTRY *GetString)(GLenum){}; // no PFN type for it in every SDL_opengl.h

    bool load() {
        auto get = [](const char *name) { return SDL_GL_GetProcAddress(name); };
        CreateShader = reinterpret_cast<PFNGLCREATESHADERPROC>(get("glCreateShader"));
        DeleteShader = reinterpret_cast<PFNGLDELETESHADERPROC>(get("glDeleteShader"));
        ShaderSource = reinterpret_cast<PFNGLSHADERSOURCEPROC>(get("glShaderSource"));
        CompileShader = reinterpret_cast<PFNGLCOMPILESHADERPROC>(get("glCompileShader"));
        GetShaderiv = reinterpret_cast<PFNGLGETSHADERIVPROC>(get("glGetShaderiv"));
        GetShaderInfoLog = reinterpret_cast<PFNGLGETSHADERINFOLOGPROC>(get("glGetShaderInfoLog"));
        CreateProgram = reinterpret_cast<PFNGLCREATEPROGRAMPROC>(get("glCreateProgram"));
        DeleteProgram = reinterpret_cast<PFNGLDELETEPROGRAMPROC>(get("glDeleteProgram"));
        AttachShader = reinterpret_cast<PFNGLATTACHSHADERPROC>(get("glAttachShader"));
        LinkProgram = reinterpret_cast<PFNGLLINKPROGRAMPROC>(get("glLinkProgram"));
        GetProgramiv = reinterpret_cast<PFNGLGETPROGRAMIVPROC>(get("glGetProgramiv"));
        GetProgramInfoLog = reinterpret_cast<PFNGLGETPROGRAMINFOLOGPROC>(get("glGetProgramInfoLog"));
        GetString = reinterpret_cast<decltype(GetString)>(get("glGetString"));
        return CreateShader && DeleteShader && ShaderSource && CompileShader && GetShaderiv && GetShaderInfoLog &&
               CreateProgram && DeleteProgram && AttachShader && LinkProgram && GetProgramiv && GetProgramInfoLog &&
               GetString;
    }
};

bool compile_and_link(const GlShaderApi &gl, const char *label, const std::string &vs_src, const std::string &fs_src) {
    auto compile = [&](GLenum stage, const char *stage_name, const std::string &written) -> GLuint {
#if defined(MHF_GLES)
        const std::string src = mhf::psp::gl_shaders::gles_shader(written);
#else
        const std::string &src = written;
#endif
        const GLuint shader = gl.CreateShader(stage);
        const char *ptr = src.c_str();
        gl.ShaderSource(shader, 1, &ptr, nullptr);
        gl.CompileShader(shader);
        GLint ok = 0;
        gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096]{};
            gl.GetShaderInfoLog(shader, sizeof log, nullptr, log);
            report(std::string(label) + " " + stage_name + " compile error:\n" + log);
            gl.DeleteShader(shader);
            return 0;
        }
        return shader;
    };

    const GLuint vs = compile(GL_VERTEX_SHADER, "vertex", vs_src);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, "fragment", fs_src);
    if (vs == 0 || fs == 0) {
        if (vs != 0) gl.DeleteShader(vs);
        if (fs != 0) gl.DeleteShader(fs);
        return false;
    }
    const GLuint prog = gl.CreateProgram();
    gl.AttachShader(prog, vs);
    gl.AttachShader(prog, fs);
    gl.LinkProgram(prog);
    GLint ok = 0;
    gl.GetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096]{};
        gl.GetProgramInfoLog(prog, sizeof log, nullptr, log);
        report(std::string(label) + " link error:\n" + log);
    }
    gl.DeleteProgram(prog);
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    return ok != 0;
}

} // namespace

int main(int, char **) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        report(std::string("no video (") + SDL_GetError() + "); skipping");
        return kSkipCode;
    }
#if defined(MHF_GLES)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_Window *window = SDL_CreateWindow("gl_shaders_gl", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (window == nullptr) {
        report(std::string("no OpenGL window (") + SDL_GetError() + "); skipping");
        SDL_Quit();
        return kSkipCode;
    }
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    if (ctx == nullptr) {
        report(std::string("no OpenGL context (") + SDL_GetError() + "); skipping");
        SDL_DestroyWindow(window);
        SDL_Quit();
        return kSkipCode;
    }
    SDL_GL_MakeCurrent(window, ctx);

    GlShaderApi gl;
    if (!gl.load()) {
        report("OpenGL shader entry points unavailable; skipping");
        SDL_GL_DestroyContext(ctx);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return kSkipCode;
    }
    report(std::string(reinterpret_cast<const char *>(gl.GetString(GL_RENDERER))) + ", " +
           reinterpret_cast<const char *>(gl.GetString(GL_VERSION)));

    int linked = 0;
    const auto programs = mhf::psp::test::renderer_programs();
    for (const auto &p : programs) {
        const bool ok = compile_and_link(gl, p.name, p.vertex, p.fragment);
        MHF_CHECK(ok);
        linked += ok ? 1 : 0;
    }
    report(std::to_string(linked) + " of " + std::to_string(programs.size()) + " programs linked");

    SDL_GL_DestroyContext(ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return mhf::test::finish("test_gl_shaders_gl");
}
