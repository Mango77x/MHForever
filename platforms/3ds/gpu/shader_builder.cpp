#if defined(__ANDROID__)

#include "shader_builder.hpp"

#include "host/cores.hpp"

#include <utility>

namespace mhf::ctr {

std::unique_ptr<ShaderBuilder> ShaderBuilder::start(GLuint vertex_shader) {
    std::unique_ptr<ShaderBuilder> out{new ShaderBuilder};
    out->vertex_ = vertex_shader;
    out->display_ = eglGetCurrentDisplay();
    const EGLContext drawing = eglGetCurrentContext();
    if (out->display_ == EGL_NO_DISPLAY || drawing == EGL_NO_CONTEXT) return nullptr;
    EGLint config_id = 0;
    EGLint version = 3;
    eglQueryContext(out->display_, drawing, EGL_CONFIG_ID, &config_id);
    eglQueryContext(out->display_, drawing, EGL_CONTEXT_CLIENT_VERSION, &version);
    const EGLint wanted[] = {EGL_CONFIG_ID, config_id, EGL_NONE};
    EGLConfig config{};
    EGLint count = 0;
    if (eglChooseConfig(out->display_, wanted, &config, 1, &count) != EGL_TRUE || count < 1) return nullptr;
    const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, version, EGL_NONE};
    out->context_ = eglCreateContext(out->display_, config, drawing, attributes);
    if (out->context_ == EGL_NO_CONTEXT) return nullptr;
    const EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    out->surface_ = eglCreatePbufferSurface(out->display_, config, size); // none is fine too, where the driver allows it

    // The thread says whether the context works there before anything counts on it.
    std::mutex mutex;
    std::condition_variable told;
    int works = -1;
    ShaderBuilder* self = out.get();
    out->thread_ = std::thread([self, &mutex, &told, &works] {
        const bool good = eglMakeCurrent(self->display_, self->surface_, self->surface_, self->context_) == EGL_TRUE;
        {
            const std::lock_guard lock(mutex);
            works = good ? 1 : 0;
            told.notify_one();
        }
        if (good) self->run();
    });
    std::unique_lock lock(mutex);
    told.wait(lock, [&] { return works >= 0; });
    if (works == 0) return nullptr;
    return out;
}

ShaderBuilder::~ShaderBuilder() {
    if (thread_.joinable()) {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
    if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
}

void ShaderBuilder::add(int id, std::string fragment) {
    {
        const std::lock_guard lock(mutex_);
        waiting_.emplace_back(id, std::move(fragment));
    }
    wake_.notify_one();
}

std::vector<ShaderBuilder::Built> ShaderBuilder::take() {
    const std::lock_guard lock(mutex_);
    ready_.store(false, std::memory_order_relaxed);
    return std::exchange(built_, {});
}

void ShaderBuilder::run() {
    host::use_cores(host::Cores::Any); // not in the way of the threads that draw
    for (;;) {
        std::pair<int, std::string> next;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !waiting_.empty(); });
            if (stop_) break;
            next = std::move(waiting_.front());
            waiting_.pop_front();
        }
        Built done = build(next.first, next.second);
        const std::lock_guard lock(mutex_);
        built_.push_back(std::move(done));
        ready_.store(true, std::memory_order_release);
    }
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglReleaseThread();
}

ShaderBuilder::Built ShaderBuilder::build(int id, const std::string& fragment) const {
    Built out{id, 0, {}};
    const char* text = fragment.c_str();
    const GLuint shader = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex_);
    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader); // goes with the program
    GLint good = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &good); // waits for it, here where nobody draws
    if (good == GL_TRUE) {
        glFinish(); // the other context sees it whole
        out.program = program;
    } else {
        out.log.resize(4096);
        GLsizei length = 0;
        glGetProgramInfoLog(program, static_cast<GLsizei>(out.log.size()), &length, out.log.data());
        out.log.resize(static_cast<std::size_t>(length));
        glDeleteProgram(program);
    }
    return out;
}

} // namespace mhf::ctr

#endif
