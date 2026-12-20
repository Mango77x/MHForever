#pragma once

// The player's RetroAchievements account, for the launcher (docs/21-retroachievements.md): signing in once with the
// password, which is sent to RetroAchievements and never kept, for the login token the games use; and the achievements
// of a copy with what the player unlocked. Blocking calls (a few seconds at most): call them off the UI's thread.

#include "achievements/achievements.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace mhf::achievements {

struct Account {
    std::string user;         // as RetroAchievements spells it
    std::string display_name; // the name it shows
    std::string token;        // what the games sign in with; never shown
    std::string avatar_url;
    std::uint32_t points = 0;          // softcore (casual) points: what MHForever's unlocks add to
    std::uint32_t points_hardcore = 0; // hardcore points, earned elsewhere (RetroPoints are not in the sign-in answer)
};

struct SignIn {
    bool ok = false;
    Account account;
    bool refused = false; // wrong user name or password, or a token that no longer works
    std::string error;    // why not, for the player
};

// `password` signs in with it; else `token` checks a saved sign-in (and refreshes the points). `host` empty:
// retroachievements.org.
SignIn sign_in(const HttpTransport &http, const std::string &host, const std::string &user, const std::string &password,
               const std::string &token);

struct AchievementSet {
    std::uint32_t id = 0;      // the achievement set
    std::uint32_t game_id = 0; // its RetroAchievements game (a subset has its own), for its unlocks
    std::string title;         // the game's title for the core set, else the subset's ("Guild Master")
    std::string icon_url;
    bool core = false;
};

struct AchievementEntry {
    std::size_t set = 0; // in GameAchievements::sets
    std::uint32_t id = 0, points = 0;
    std::string title, description;
    std::string badge_url, badge_locked_url;
    float rarity = 0.0f; // percent of the game's players who have it (casual)
    bool unlocked = false;
};

struct GameAchievements {
    bool ok = false;
    bool unknown_copy = false; // RetroAchievements has no set for this copy
    std::uint32_t game_id = 0;
    std::string title, icon_url;
    std::vector<AchievementSet> sets;           // the core set first, then the subsets the copy brings (bonus sets)
    std::vector<AchievementEntry> achievements; // every set's, in the sets' order
    std::string error;
};

// The achievements of the copy whose RetroAchievements hash is `hash` (psp_disc_hash()), with the casual unlocks of the
// signed-in player: the core set and the subsets RetroAchievements loads with it, as the games load them.
GameAchievements game_achievements(const HttpTransport &http, const std::string &host, const Account &account,
                                   const std::string &hash);

// The User-Agent the launcher sends: base_user_agent() with rcheevos' clause, as the games send it.
std::string launcher_user_agent(std::string_view version);

} // namespace mhf::achievements
