// The launcher's entry point on the desktop: a system web view showing the embedded UI, with the `mhf_*` functions
// (app.cpp; launcher/ui/src/bridge.ts documents the protocol) bound for it.

#include "app.hpp"
#include "cli.hpp"
#include "launcher.hpp"
#include "platform.hpp"

#include "webview/webview.h"

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

extern const unsigned char kUiHtml[];
extern const std::size_t kUiHtmlSize;

namespace {

namespace app = mhf::launcher::app;
namespace platform = mhf::launcher::platform;
namespace fs = std::filesystem;

webview_t g_view{};

// Runs `work` on the window's thread (safe from any thread).
void dispatch(std::function<void()> work) {
    auto *payload = new std::function<void()>(std::move(work));
    webview_dispatch(
        g_view,
        [](webview_t, void *arg) {
            std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(arg));
            (*f)();
        },
        payload);
}

app::Host desktop_host() {
    app::Host host;
    host.dispatch = dispatch;
    host.eval = [](std::string js) { dispatch([js = std::move(js)] { webview_eval(g_view, js.c_str()); }); };
    host.answer = [](std::string id, std::string json) {
        dispatch([id = std::move(id), json = std::move(json)] { webview_return(g_view, id.c_str(), 0, json.c_str()); });
    };
    host.terminate = [] { dispatch([] { webview_terminate(g_view); }); };
    host.window = [] { return webview_get_window(g_view); };
    return host;
}

void bind_all() {
    for (const auto &binding : app::bindings()) {
        webview_bind(
            g_view, binding.name,
            [](const char *id, const char *req, void *arg) { app::call(reinterpret_cast<app::Handler>(arg), id, req); },
            reinterpret_cast<void *>(binding.handler));
    }
}

#if defined(_WIN32)
// A window-subsystem program has no console of its own: borrow the one it was started from.
void attach_parent_console() {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
}
#endif

} // namespace

#if defined(_WIN32)
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    // Paint the window in the launcher's ground colour from the first frame (no white flash).
    SetEnvironmentVariableW(L"WEBVIEW2_DEFAULT_BACKGROUND_COLOR", L"FF0B0C10");
    const bool debug = GetEnvironmentVariableW(L"MHF_LAUNCHER_DEBUG", nullptr, 0) > 0;
    {
        // WinMain leaves the CRT's __wargv unset, so read the wide command line directly.
        int wargc = 0;
        LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        if (wargv != nullptr) {
            std::vector<std::string> args;
            for (int i = 0; i < wargc; ++i) args.push_back(platform::to_utf8(fs::path(wargv[i])));
            LocalFree(wargv);
            if (args.size() > 1 && (args[1] == "--install" || args[1] == "--update")) {
                attach_parent_console();
                return mhf::launcher::cli::run(args);
            }
        }
    }
#else
int main(int argc, char **argv) {
    const bool debug = std::getenv("MHF_LAUNCHER_DEBUG") != nullptr;
    if (argc > 1 && mhf::launcher::cli::handles(argv[1])) return mhf::launcher::cli::run(std::vector<std::string>(argv, argv + argc));
#endif
    auto launcher = std::make_unique<mhf::launcher::Launcher>(platform::install_dir());
    g_view = webview_create(debug ? 1 : 0, nullptr);
    if (g_view == nullptr) {
#if defined(_WIN32)
        platform::show_error("MHForever",
                             "The launcher needs the Microsoft Edge WebView2 Runtime, which is part of Windows 11 and "
                             "most Windows 10 installations.\n\nInstall it from "
                             "https://developer.microsoft.com/microsoft-edge/webview2/ and start the launcher again.");
#elif defined(__APPLE__)
        platform::show_error("MHForever", "The launcher could not open its WKWebView window.");
#else
        platform::show_error("MHForever", "The launcher needs WebKitGTK (libwebkit2gtk-4.1).");
#endif
        return 1;
    }
    webview_set_title(g_view, "MHForever");
    webview_set_size(g_view, 960, 640, WEBVIEW_HINT_MIN);
    webview_set_size(g_view, 1280, 800, WEBVIEW_HINT_NONE);
    platform::style_window(webview_get_window(g_view));

    bind_all();
    app::start(std::move(launcher), desktop_host(), true);
#if defined(__APPLE__)
    platform::before_quit(app::stop);
#endif
    webview_set_html(g_view, std::string(reinterpret_cast<const char *>(kUiHtml), kUiHtmlSize).c_str());
    webview_run(g_view);
    app::stop();
    webview_destroy(g_view);
    return 0;
}
