// The launcher on Android: the app's WebView (platforms/android, MainActivity and LauncherBridge) shows the same UI as
// the desktop's window and hands the page's calls to the same functions (app.cpp) through JNI. The page's calls and
// the work dispatched to "the window" run on one thread of their own, as they run on the window's thread on the desktop.

#include "achievements/achievements.hpp"
#include "app.hpp"
#include "launcher.hpp"
#include "platform.hpp"

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>
#include <jni.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

namespace app = mhf::launcher::app;
namespace platform = mhf::launcher::platform;
namespace fs = std::filesystem;

JavaVM *g_vm = nullptr;
// The LauncherBridge, a global reference. A new MainActivity brings a new one; the one before is never deleted, as a
// thread may still be using it (it then talks to a closed page, which does nothing).
std::atomic<jobject> g_bridge{nullptr};
jmethodID g_eval, g_pick_file, g_pick_folder, g_save_file, g_finish_save, g_copy_text, g_start_library, g_finish,
    g_export_folder, g_pick_tree, g_list_tree, g_copy_document, g_share_log;

AAssetManager *g_assets = nullptr; // the app's

// The JNI environment of the calling thread, attached for as long as the thread lives.
JNIEnv *env() {
    struct Attached {
        JNIEnv *env = nullptr;
        bool attached = false;
        ~Attached() {
            if (attached) g_vm->DetachCurrentThread();
        }
    };
    thread_local Attached a;
    if (a.env == nullptr && g_vm->GetEnv(reinterpret_cast<void **>(&a.env), JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&a.env, nullptr) == JNI_OK) a.attached = true;
    }
    return a.env;
}

jstring jstr(JNIEnv *e, const std::string &s) { return e->NewStringUTF(s.c_str()); }

