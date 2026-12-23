// The system's HTTPS stack for the RetroAchievements requests (achievements.hpp): WinHTTP on Windows, the system's curl
// on Linux (as the launcher downloads), java.net.HttpURLConnection on Android. Each request runs on a thread of its own;
// there are few of them (signing in, loading a set, an unlock, a ping every two minutes).

#include "achievements/achievements.hpp"

#include <cstdlib>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#elif defined(__ANDROID__)
#include <dlfcn.h>
#include <jni.h>
#include <mutex>
#else
#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace mhf::achievements {

namespace {

constexpr int kTimeoutMs = 30000;

#if defined(_WIN32)

std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

HttpResponse send(const std::string &user_agent, const HttpRequest &request) {
    HttpResponse out;
    const std::wstring url = widen(request.url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return out;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    HINTERNET session = WinHttpOpen(widen(user_agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { // Windows 7 and 8 have no automatic proxy
        session = WinHttpOpen(widen(user_agent).c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session) return out;
    WinHttpSetTimeouts(session, kTimeoutMs, kTimeoutMs / 2, kTimeoutMs, kTimeoutMs);
    HINTERNET connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
    const bool post = !request.post_data.empty();
    HINTERNET req = connection ? WinHttpOpenRequest(connection, post ? L"POST" : L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                    WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                    parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                               : nullptr;
    if (req) {
        std::wstring headers;
        if (post) headers = L"Content-Type: " + widen(request.content_type.empty() ? "application/x-www-form-urlencoded" : request.content_type);
        const BOOL sent = WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                             headers.empty() ? 0 : static_cast<DWORD>(-1),
                                             post ? const_cast<char *>(request.post_data.data()) : WINHTTP_NO_REQUEST_DATA,
                                             post ? static_cast<DWORD>(request.post_data.size()) : 0,
                                             post ? static_cast<DWORD>(request.post_data.size()) : 0, 0);
        if (sent && WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, size = sizeof status;
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                    &status, &size, WINHTTP_NO_HEADER_INDEX)) {
                std::string body;
                for (;;) {
                    DWORD available = 0;
                    if (!WinHttpQueryDataAvailable(req, &available) || available == 0) break;
                    const std::size_t at = body.size();
                    body.resize(at + available);
                    DWORD got = 0;
                    if (!WinHttpReadData(req, body.data() + at, available, &got)) {
                        body.resize(at);
                        status = 0;
                        break;
                    }
                    body.resize(at + got);
                    if (body.size() > (16u << 20)) { // nothing the server sends is this large
                        status = 0;
                        break;
                    }
                }
                out.status = static_cast<int>(status);
                out.body = std::move(body);
            }
        }
        WinHttpCloseHandle(req);
    }
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return out;
}

#elif defined(__ANDROID__)

// A JNI call threw: forget it (the request failed).
bool threw(JNIEnv *env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

std::mutex g_jni_mutex;
std::function<void *()> g_jni;

JNIEnv *jni_env() {
    {
        std::lock_guard lock(g_jni_mutex);
        if (g_jni) return static_cast<JNIEnv *>(g_jni());
    }
    // SDL3, in every game program: attaches the thread for as long as it lives.
    using GetEnv = void *(*)();
    static const auto sdl = reinterpret_cast<GetEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    return sdl ? static_cast<JNIEnv *>(sdl()) : nullptr;
}

HttpResponse send(const std::string &user_agent, const HttpRequest &request) {
    HttpResponse out;
    auto *env = jni_env();
    if (!env || env->PushLocalFrame(32) != 0) return out;
    [&] {
        jclass url_class = env->FindClass("java/net/URL");
        jclass http_class = env->FindClass("java/net/HttpURLConnection");
        jclass input_class = env->FindClass("java/io/InputStream");
        jclass output_class = env->FindClass("java/io/OutputStream");
        if (threw(env) || !url_class || !http_class || !input_class || !output_class) return;
        jobject url = env->NewObject(url_class, env->GetMethodID(url_class, "<init>", "(Ljava/lang/String;)V"),
                                     env->NewStringUTF(request.url.c_str()));
        if (threw(env) || !url) return;
        jobject conn = env->CallObjectMethod(url, env->GetMethodID(url_class, "openConnection", "()Ljava/net/URLConnection;"));
        if (threw(env) || !conn || !env->IsInstanceOf(conn, http_class)) return;
        env->CallVoidMethod(conn, env->GetMethodID(http_class, "setConnectTimeout", "(I)V"), kTimeoutMs / 2);
        env->CallVoidMethod(conn, env->GetMethodID(http_class, "setReadTimeout", "(I)V"), kTimeoutMs);
        jmethodID set_property = env->GetMethodID(http_class, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
        env->CallVoidMethod(conn, set_property, env->NewStringUTF("User-Agent"), env->NewStringUTF(user_agent.c_str()));
        if (threw(env)) return;
        if (!request.post_data.empty()) {
            const std::string type = request.content_type.empty() ? "application/x-www-form-urlencoded" : request.content_type;
            env->CallVoidMethod(conn, set_property, env->NewStringUTF("Content-Type"), env->NewStringUTF(type.c_str()));
            env->CallVoidMethod(conn, env->GetMethodID(http_class, "setRequestMethod", "(Ljava/lang/String;)V"), env->NewStringUTF("POST"));
            env->CallVoidMethod(conn, env->GetMethodID(http_class, "setDoOutput", "(Z)V"), JNI_TRUE);
            if (threw(env)) return;
            jobject os = env->CallObjectMethod(conn, env->GetMethodID(http_class, "getOutputStream", "()Ljava/io/OutputStream;"));
            if (threw(env) || !os) return;
            jbyteArray bytes = env->NewByteArray(static_cast<jsize>(request.post_data.size()));
            env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(request.post_data.size()),
                                    reinterpret_cast<const jbyte *>(request.post_data.data()));
            env->CallVoidMethod(os, env->GetMethodID(output_class, "write", "([B)V"), bytes);
            env->CallVoidMethod(os, env->GetMethodID(output_class, "close", "()V"));
            if (threw(env)) return;
        }
        const jint status = env->CallIntMethod(conn, env->GetMethodID(http_class, "getResponseCode", "()I"));
        if (threw(env)) return;
        jobject in = env->CallObjectMethod(conn, env->GetMethodID(http_class, status >= 400 ? "getErrorStream" : "getInputStream",
                                                                  "()Ljava/io/InputStream;"));
        if (threw(env)) in = nullptr;
        std::string body;
        if (in) {
            jbyteArray buffer = env->NewByteArray(16384);
            jmethodID read = env->GetMethodID(input_class, "read", "([B)I");
            for (;;) {
                const jint n = env->CallIntMethod(in, read, buffer);
                if (threw(env) || n < 0) break;
                const std::size_t at = body.size();
                body.resize(at + static_cast<std::size_t>(n));
                env->GetByteArrayRegion(buffer, 0, n, reinterpret_cast<jbyte *>(body.data() + at));
                if (body.size() > (16u << 20)) break;
            }
            env->CallVoidMethod(in, env->GetMethodID(input_class, "close", "()V"));
            threw(env);
        }
        env->CallVoidMethod(conn, env->GetMethodID(http_class, "disconnect", "()V"));
        threw(env);
        out.status = status;
        out.body = std::move(body);
    }();
    env->PopLocalFrame(nullptr);
    return out;
}

#else

// The system's curl, as the launcher downloads on Linux. The User-Agent is ours (-A); the post data, which holds the token,
// goes through a pipe, never on the command line.
HttpResponse send(const std::string &user_agent, const HttpRequest &request) {
    HttpResponse out;
    int in_pipe[2] = {-1, -1}, out_pipe[2] = {-1, -1};
    if (pipe(in_pipe) != 0) return out;
    if (pipe(out_pipe) != 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        return out;
    }
    const bool post = !request.post_data.empty();
    const std::string type = "Content-Type: " + (request.content_type.empty() ? std::string("application/x-www-form-urlencoded") : request.content_type);
    const std::string timeout = std::to_string(kTimeoutMs / 1000);
    std::vector<std::string> args{"curl", "-q", "-sS", "--max-time", timeout, "--connect-timeout", "15", "-A", user_agent,
                                  "-o", "-", "-w", "\n%{http_code}"};
    if (post) {
        args.insert(args.end(), {"-H", type, "--data-binary", "@-"});
    }
    args.push_back("--");
    args.push_back(request.url);
    std::vector<char *> argv;
    for (auto &a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in_pipe[0], 0);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], 1);
    posix_spawn_file_actions_addclose(&actions, in_pipe[1]);
    posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
    pid_t pid = -1;
    const int spawned = posix_spawnp(&pid, "curl", &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(in_pipe[0]);
    close(out_pipe[1]);
    if (spawned != 0) {
        close(in_pipe[1]);
        close(out_pipe[0]);
        return out;
    }
    // curl may end before it reads everything: a write to the closed pipe must fail, not end the program.
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &block, &old);
    if (post) {
        const char *p = request.post_data.data();
        std::size_t left = request.post_data.size();
        while (left > 0) {
            const ssize_t n = write(in_pipe[1], p, left);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            p += n;
            left -= static_cast<std::size_t>(n);
        }
    }
    close(in_pipe[1]);
    std::string body;
    char buffer[16384];
    for (;;) {
        const ssize_t n = read(out_pipe[0], buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        body.append(buffer, static_cast<std::size_t>(n));
    }
    close(out_pipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
#if defined(__APPLE__)
    // macOS has no sigtimedwait: take the pending SIGPIPE, if any, with sigwait (it does not block then).
    sigset_t pending;
    sigemptyset(&pending);
    if (sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE)) {
        int signal = 0;
        sigwait(&block, &signal);
    }
#else
    timespec zero{};
    while (sigtimedwait(&block, nullptr, &zero) > 0) {
    } // a SIGPIPE that came meanwhile
#endif
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return out;
    const std::size_t nl = body.rfind('\n');
    if (nl == std::string::npos) return out;
    out.status = std::atoi(body.c_str() + nl + 1);
    body.resize(nl);
    out.body = std::move(body);
    return out;
}

#endif

} // namespace

HttpTransport system_transport(std::string user_agent) {
    return [user_agent = std::move(user_agent)](const HttpRequest &request, HttpCallback callback) {
        std::thread([user_agent, request, callback = std::move(callback)] { callback(send(user_agent, request)); }).detach();
    };
}

#if defined(__ANDROID__)
void set_android_jni(std::function<void *()> env_of_this_thread) {
    std::lock_guard lock(g_jni_mutex);
    g_jni = std::move(env_of_this_thread);
}
#endif

} // namespace mhf::achievements
