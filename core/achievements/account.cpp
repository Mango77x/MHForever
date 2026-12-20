#include "achievements/account.hpp"

#include "rc_api_runtime.h"
#include "rc_api_user.h"
#include "rc_client.h"
#include "rc_error.h"

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

namespace mhf::achievements {

namespace {

// Sends one request and waits for its answer (at most 45 s: the transport gives up after 30).
HttpResponse send(const HttpTransport &http, const rc_api_request_t &request) {
    struct Wait {
        std::mutex mutex;
        std::condition_variable cv;
        std::optional<HttpResponse> response;
    };
    auto wait = std::make_shared<Wait>();
    HttpRequest r;
    r.url = request.url ? request.url : "";
    r.post_data = request.post_data ? request.post_data : "";
    r.content_type = request.content_type ? request.content_type : "";
    http(std::move(r), [wait](HttpResponse response) {
        std::lock_guard lock(wait->mutex);
        wait->response = std::move(response);
        wait->cv.notify_all();
    });
    std::unique_lock lock(wait->mutex);
    if (!wait->cv.wait_for(lock, std::chrono::seconds(45), [&] { return wait->response.has_value(); })) return {};
    return *wait->response;
}

rc_api_server_response_t server_response(const HttpResponse &r) {
    rc_api_server_response_t s{};
    s.body = r.body.c_str();
    s.body_length = r.body.size();
    s.http_status_code = r.status > 0 ? r.status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
    return s;
}

struct Request {
    rc_api_request_t request{};
    ~Request() { rc_api_destroy_request(&request); }
};

const rc_api_host_t *host_of(const std::string &host, rc_api_host_t &storage) {
    if (host.empty()) return nullptr;
    storage.host = host.c_str();
    storage.media_host = nullptr;
    return &storage;
}

constexpr std::uint32_t kWarningAchievement = 101000001; // rcheevos' RC_CLIENT_ACHIEVEMENT_WARNING_ID

const char *kUnreachable = "RetroAchievements could not be reached. Check the connection and try again.";

} // namespace

std::string launcher_user_agent(std::string_view version) {
    char clause[64] = {};
    rc_client_get_user_agent_clause(nullptr, clause, sizeof clause);
    std::string ua = base_user_agent(version);
    if (clause[0] != '\0') ua += std::string(" ") + clause;
    return ua;
}

SignIn sign_in(const HttpTransport &http, const std::string &host, const std::string &user, const std::string &password,
               const std::string &token) {
    SignIn out;
    if (user.empty() || (password.empty() && token.empty())) {
        out.error = "Enter your RetroAchievements user name and password.";
        return out;
    }
    rc_api_login_request_t params{};
    params.username = user.c_str();
    if (!password.empty()) {
        params.password = password.c_str();
    } else {
        params.api_token = token.c_str();
    }
    Request req;
    rc_api_host_t h{};
    if (rc_api_init_login_request_hosted(&req.request, &params, host_of(host, h)) != RC_OK) {
        out.error = "The sign-in could not be prepared.";
        return out;
    }
    const HttpResponse r = send(http, req.request);
    if (r.status <= 0) {
        out.error = kUnreachable;
        return out;
    }
    rc_api_login_response_t login{};
    const rc_api_server_response_t s = server_response(r);
    const int result = rc_api_process_login_server_response(&login, &s);
    if (result == RC_OK && login.response.succeeded && login.api_token && *login.api_token) {
        out.ok = true;
        out.account.user = login.username ? login.username : user;
        out.account.display_name = login.display_name && *login.display_name ? login.display_name : out.account.user;
        out.account.token = login.api_token;
        out.account.avatar_url = login.avatar_url ? login.avatar_url : "";
        out.account.points = login.score_softcore;
        out.account.points_hardcore = login.score;
    } else {
        out.refused = result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED ||
                      r.status == 401 || r.status == 403;
        if (out.refused) {
            out.error = password.empty() ? "Your RetroAchievements sign-in has expired. Sign in again."
                                         : "RetroAchievements did not accept this user name and password.";
        } else {
            out.error = login.response.error_message && *login.response.error_message ? login.response.error_message : kUnreachable;
        }
    }
    rc_api_destroy_login_response(&login);
    return out;
}

GameAchievements game_achievements(const HttpTransport &http, const std::string &host, const Account &account,
                                   const std::string &hash) {
    GameAchievements out;
    rc_api_host_t h{};
    // The set, by the copy's hash.
    rc_api_fetch_game_sets_request_t sets_params{};
    sets_params.username = account.user.c_str();
    sets_params.api_token = account.token.c_str();
    sets_params.game_hash = hash.c_str();
    Request sets_req;
    if (rc_api_init_fetch_game_sets_request_hosted(&sets_req.request, &sets_params, host_of(host, h)) != RC_OK) {
        out.error = "The request could not be prepared.";
        return out;
    }
    const HttpResponse sets_r = send(http, sets_req.request);
    if (sets_r.status <= 0) {
        out.error = kUnreachable;
        return out;
    }
    rc_api_fetch_game_sets_response_t sets{};
    const rc_api_server_response_t s1 = server_response(sets_r);
    const int sets_result = rc_api_process_fetch_game_sets_server_response(&sets, &s1);
    if (sets_result != RC_OK || !sets.response.succeeded || sets.id == 0) {
        out.unknown_copy = sets_result == RC_NOT_FOUND || sets_r.status == 404 || (sets_result == RC_OK && sets.id == 0);
        out.error = out.unknown_copy ? "RetroAchievements has no achievements for this copy."
                                     : (sets.response.error_message && *sets.response.error_message ? sets.response.error_message
                                                                                                    : kUnreachable);
        rc_api_destroy_fetch_game_sets_response(&sets);
        return out;
    }
    out.game_id = sets.session_game_id ? sets.session_game_id : sets.id;
    out.title = sets.title ? sets.title : "";
    out.icon_url = sets.image_url ? sets.image_url : "";
    for (std::uint32_t i = 0; i < sets.num_sets; ++i) {
        const auto &set = sets.sets[i];
        AchievementSet info;
        info.id = set.id;
        info.game_id = set.game_id ? set.game_id : out.game_id;
        info.core = set.type == RC_ACHIEVEMENT_SET_TYPE_CORE;
        info.title = info.core || !set.title || !*set.title ? out.title : set.title;
        info.icon_url = set.image_url ? set.image_url : "";
        // The core set first, as rcheevos orders them.
        const auto at = info.core ? out.sets.begin() : out.sets.end();
        const std::size_t index = static_cast<std::size_t>(at - out.sets.begin());
        if (info.core) {
            for (auto &e : out.achievements) ++e.set;
        }
        out.sets.insert(at, info);
        std::vector<AchievementEntry> mine;
        for (std::uint32_t k = 0; k < set.num_achievements; ++k) {
            const auto &a = set.achievements[k];
            if (a.category != RC_ACHIEVEMENT_CATEGORY_CORE) continue; // unofficial ones are not shown
            // RetroAchievements' "Warning: Unknown Emulator" (hardcore cannot be earned with an unregistered client): not
            // an achievement of the game, and rcheevos leaves it out of its counts too.
            if (a.id == kWarningAchievement) continue;
            AchievementEntry e;
            e.set = index;
            e.id = a.id;
            e.points = a.points;
            e.title = a.title ? a.title : "";
            e.description = a.description ? a.description : "";
            e.badge_url = a.badge_url ? a.badge_url : "";
            e.badge_locked_url = a.badge_locked_url ? a.badge_locked_url : "";
            e.rarity = a.rarity;
            mine.push_back(std::move(e));
        }
        out.achievements.insert(info.core ? out.achievements.begin() : out.achievements.end(), mine.begin(), mine.end());
    }
    rc_api_destroy_fetch_game_sets_response(&sets);

    // What the player unlocked, casual mode: each set's RetroAchievements game on its own.
    std::set<std::uint32_t> got;
    std::set<std::uint32_t> asked;
    for (const auto &set : out.sets) {
        if (!asked.insert(set.game_id).second) continue;
        rc_api_fetch_user_unlocks_request_t unlock_params{};
        unlock_params.username = account.user.c_str();
        unlock_params.api_token = account.token.c_str();
        unlock_params.game_id = set.game_id;
        unlock_params.hardcore = 0;
        Request unlock_req;
        if (rc_api_init_fetch_user_unlocks_request_hosted(&unlock_req.request, &unlock_params, host_of(host, h)) != RC_OK) {
            out.error = "The request could not be prepared.";
            return out;
        }
        const HttpResponse unlock_r = send(http, unlock_req.request);
        if (unlock_r.status <= 0) {
            out.error = kUnreachable;
            return out;
        }
        rc_api_fetch_user_unlocks_response_t unlocks{};
        const rc_api_server_response_t s2 = server_response(unlock_r);
        if (rc_api_process_fetch_user_unlocks_server_response(&unlocks, &s2) != RC_OK || !unlocks.response.succeeded) {
            out.error = unlocks.response.error_message && *unlocks.response.error_message ? unlocks.response.error_message : kUnreachable;
            rc_api_destroy_fetch_user_unlocks_response(&unlocks);
            return out;
        }
        got.insert(unlocks.achievement_ids, unlocks.achievement_ids + unlocks.num_achievement_ids);
        rc_api_destroy_fetch_user_unlocks_response(&unlocks);
    }
    for (auto &e : out.achievements) e.unlocked = got.count(e.id) != 0;
    out.ok = true;
    return out;
}

} // namespace mhf::achievements