// A Java string as UTF-8 (JNI's GetStringUTFChars gives modified UTF-8, wrong for characters beyond the BMP).
std::string utf8(JNIEnv *e, jstring s) {
    if (s == nullptr) return {};
    const jsize length = e->GetStringLength(s);
    std::u16string u16(static_cast<std::size_t>(length), u'\0');
    e->GetStringRegion(s, 0, length, reinterpret_cast<jchar *>(u16.data()));
    std::string out;
    for (std::size_t i = 0; i < u16.size(); ++i) {
        std::uint32_t c = u16[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < u16.size() && u16[i + 1] >= 0xDC00 && u16[i + 1] <= 0xDFFF) {
            c = 0x10000 + ((c - 0xD800) << 10) + (u16[++i] - 0xDC00);
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

jobjectArray jstrings(JNIEnv *e, const std::vector<std::string> &items) {
    jobjectArray array = e->NewObjectArray(static_cast<jsize>(items.size()), e->FindClass("java/lang/String"), nullptr);
    for (std::size_t i = 0; i < items.size(); ++i) {
        jstring s = jstr(e, items[i]);
        e->SetObjectArrayElement(array, static_cast<jsize>(i), s);
        e->DeleteLocalRef(s);
    }
    return array;
}

// Whether the call into Java just made threw; what it threw is logged.
bool failed(JNIEnv *e) {
    if (!e->ExceptionCheck()) return false;
    e->ExceptionDescribe();
    e->ExceptionClear();
    return true;
}

// A path the Java side returned (null: nothing chosen).
std::optional<fs::path> path_result(JNIEnv *e, jobject result) {
    if (e->ExceptionCheck()) {
        e->ExceptionDescribe();
        e->ExceptionClear();
    }
    if (result == nullptr) return std::nullopt;
    const std::string path = utf8(e, static_cast<jstring>(result));
    e->DeleteLocalRef(result);
    if (path.empty()) return std::nullopt;
    return platform::from_utf8(path);
}

class WorkQueue {
public:
    void start() {
        thread_ = std::thread([this] {
            while (true) {
                std::function<void()> work;
                {
                    std::unique_lock lock(mutex_);
                    ready_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                    if (queue_.empty()) return;
                    work = std::move(queue_.front());
                    queue_.pop_front();
                }
                work();
            }
        });
    }
    void post(std::function<void()> work) {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            queue_.push_back(std::move(work));
        }
        ready_.notify_one();
    }
    void stop() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            queue_.clear();
        }
        ready_.notify_one();
        if (thread_.joinable()) thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::function<void()>> queue_;
    bool stopping_ = false;
    std::thread thread_;
};

WorkQueue g_queue;
bool g_started = false;

void eval_in_page(const std::string &js) {
    JNIEnv *e = env();
    jstring s = jstr(e, js);
    e->CallVoidMethod(g_bridge, g_eval, s);
    e->DeleteLocalRef(s);
}

app::Host android_host() {
    app::Host host;
    host.dispatch = [](std::function<void()> work) { g_queue.post(std::move(work)); };
    host.eval = [](std::string js) { eval_in_page(js); };
    // The page's call `id` is settled by window.__mhfAnswer (LauncherBridge's script); the reply is JSON, which is a
    // JavaScript expression as it is.
    host.answer = [](std::string id, std::string json) {
        eval_in_page("window.__mhfAnswer(" + mhf::launcher::Json(id).dump() + "," + json + ")");
    };
    host.terminate = [] { env()->CallVoidMethod(g_bridge, g_finish); };
    host.window = [] { return static_cast<void *>(nullptr); };
    return host;
}

void install_hooks() {
    auto &hooks = platform::android_hooks();
    hooks.open_file = [](const std::string &title, const std::vector<std::string> &patterns) {
        JNIEnv *e = env();
        jstring t = jstr(e, title);
        jobjectArray p = jstrings(e, patterns);
        auto result = path_result(e, e->CallObjectMethod(g_bridge, g_pick_file, t, p));
        e->DeleteLocalRef(t);
        e->DeleteLocalRef(p);
        return result;
    };
    hooks.open_folder = [](const std::string &title) {
        JNIEnv *e = env();
        jstring t = jstr(e, title);
        auto result = path_result(e, e->CallObjectMethod(g_bridge, g_pick_folder, t));
        e->DeleteLocalRef(t);
        return result;
    };
    hooks.pick_tree = [](const std::string &title) -> std::optional<std::string> {
        JNIEnv *e = env();
        jstring t = jstr(e, title);
        auto *result = static_cast<jstring>(e->CallObjectMethod(g_bridge, g_pick_tree, t));
        e->DeleteLocalRef(t);
        if (failed(e) || result == nullptr) return std::nullopt;
        std::string tree = utf8(e, result);
        e->DeleteLocalRef(result);
        return tree;
    };
    hooks.list_tree = [](const std::string &tree) -> std::optional<std::vector<platform::AndroidHooks::Document>> {
        JNIEnv *e = env();
        jstring t = jstr(e, tree);
        auto *result = static_cast<jobjectArray>(e->CallObjectMethod(g_bridge, g_list_tree, t)); // id, path, size, id...
        e->DeleteLocalRef(t);
        if (failed(e) || result == nullptr) return std::nullopt;
        std::vector<platform::AndroidHooks::Document> documents(static_cast<std::size_t>(e->GetArrayLength(result)) / 3u);
        const auto text = [&](std::size_t i) {
            auto *s = static_cast<jstring>(e->GetObjectArrayElement(result, static_cast<jsize>(i)));
            std::string out = utf8(e, s);
            e->DeleteLocalRef(s);
            return out;
        };
        for (std::size_t i = 0; i < documents.size(); ++i) {
            documents[i].id = text(i * 3u);
            documents[i].path = text(i * 3u + 1u);
            documents[i].size = std::strtoull(text(i * 3u + 2u).c_str(), nullptr, 10);
        }
        e->DeleteLocalRef(result);
        return documents;
    };
    hooks.copy_document = [](const std::string &tree, const std::string &id, const fs::path &to) -> std::string {
        JNIEnv *e = env();
        jstring t = jstr(e, tree);
        jstring i = jstr(e, id);
        jstring p = jstr(e, platform::to_utf8(to));
        auto *result = static_cast<jstring>(e->CallObjectMethod(g_bridge, g_copy_document, t, i, p));
        e->DeleteLocalRef(t);
        e->DeleteLocalRef(i);
        e->DeleteLocalRef(p);
        if (failed(e) || result == nullptr) return "the app could not read it";
        std::string error = utf8(e, result);
        e->DeleteLocalRef(result);
        return error;
    };
    hooks.asset_size = [](const std::string &name) -> std::optional<std::uint64_t> {
        AAsset *asset = g_assets != nullptr ? AAssetManager_open(g_assets, name.c_str(), AASSET_MODE_STREAMING) : nullptr;
        if (asset == nullptr) return std::nullopt;
        const auto size = static_cast<std::uint64_t>(AAsset_getLength64(asset));
        AAsset_close(asset);
        return size;
    };
    hooks.copy_asset = [](const std::string &name, const fs::path &to, const std::function<void(double)> &progress) -> std::string {
        AAsset *asset = g_assets != nullptr ? AAssetManager_open(g_assets, name.c_str(), AASSET_MODE_STREAMING) : nullptr;
        if (asset == nullptr) return "the app does not have it";
        const auto size = static_cast<std::uint64_t>(AAsset_getLength64(asset));
        std::ofstream out(to, std::ios::binary | std::ios::trunc);
        std::vector<char> buffer(std::size_t{1} << 20);
        std::uint64_t done = 0;
        int n = 0;
        while (out && (n = AAsset_read(asset, buffer.data(), buffer.size())) > 0) {
            out.write(buffer.data(), n);
            done += static_cast<std::uint64_t>(n);
            if (progress) progress(static_cast<double>(done) / static_cast<double>(std::max<std::uint64_t>(size, 1)));
        }
        AAsset_close(asset);
        out.close();
        if (n < 0) return "the app's own file is damaged";
        if (!out) return "it could not be written";
        return done == size ? "" : "the app's own file is damaged";
    };
    hooks.save_file = [](const std::string &title, const std::string &name) {
        JNIEnv *e = env();
        jstring t = jstr(e, title);
        jstring n = jstr(e, name);
        auto result = path_result(e, e->CallObjectMethod(g_bridge, g_save_file, t, n));
        e->DeleteLocalRef(t);
        e->DeleteLocalRef(n);
        return result;
    };
    hooks.finish_save = [](const fs::path &written) {
        JNIEnv *e = env();
        jstring p = jstr(e, platform::to_utf8(written));
        const bool ok = e->CallBooleanMethod(g_bridge, g_finish_save, p);
        e->DeleteLocalRef(p);
        return ok;
    };
    hooks.export_folder = [](const fs::path &folder, const std::string &name) -> std::optional<std::string> {
        JNIEnv *e = env();
        jstring f = jstr(e, platform::to_utf8(folder));
        jstring n = jstr(e, name);
        auto *result = static_cast<jstring>(e->CallObjectMethod(g_bridge, g_export_folder, f, n));
        e->DeleteLocalRef(f);
        e->DeleteLocalRef(n);
        if (e->ExceptionCheck()) {
            e->ExceptionDescribe();
            e->ExceptionClear();
            return "The saves could not be copied.";
        }
        if (result == nullptr) return std::nullopt;
        std::string error = utf8(e, result);
        e->DeleteLocalRef(result);
        return error;
    };
    hooks.share_log = [](const fs::path &log, const std::string &version) -> std::string {
        JNIEnv *e = env();
        jstring l = jstr(e, platform::to_utf8(log));
        jstring v = jstr(e, version);
        auto *result = static_cast<jstring>(e->CallObjectMethod(g_bridge, g_share_log, l, v));
        e->DeleteLocalRef(l);
        e->DeleteLocalRef(v);
        if (e->ExceptionCheck() || result == nullptr) {
            e->ExceptionDescribe();
            e->ExceptionClear();
            return "The log could not be shared.";
        }
        std::string error = utf8(e, result);
        e->DeleteLocalRef(result);
        return error;
    };
    hooks.copy_text = [](const std::string &text) {
        JNIEnv *e = env();
        jstring t = jstr(e, text);
        const bool ok = e->CallBooleanMethod(g_bridge, g_copy_text, t);
        e->DeleteLocalRef(t);
        return ok;
    };
    hooks.start_library = [](const fs::path &library, const std::vector<std::string> &args,
                             const std::vector<std::pair<std::string, std::string>> &environment, const fs::path &cwd,
                             const fs::path &log, const fs::path &status, bool windowless, std::string &error) {
        JNIEnv *e = env();
        jstring l = jstr(e, platform::to_utf8(library));
        jobjectArray a = jstrings(e, args);
        std::vector<std::string> pairs;
        for (const auto &[name, value] : environment) pairs.push_back(name + "=" + value);
        jobjectArray v = jstrings(e, pairs);
        jstring c = jstr(e, platform::to_utf8(cwd));
        jstring g = jstr(e, platform::to_utf8(log));
        jstring s = jstr(e, platform::to_utf8(status));
        auto *failure = static_cast<jstring>(e->CallObjectMethod(g_bridge, g_start_library, l, a, v, c, g, s, windowless));
        if (e->ExceptionCheck()) {
            e->ExceptionDescribe();
            e->ExceptionClear();
            error = "The game could not be started.";
        } else if (failure != nullptr) {
            error = utf8(e, failure);
            e->DeleteLocalRef(failure);
        }
        for (jobject o : {static_cast<jobject>(l), static_cast<jobject>(a), static_cast<jobject>(v), static_cast<jobject>(c),
                          static_cast<jobject>(g), static_cast<jobject>(s)}) {
            e->DeleteLocalRef(o);
        }
        return error.empty();
    };
}

std::unordered_map<std::string, app::Handler> &handlers() {
    static std::unordered_map<std::string, app::Handler> table = [] {
        std::unordered_map<std::string, app::Handler> t;
        for (const auto &b : app::bindings()) t.emplace(b.name, b.handler);
        return t;
    }();
    return table;
}

} // namespace

