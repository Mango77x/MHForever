// Shader programs compiled and linked on a thread of their own, over a second context that shares its objects with the one
// that draws: for the Android drivers that compile only while somebody waits (no GL_KHR_parallel_shader_compile). There a
// variant took the drawing thread up to a tenth of a second, a dozen of them at the start of a quest.

#pragma once

#if defined(__ANDROID__)

#include <EGL/egl.h>
#include <GLES3/gl32.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mhf::ctr {

class ShaderBuilder {
public:
    struct Built {
        int id{};
        GLuint program{}; // 0 when it could not be made, and `log` says why
        std::string log;
    };

    // On the thread of the context to share with. Null when the driver gives no second context.
    static std::unique_ptr<ShaderBuilder> start(GLuint vertex_shader);
    ~ShaderBuilder();

    void add(int id, std::string fragment);
    // Whether something is built that take() has not given yet: cheap enough to ask at every draw.
    [[nodiscard]] bool ready() const { return ready_.load(std::memory_order_acquire); }
    std::vector<Built> take();

private:
    ShaderBuilder() = default;
    void run();
    Built build(int id, const std::string& fragment) const;

    EGLDisplay display_{EGL_NO_DISPLAY};
    EGLSurface surface_{EGL_NO_SURFACE};
    EGLContext context_{EGL_NO_CONTEXT};
    GLuint vertex_{};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::pair<int, std::string>> waiting_;
    std::vector<Built> built_;
    std::atomic<bool> ready_{false};
    bool stop_{false};
    std::thread thread_;
};

} // namespace mhf::ctr

#endif
