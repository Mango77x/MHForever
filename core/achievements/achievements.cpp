#include "achievements/achievements.hpp"

#include "rc_client.h"
#include "rc_consoles.h"
#include "rc_error.h"

extern "C" {
#include "rhash/md5.h" // rcheevos' own MD5, the one rc_hash uses
}

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <vector>
#include <mutex>
#include <utility>

namespace mhf::achievements {

std::string base_user_agent(std::string_view version) {
#if defined(_WIN32)
    const char *os = "Windows";
#elif defined(__ANDROID__)
    const char *os = "Android";
#elif defined(__linux__)
    const char *os = "Linux";
#elif defined(__APPLE__)
    const char *os = "macOS";
#else
    const char *os = "Unknown";
#endif
    // No "/" in the client name and only the OS in parentheses: RetroAchievements' User-Agent parser reads
    // "name/version (os) key/value ...".
    std::string v(version.empty() ? std::string_view("0.0.0") : version);
    return "MHForever/" + v + " (" + os + ")";
}

namespace {

std::string finish_hash(md5_state_t &md5) {
    md5_byte_t digest[16];
    md5_finish(&md5, digest);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (const md5_byte_t b : digest) {
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
}

} // namespace

std::string psp_disc_hash(const std::vector<std::uint8_t> &param_sfo, const std::vector<std::uint8_t> &eboot) {
    md5_state_t md5;
    md5_init(&md5);
    if (!param_sfo.empty()) md5_append(&md5, param_sfo.data(), static_cast<int>(param_sfo.size()));
    if (!eboot.empty()) md5_append(&md5, eboot.data(), static_cast<int>(eboot.size()));
    return finish_hash(md5);
}

std::string ps2_disc_hash(std::string_view boot_file, const std::vector<std::uint8_t> &program) {
    md5_state_t md5;
    md5_init(&md5);
    md5_append(&md5, reinterpret_cast<const md5_byte_t *>(boot_file.data()), static_cast<int>(boot_file.size()));
    if (!program.empty()) md5_append(&md5, program.data(), static_cast<int>(program.size()));
    return finish_hash(md5);
}

namespace {

// A PNG (the server's badges are 64x64) as premultiplied RGBA, R in the low byte. Empty when it cannot be decoded.
Badge decode_badge(const std::string &png) {
    Badge badge;
    int w = 0, h = 0, channels = 0;
    unsigned char *rgba = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(png.data()), static_cast<int>(png.size()), &w,
                                                &h, &channels, 4);
    if (!rgba) return badge;
    if (w > 0 && w == h && w <= 512) {
        badge.size = w;
        badge.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
        for (std::size_t i = 0; i < badge.pixels.size(); ++i) {
            const unsigned char *p = rgba + i * 4;
            const std::uint32_t a = p[3];
            const auto pre = [a](unsigned char c) { return (static_cast<std::uint32_t>(c) * a + 127u) / 255u; };
            badge.pixels[i] = pre(p[0]) | (pre(p[1]) << 8) | (pre(p[2]) << 16) | (a << 24);
        }
    }
    stbi_image_free(rgba);
    return badge;
}

// 1500 -> "1,500"
std::string grouped(std::uint32_t n) {
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

std::string plural(std::uint32_t n, const char *one, const char *many) {
    return grouped(n) + " " + (n == 1 ? one : many);
}

} // namespace

struct Session::State : std::enable_shared_from_this<State> {
    Options options;
    std::string user_agent;
    rc_client_t *client = nullptr;
    // HTTP answers can come after the session ended: they only reach rcheevos while `alive` (held during the call).
    std::recursive_mutex alive_mutex;
    bool alive = true;
    std::atomic<bool> ready{false};
    // Badges already fetched, by address: a progress indicator shows its badge again and again.
    std::mutex badge_mutex;
    std::map<std::string, Badge> badges;
    // Counts the progress notices (shown or hidden): a badge that comes late is shown only on the latest one.
    std::atomic<std::uint64_t> progress_count{0};
    // The subsets loaded with the core set (bonus sets, which the copy's own hash brings): the title of each
    // achievement's subset, for the unlock card. Core achievements are not in it.
    std::mutex subset_mutex;
    std::map<std::uint32_t, std::string> subset_of;