extern "C" {

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *) {
    g_vm = vm;
    // RetroAchievements' requests (the sign-in) run on threads of their own: env() attaches them.
    mhf::achievements::set_android_jni([] { return static_cast<void *>(env()); });
    return JNI_VERSION_1_6;
}

// NativeLauncher.start(bridge, base, libraries, data, saves): `base` holds the app's files (app/fonts...), `libraries`
// the game programs, `data` and `saves` the player's.
JNIEXPORT jboolean JNICALL Java_io_github_mango77x_mhforever_NativeLauncher_start(JNIEnv *e, jclass, jobject bridge, jstring base,
                                                                                  jstring libraries, jstring data, jstring saves) {
    g_bridge = e->NewGlobalRef(bridge);
    if (g_started) return JNI_TRUE;
    jclass c = e->GetObjectClass(bridge);
    g_eval = e->GetMethodID(c, "eval", "(Ljava/lang/String;)V");
    g_pick_file = e->GetMethodID(c, "pickFile", "(Ljava/lang/String;[Ljava/lang/String;)Ljava/lang/String;");
    g_pick_folder = e->GetMethodID(c, "pickFolder", "(Ljava/lang/String;)Ljava/lang/String;");
    g_save_file = e->GetMethodID(c, "saveFile", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    g_copy_text = e->GetMethodID(c, "copyText", "(Ljava/lang/String;)Z");
    g_start_library = e->GetMethodID(c, "startLibrary",
                                     "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
                                     "Ljava/lang/String;Z)"
                                     "Ljava/lang/String;");
    g_finish = e->GetMethodID(c, "finish", "()V");
    g_finish_save = e->GetMethodID(c, "finishSave", "(Ljava/lang/String;)Z");
    g_pick_tree = e->GetMethodID(c, "pickTree", "(Ljava/lang/String;)Ljava/lang/String;");
    g_list_tree = e->GetMethodID(c, "listTree", "(Ljava/lang/String;)[Ljava/lang/String;");
    g_copy_document = e->GetMethodID(c, "copyDocument", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    g_export_folder = e->GetMethodID(c, "exportFolder", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    g_share_log = e->GetMethodID(c, "shareLog", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    const jmethodID assets = e->GetMethodID(c, "assets", "()Landroid/content/res/AssetManager;");
    if (e->ExceptionCheck()) {
        e->ExceptionDescribe();
        e->ExceptionClear();
        return JNI_FALSE;
    }
    // Kept for as long as the process lives: the native manager is the Java one's.
    if (jobject manager = e->CallObjectMethod(bridge, assets); manager != nullptr) g_assets = AAssetManager_fromJava(e, e->NewGlobalRef(manager));
    install_hooks();
    auto launcher = std::make_unique<mhf::launcher::Launcher>(platform::from_utf8(utf8(e, base)), platform::from_utf8(utf8(e, data)),
                                                              platform::from_utf8(utf8(e, saves)));
    launcher->set_library_dir(platform::from_utf8(utf8(e, libraries)));
    g_queue.start();
    app::start(std::move(launcher), android_host(), false);
    g_started = true;
    __android_log_print(ANDROID_LOG_INFO, "MHForever", "launcher started");
    return JNI_TRUE;
}

// The names of the page's functions, for the script that defines them in the page.
JNIEXPORT jobjectArray JNICALL Java_io_github_mango77x_mhforever_NativeLauncher_functions(JNIEnv *e, jclass) {
    std::vector<std::string> names;
    for (const auto &b : app::bindings()) names.emplace_back(b.name);
    return jstrings(e, names);
}

// A call from the page (LauncherBridge.call, on the WebView's JavaBridge thread): it runs on the launcher's thread.
JNIEXPORT void JNICALL Java_io_github_mango77x_mhforever_NativeLauncher_call(JNIEnv *e, jclass, jstring name, jstring id,
                                                                            jstring request) {
    const auto it = handlers().find(utf8(e, name));
    std::string call_id = utf8(e, id);
    if (it == handlers().end()) {
        g_queue.post([call_id] { eval_in_page("window.__mhfAnswer(" + mhf::launcher::Json(call_id).dump() + ",null)"); });
        return;
    }
    g_queue.post([name = it->first, handler = it->second, call_id, req = utf8(e, request)] {
        const auto started = std::chrono::steady_clock::now();
        app::call(handler, call_id.c_str(), req.c_str());
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        if (ms >= 500) __android_log_print(ANDROID_LOG_INFO, "MHForever", "%s took %lld ms", name.c_str(), static_cast<long long>(ms));
    });
}

} // extern "C"
