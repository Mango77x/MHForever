#pragma once

// RetroAchievements in casual mode (docs/21-retroachievements.md): the player's existing achievement sets, checked
// against the game's own memory by rcheevos (third_party/rcheevos), as RetroAchievements asks of recompilations
// (its "Recomps & Decomps" guidelines):
//   - casual mode only: hardcore is switched off as soon as the client exists and never switched on, so no hardcore
//     unlocks and no leaderboard entries (leaderboards are hardcore only) are ever sent;
//   - the existing set of the original game, as it is, found by the RetroAchievements hash of the player's own copy
//     (never a game id written here);
//   - the same unique User-Agent on every request ("MHForever/<version> (<OS>)" and rcheevos' clause);
//   - the player's password is never seen here: the launcher signs in once and keeps only the user name and the token.
// Console-independent: the console's program reads its memory for rcheevos and draws the notices.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::achievements {

// One request to the RetroAchievements server, as rcheevos builds it (a POST when post_data is set, a GET otherwise).
struct HttpRequest {
    std::string url;
    std::string post_data;
    std::string content_type;
};
// The answer: the HTTP status and the body. A status of 0 or less: no answer (no network, a timeout); rcheevos retries.
struct HttpResponse {
    int status = 0;
    std::string body;
};
using HttpCallback = std::function<void(HttpResponse)>;
// Sends a request and calls the callback once, from any thread, with the answer. Never blocks the caller.
using HttpTransport = std::function<void(const HttpRequest &, HttpCallback)>;

// The system's HTTPS stack (WinHTTP on Windows, the system's curl on Linux, java.net on Android), each request on its own
// thread, with `user_agent` as the User-Agent header.
HttpTransport system_transport(std::string user_agent);

// "MHForever/0.18.0 (Windows)": the client name, its version and the operating system, in the format RetroAchievements
// parses. The session adds rcheevos' own clause after it.
std::string base_user_agent(std::string_view version);

// The RetroAchievements hash of a PSP disc: MD5 of PSP_GAME/PARAM.SFO followed by PSP_GAME/SYSDIR/EBOOT.BIN, the files as
// they are on the disc (rcheevos' rc_hash, "Game Identification" in RetroAchievements' developer docs). Lowercase hex.
std::string psp_disc_hash(const std::vector<std::uint8_t> &param_sfo, const std::vector<std::uint8_t> &eboot);

// The RetroAchievements hash of a PlayStation 2 disc: MD5 of the boot file's name as SYSTEM.CNF gives it
// ("SLPM_662.80", without the device and the version) followed by that file. Lowercase hex.
std::string ps2_disc_hash(std::string_view boot_file, const std::vector<std::uint8_t> &program);

#if defined(__ANDROID__)
// Android: how the HTTPS requests get the JNI environment of their thread. The games have SDL's
// (SDL_GetAndroidJNIEnv, found at run time); the launcher, which has no SDL, gives its own.
void set_android_jni(std::function<void *()> env_of_this_thread);
#endif

// rcheevos' console ids that the programs use.
inline constexpr std::uint32_t kConsolePsp = 41;
inline constexpr std::uint32_t kConsolePs2 = 21;

// A square picture (an achievement's badge, the game's icon): premultiplied RGBA, R in the low byte, as the overlay draws.
struct Badge {
    int size = 0;
    std::vector<std::uint32_t> pixels;
};

// What the program shows over the game for a few seconds.
struct Notice {
    enum class Kind {
        unlocked,     // an achievement was unlocked
        completed,    // every achievement of the game (or of a subset) is unlocked
        game_ready,   // signed in, the game's set is loaded
        game_unknown, // this copy has no set on RetroAchievements
        problem,      // signing in failed, or the server keeps failing
        offline,      // the server cannot be reached: unlocks wait
        online,       // back online
        challenge,    // a challenge achievement is under way (it unlocks if the player keeps it up)
        progress,     // an achievement moved closer (`detail`: rcheevos' "3/10" or "45%"): a small indicator, not a card
        progress_done, // the progress indicator goes away
    };
    Kind kind = Kind::unlocked;
    std::string eyebrow; // a small line above the title ("Achievement unlocked")
    std::string title;
    std::string detail;
    Badge badge;     // empty: no picture
    int seconds = 5; // how long a card stays up
};

struct Options {
    std::string username;
    std::string token; // the login token from the launcher, never a password
    // The server (rcheevos' rc_client_set_host): empty for retroachievements.org. Tests and local checks only.
    std::string host;
    std::string version = "0.0.0"; // MHForever's version, for the User-Agent
    std::uint32_t console = kConsolePsp;
    std::string game_hash; // psp_disc_hash() of the player's copy
    // Copies `size` bytes of the console's memory at RetroAchievements address `address` into `buffer`; returns how many
    // it copied (0 outside memory). Called on the thread that calls do_frame().
    std::function<std::uint32_t(std::uint32_t address, std::uint8_t *buffer, std::uint32_t size)> read_memory;
    HttpTransport http; // empty: system_transport() with the session's User-Agent
    // Called from any thread. The program queues the notice and shows it over the game.
    std::function<void(Notice)> notify;
    // Diagnostics (one line each, no newline). Never given the token.
    std::function<void(std::string_view)> log;
};

class Session {
public:
    // Signs in with the token and loads the game's set, in the background. Nothing happens without a user name, a token
    // and a hash.
    explicit Session(Options options);
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // Once per frame the game presents, on the thread that runs the game: checks the achievements against memory.
    void do_frame();
    // While the game presents no frames (paused, loading): keeps the session alive. Any thread.
    void idle();

    // The User-Agent sent on every request.
    [[nodiscard]] const std::string &user_agent() const noexcept;
    // Signed in and the game's achievements are being checked.
    [[nodiscard]] bool active() const;
    // Hardcore is never on (exposed for tests).
    [[nodiscard]] bool hardcore() const;

    struct State;

private:
    std::shared_ptr<State> state_;
};

} // namespace mhf::achievements