    // Fills subset_of; returns the subsets other than the core set.
    std::vector<const rc_client_subset_t *> learn_subsets() {
        std::vector<const rc_client_subset_t *> extra;
        rc_client_subset_list_t *subsets = rc_client_create_subset_list(client);
        if (!subsets) return extra;
        const std::uint32_t core = subsets->num_subsets > 0 ? subsets->subsets[0]->id : 0;
        for (std::uint32_t i = 1; i < subsets->num_subsets; ++i) extra.push_back(subsets->subsets[i]);
        std::map<std::uint32_t, std::string> names;
        if (rc_client_achievement_list_t *list = rc_client_create_achievement_list(
                client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE)) {
            for (std::uint32_t b = 0; b < list->num_buckets; ++b) {
                const auto &bucket = list->buckets[b];
                if (bucket.subset_id == 0 || bucket.subset_id == core) continue;
                const rc_client_subset_t *info = rc_client_get_subset_info(client, bucket.subset_id);
                if (!info || !info->title) continue;
                for (std::uint32_t a = 0; a < bucket.num_achievements; ++a) names[bucket.achievements[a]->id] = info->title;
            }
            rc_client_destroy_achievement_list(list);
        }
        rc_client_destroy_subset_list(subsets);
        std::lock_guard lock(subset_mutex);
        subset_of = std::move(names);
        return extra;
    }

    void log(const std::string &line) const {
        if (!options.log) return;
        std::string safe = line;
        if (!options.token.empty()) { // rcheevos does not log the token; keep it that way whatever it logs
            for (std::size_t at; (at = safe.find(options.token)) != std::string::npos;) safe.replace(at, options.token.size(), "***");
        }
        options.log(safe);
    }
    void notify(Notice notice) {
        std::lock_guard lock(alive_mutex); // a badge can arrive after the session (and the program's overlay) ended
        if (alive && options.notify) options.notify(std::move(notice));
    }

    // Shows the notice with its badge: at once when the badge was fetched before, otherwise once it is fetched (or
    // without it, when it cannot be). `wait` false: at once in any case (progress indicators, which must not come after
    // the one that hides them), and again with the badge when it comes while that notice is still the latest.
    void notify_with_badge(Notice notice, const char *url, bool wait = true) {
        if (!url || !*url || !options.http) {
            notify(std::move(notice));
            return;
        }
        const std::string key = url;
        {
            std::lock_guard lock(badge_mutex);
            if (const auto it = badges.find(key); it != badges.end()) {
                notice.badge = it->second;
                notify(std::move(notice));
                return;
            }
        }
        const std::uint64_t count = progress_count.load();
        if (!wait) notify(notice);
        std::weak_ptr<State> weak = weak_from_this();
        options.http(HttpRequest{url, {}, {}}, [weak, key, wait, count, notice = std::move(notice)](HttpResponse response) mutable {
            const auto self = weak.lock();
            if (!self) return;
            if (response.status == 200) notice.badge = decode_badge(response.body);
            {
                std::lock_guard lock(self->badge_mutex);
                if (self->badges.size() >= 256) self->badges.clear(); // a long session: start over rather than grow
                self->badges[key] = notice.badge;
            }
            if (wait || (!notice.badge.pixels.empty() && self->progress_count.load() == count)) self->notify(std::move(notice));
        });
    }

    void game_loaded(int result, const char *error) {
        if (result == RC_OK) {
            const rc_client_game_t *game = rc_client_get_game_info(client);
            rc_client_user_game_summary_t summary{};
            rc_client_get_user_game_summary(client, &summary);
            const auto subsets = learn_subsets();
            ready = true;
            Notice n;
            n.kind = Notice::Kind::game_ready;
            n.eyebrow = "RetroAchievements \xC2\xB7 casual mode";
            if (!subsets.empty()) n.eyebrow += " \xC2\xB7 " + plural(static_cast<std::uint32_t>(subsets.size()), "subset", "subsets");
            for (const rc_client_subset_t *sub : subsets) {
                rc_client_user_game_summary_t ss{};
                rc_client_get_user_subset_summary(client, sub->id, &ss);
                log(std::string("subset: ") + (sub->title ? sub->title : "?") + ", " + std::to_string(ss.num_unlocked_achievements) +
                    "/" + std::to_string(ss.num_core_achievements) + " unlocked");
            }
            n.title = game && game->title ? game->title : "Achievements on";
            n.detail = summary.num_core_achievements == 0
                           ? std::string("This game has no achievements yet.")
                           : grouped(summary.num_unlocked_achievements) + " of " +
                                 plural(summary.num_core_achievements, "achievement", "achievements") + " unlocked \xC2\xB7 " +
                                 grouped(summary.points_unlocked) + " of " + plural(summary.points_core, "point", "points") + ".";
            n.seconds = 6;
            log("game loaded: " + n.title + ", " + std::to_string(summary.num_unlocked_achievements) + "/" +
                std::to_string(summary.num_core_achievements) + " unlocked");
            notify_with_badge(std::move(n), game ? game->badge_url : nullptr);
            return;
        }
        if (result == RC_NO_GAME_LOADED) {
            log("this copy is not known to RetroAchievements (hash " + options.game_hash + ")");
            Notice n;
            n.kind = Notice::Kind::game_unknown;
            n.eyebrow = "RetroAchievements";
            n.title = "No achievements for this copy";
            n.detail = "RetroAchievements does not recognise this copy of the game.";
            notify(std::move(n));
            return;
        }
        log(std::string("loading the game's achievements failed: ") + (error ? error : rc_error_str(result)));
        Notice n;
        n.kind = Notice::Kind::problem;
        n.eyebrow = "RetroAchievements";
        n.title = "Achievements are off";
        n.detail = error && *error ? error : "The game's achievements could not be loaded.";
        notify(std::move(n));
    }

