#pragma once

// The game being played, shown on the player's Discord profile ("Playing MHForever": docs/07-launcher-ux.md section 3b).
// The launcher tells the Discord program running on this computer, through its local pipe or socket; nothing is sent
// anywhere else, and no account or password is involved. Without Discord nothing happens. Discord takes the activity
// away when the connection closes, so it lasts as long as this object. Android has no such connection.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::launcher {

struct DiscordActivity {
    std::string details; // "MH: Freedom Unite"
    std::string state;   // the edition when it has a name of its own ("FUComplete"), else ""
    std::string image;   // the name of its picture in MHForever's Discord application
    std::int64_t since = 0; // when the game started, in seconds since 1970: Discord counts from it
    bool operator==(const DiscordActivity &) const = default;
};

// What Discord shows for a copy of the catalog: its module ("mhfu"), its title and the name of its edition.
DiscordActivity discord_activity(std::string_view game, std::string_view title, std::string_view edition_name);

// A message as Discord's program expects it: the kind and the length of the text, 4 bytes each (little endian), then the text.
enum class DiscordOp : std::uint32_t { handshake = 0, frame = 1, close = 2, ping = 3, pong = 4 };
std::string discord_frame(DiscordOp op, std::string_view json);
struct DiscordMessage {
    DiscordOp op;
    std::string json;
};
// Takes the first whole message out of `received`; std::nullopt while it is not complete. A length no message of
// Discord's has makes `broken` true: the connection is of no use.
std::optional<DiscordMessage> take_discord_message(std::string &received, bool &broken);
// The SET_ACTIVITY command for `activity`.
std::string discord_command(const DiscordActivity &activity, std::int64_t process_id, int nonce);
// Where Discord's program may listen on this computer, in the order to try them.
std::vector<std::string> discord_addresses();

class DiscordPresence {
public:
    explicit DiscordPresence(std::vector<std::string> addresses = discord_addresses());
    ~DiscordPresence();
    DiscordPresence(const DiscordPresence &) = delete;
    DiscordPresence &operator=(const DiscordPresence &) = delete;
    // Shows `activity`, or nothing (std::nullopt). Returns at once: a thread of its own talks to Discord, and tries again
    // now and then while Discord is not running.
    void show(const std::optional<DiscordActivity> &activity);

private:
    struct Link;
    std::vector<std::string> addresses_;
    std::optional<DiscordActivity> shown_;
    std::unique_ptr<Link> link_;
};

} // namespace mhf::launcher
