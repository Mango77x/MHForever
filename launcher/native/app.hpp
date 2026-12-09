#pragma once

// The launcher's `mhf_*` functions (launcher/ui/src/bridge.ts) and what they need from the window the UI runs in. The
// desktop's window is a system web view (main.cpp); Android's is the app's WebView (android_bridge.cpp). Both hand the
// page's calls to the same functions.

#include "json.hpp"
#include "launcher.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mhf::launcher::app {

// What the window does for the launcher. Every function may be called from any thread.
struct Host {
    std::function<void(std::function<void()>)> dispatch; // runs work on the window's own thread
    std::function<void(std::string js)> eval;            // runs script in the page
    std::function<void(std::string id, std::string json)> answer; // resolves the page's call `id` with JSON
    std::function<void()> terminate;                     // closes the window
    std::function<void *()> window;                      // the native window, for dialogs (may be null)
};

// A function of the page: `id` names the call, to be answered through Host::answer; `args` is the call's array.
using Handler = void (*)(const char *id, const Json &args);
struct Binding {
    const char *name;
    Handler handler;
};
const std::vector<Binding> &bindings();
// Runs `handler` for the page's call `id` with its arguments as the page sent them (a JSON array).
void call(Handler handler, const char *id, const char *request);

// Before the page loads: the launcher the functions work on and the window's host. `check_updates`: ask GitHub for a
// newer release when the settings say so (the desktop's self-update).
void start(std::unique_ptr<Launcher> launcher, Host host, bool check_updates);
// After the window has closed.
void stop();

} // namespace mhf::launcher::app