    void logged_in(int result, const char *error) {
        if (result != RC_OK) {
            log(std::string("signing in failed: ") + (error ? error : rc_error_str(result)));
            Notice n;
            n.kind = Notice::Kind::problem;
            n.eyebrow = "RetroAchievements";
            n.title = "Could not sign in";
            n.detail = result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN
                           ? std::string("Sign in again in the launcher's settings.")
                           : std::string("RetroAchievements could not be reached: no achievements this time.");
            notify(std::move(n));
            return;
        }
        log("signed in as " + options.username);
        rc_client_begin_load_game(
            client, options.game_hash.c_str(),
            [](int r, const char *e, rc_client_t *c, void *) {
                static_cast<State *>(rc_client_get_userdata(c))->game_loaded(r, e);
            },
            nullptr);
    }

    void on_event(const rc_client_event_t &e) {
        switch (e.type) {
        case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED: {
            if (!e.achievement) return;
            Notice n;
            n.kind = Notice::Kind::unlocked;
            n.eyebrow = "Achievement unlocked \xC2\xB7 ";
            {
                std::lock_guard lock(subset_mutex);
                if (const auto it = subset_of.find(e.achievement->id); it != subset_of.end()) n.eyebrow += it->second + " \xC2\xB7 ";
            }
            n.eyebrow += plural(e.achievement->points, "point", "points");
            n.title = e.achievement->title ? e.achievement->title : "";
            n.detail = e.achievement->description ? e.achievement->description : "";
            log("unlocked: " + n.title + " (" + std::to_string(e.achievement->id) + ")");
            notify_with_badge(std::move(n), e.achievement->badge_url);
            return;
        }
        case RC_CLIENT_EVENT_GAME_COMPLETED:
        case RC_CLIENT_EVENT_SUBSET_COMPLETED: {
            const rc_client_game_t *game = rc_client_get_game_info(client);
            Notice n;
            n.kind = Notice::Kind::completed;
            // The core set (the game) or one of its subsets, each with its own counts and picture.
            const bool subset = e.type == RC_CLIENT_EVENT_SUBSET_COMPLETED && e.subset;
            rc_client_user_game_summary_t summary{};
            if (subset) {
                rc_client_get_user_subset_summary(client, e.subset->id, &summary);
            } else {
                rc_client_get_user_game_summary(client, &summary);
            }
            n.eyebrow = std::string(subset ? "Subset completed" : "Completed") + " \xC2\xB7 " +
                        plural(summary.num_core_achievements, "achievement", "achievements") + ", " +
                        plural(summary.points_core, "point", "points");
            n.title = subset && e.subset->title ? e.subset->title : (game && game->title ? game->title : "");
            n.detail = "Every achievement unlocked. Well hunted!";
            n.seconds = 10;
            log("completed: " + n.title);
            notify_with_badge(std::move(n), subset && e.subset->badge_url ? e.subset->badge_url : (game ? game->badge_url : nullptr));
            return;
        }
        case RC_CLIENT_EVENT_SERVER_ERROR:
            if (e.server_error) {
                log(std::string("server error (") + (e.server_error->api ? e.server_error->api : "?") +
                    "): " + (e.server_error->error_message ? e.server_error->error_message : ""));
            }
            return;
        case RC_CLIENT_EVENT_DISCONNECTED: {
            log("offline: unlocks wait for the connection");
            Notice n;
            n.kind = Notice::Kind::offline;
            n.eyebrow = "RetroAchievements";
            n.title = "Offline";
            n.detail = "Unlocks are sent as soon as the connection is back.";
            notify(std::move(n));
            return;
        }
        case RC_CLIENT_EVENT_RECONNECTED: {
            log("back online: pending unlocks sent");
            Notice n;
            n.kind = Notice::Kind::online;
            n.eyebrow = "RetroAchievements";
            n.title = "Back online";
            n.detail = "Pending unlocks were sent.";
            notify(std::move(n));
            return;
        }
        case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW: {
            if (!e.achievement) return;
            Notice n;
            n.kind = Notice::Kind::challenge;
            n.eyebrow = "Challenge under way \xC2\xB7 " + plural(e.achievement->points, "point", "points");
            n.title = e.achievement->title ? e.achievement->title : "";
            n.detail = e.achievement->description ? e.achievement->description : "";
            n.seconds = 4;
            notify_with_badge(std::move(n), e.achievement->badge_url);
            return;
        }
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE: {
            if (!e.achievement) return;
            Notice n;
            n.kind = Notice::Kind::progress;
            n.title = e.achievement->title ? e.achievement->title : "";
            n.detail = e.achievement->measured_progress;
            ++progress_count;
            notify_with_badge(std::move(n), e.achievement->badge_url, false);
            return;
        }
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_HIDE: {
            ++progress_count;
            Notice n;
            n.kind = Notice::Kind::progress_done;
            notify(std::move(n));
            return;
        }
        default: return; // leaderboards are hardcore only and never active
        }
    }
};

Session::Session(Options options) : state_(std::make_shared<State>()) {
    State &s = *state_;
    s.options = std::move(options);
    s.client = rc_client_create(
        [](std::uint32_t address, std::uint8_t *buffer, std::uint32_t size, rc_client_t *c) -> std::uint32_t {
            const auto *self = static_cast<const State *>(rc_client_get_userdata(c));
            return self->options.read_memory ? self->options.read_memory(address, buffer, size) : 0u;
        },
        [](const rc_api_request_t *request, rc_client_server_callback_t callback, void *callback_data, rc_client_t *c) {
            auto *self = static_cast<State *>(rc_client_get_userdata(c));
            HttpRequest r;
            r.url = request->url ? request->url : "";
            if (request->post_data) r.post_data = request->post_data;
            if (request->content_type) r.content_type = request->content_type;
            std::shared_ptr<State> keep = self->shared_from_this();
            self->options.http(r, [keep, callback, callback_data](HttpResponse response) {
                std::lock_guard lock(keep->alive_mutex);
                if (!keep->alive) return;
                rc_api_server_response_t answer{};
                answer.body = response.body.c_str();
                answer.body_length = response.body.size();
                answer.http_status_code = response.status > 0 ? response.status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
                callback(&answer, callback_data);
            });
        });
    // Casual mode only, as RetroAchievements asks of recompilations: rcheevos starts in hardcore, so it is switched off
    // before anything else and never switched on.
    rc_client_set_hardcore_enabled(s.client, 0);
    rc_client_set_userdata(s.client, &s);
    // Memory is read only from do_frame(), on the game's thread.
    rc_client_set_allow_background_memory_reads(s.client, 0);
    rc_client_set_event_handler(s.client, [](const rc_client_event_t *e, rc_client_t *c) {
        if (e) static_cast<State *>(rc_client_get_userdata(c))->on_event(*e);
    });
    if (s.options.log) {
        // INFO also tells what became of each unlock that was sent: a few lines a session.
        rc_client_enable_logging(s.client, RC_CLIENT_LOG_LEVEL_INFO, [](const char *message, const rc_client_t *c) {
            if (message) static_cast<const State *>(rc_client_get_userdata(c))->log(std::string("rcheevos: ") + message);
        });
    }
    if (!s.options.host.empty()) rc_client_set_host(s.client, s.options.host.c_str());

    char clause[128] = {};
    rc_client_get_user_agent_clause(s.client, clause, sizeof clause);
    s.user_agent = base_user_agent(s.options.version);
    if (clause[0]) s.user_agent += std::string(" ") + clause;
    if (!s.options.http) s.options.http = system_transport(s.user_agent);

    if (s.options.username.empty() || s.options.token.empty() || s.options.game_hash.empty()) {
        s.log("not signed in: achievements are off");
        return;
    }
    rc_client_begin_login_with_token(
        s.client, s.options.username.c_str(), s.options.token.c_str(),
        [](int r, const char *e, rc_client_t *c, void *) { static_cast<State *>(rc_client_get_userdata(c))->logged_in(r, e); },
        nullptr);
}

Session::~Session() {
    std::lock_guard lock(state_->alive_mutex);
    state_->alive = false;
    state_->ready = false;
    rc_client_destroy(state_->client);
    state_->client = nullptr;
}

void Session::do_frame() {
    if (state_->client) rc_client_do_frame(state_->client);
}

void Session::idle() {
    if (state_->client) rc_client_idle(state_->client);
}

const std::string &Session::user_agent() const noexcept { return state_->user_agent; }

bool Session::active() const { return state_->ready.load(); }

bool Session::hardcore() const { return state_->client && rc_client_get_hardcore_enabled(state_->client) != 0; }

} // namespace mhf::achievements
