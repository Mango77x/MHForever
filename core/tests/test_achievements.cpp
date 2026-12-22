// RetroAchievements session (core/achievements) against a fake server: casual mode only (h=0 on every request, never
// hardcore), the token used and never a password, the unlock found in memory, the notices, an unknown copy and a refused
// token. No network.

#include "achievements/account.hpp"
#include "achievements/achievements.hpp"
#include "achievements/sounds.hpp"

#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace mhf::achievements;

namespace {

const char *kLogin = "{\"Success\":true,\"User\":\"TestHunter\",\"AvatarUrl\":\"http://server/UserPic/TestHunter.png\","
                     "\"Token\":\"TOKEN123\",\"Score\":760,\"SoftcoreScore\":10,\"Messages\":0}";
const char *kBadToken = "{\"Success\":false,\"Error\":\"Invalid user/token combination.\",\"Code\":\"invalid_credentials\","
                        "\"Status\":401}";
// One set: the byte at RetroAchievements address 0x10 becomes 5; one unlocked before; the byte at 0x14 counts up to 4
// (a measured achievement, with progress).
const char *kSet = "{\"Success\":true,\"GameId\":3732,\"Title\":\"Sample Hunt\",\"ConsoleId\":41,"
                   "\"ImageIconUrl\":\"http://server/Images/000001.png\",\"RichPresenceGameId\":3732,\"RichPresencePatch\":\"\","
                   "\"Sets\":[{\"AchievementSetId\":1,\"GameId\":3732,\"Title\":null,\"Type\":\"core\","
                   "\"ImageIconUrl\":\"http://server/Images/000001.png\",\"Achievements\":["
                   "{\"ID\":101,\"Title\":\"First Hunt\",\"Description\":\"The byte becomes five\",\"Flags\":3,\"Points\":10,"
                   "\"MemAddr\":\"0xH0010=5\",\"Author\":\"Someone\",\"BadgeName\":\"00101\",\"Created\":1,\"Modified\":1},"
                   "{\"ID\":102,\"Title\":\"Already Done\",\"Description\":\"Unlocked before\",\"Flags\":3,\"Points\":5,"
                   "\"MemAddr\":\"0xH0011=1\",\"Author\":\"Someone\",\"BadgeName\":\"00102\",\"Created\":1,\"Modified\":1},"
                   "{\"ID\":101000001,\"Title\":\"Warning: Unknown Emulator\",\"Description\":\"Hardcore unlocks cannot be earned using this emulator.\","
                   "\"Flags\":3,\"Points\":0,\"MemAddr\":\"1=1.1.\",\"Author\":\"\",\"BadgeName\":\"00000\",\"Created\":1,\"Modified\":1},"
                   "{\"ID\":103,\"Title\":\"Four Carves\",\"Description\":\"Count to four\",\"Flags\":3,\"Points\":5,"
                   "\"MemAddr\":\"M:0xH0014=4\",\"Author\":\"Someone\",\"BadgeName\":\"00103\",\"Created\":1,\"Modified\":1}],"
                   "\"Leaderboards\":[{\"ID\":7,\"Title\":\"Fastest\",\"Description\":\"\",\"Mem\":\"STA:0xH0012=1::CAN:0=1::SUB:0xH0012=2::VAL:0xH0013\","
                   "\"Format\":\"VALUE\"}]},"
                   // A bonus subset, loaded with the core set (its own RetroAchievements game, 44728).
                   "{\"AchievementSetId\":2,\"GameId\":44728,\"Title\":\"Guild Master\",\"Type\":\"bonus\","
                   "\"ImageIconUrl\":\"http://server/Images/000002.png\",\"Achievements\":["
                   "{\"ID\":201,\"Title\":\"Guild Test\",\"Description\":\"The byte at 0x16 becomes one\",\"Flags\":3,"
                   "\"Points\":25,\"MemAddr\":\"0xH0016=1\",\"Author\":\"Someone\",\"BadgeName\":\"00201\",\"Created\":1,"
                   "\"Modified\":1}],\"Leaderboards\":[]}]}";
const char *kUnknown = "{\"Success\":false,\"Error\":\"Unknown game\",\"Code\":\"not_found\",\"Status\":404}";
const char *kSession = "{\"Success\":true,\"Unlocks\":[{\"ID\":102,\"When\":1234567890}],\"HardcoreUnlocks\":[]}";
const char *kUnlocks = "{\"Success\":true,\"UserUnlocks\":[102,101000001],\"GameID\":3732,\"HardcoreMode\":false}";
const char *kSubsetUnlocks = "{\"Success\":true,\"UserUnlocks\":[201],\"GameID\":44728,\"HardcoreMode\":false}";
const char *kAward = "{\"Success\":true,\"Score\":0,\"SoftcoreScore\":20,\"AchievementID\":101,\"AchievementsRemaining\":0}";

struct FakeServer {
    bool bad_token = false;
    bool bad_password = false;
    bool unknown_game = false;
    std::mutex mutex;
    std::vector<HttpRequest> requests;

    HttpTransport transport() {
        return [this](const HttpRequest &r, HttpCallback done) {
            {
                std::lock_guard lock(mutex);
                requests.push_back(r);
            }
            std::string body = "{\"Success\":true}";
            int status = 200;
            const std::string &p = r.post_data;
            const bool refused = bad_token || (bad_password && p.find("&p=") != std::string::npos);
            if (p.find("r=login2") != std::string::npos) body = refused ? kBadToken : kLogin, status = refused ? 401 : 200;
            else if (p.find("r=unlocks") != std::string::npos) body = p.find("g=44728") != std::string::npos ? kSubsetUnlocks : kUnlocks;
            else if (p.find("r=achievementsets") != std::string::npos) body = unknown_game ? kUnknown : kSet, status = unknown_game ? 404 : 200;
            else if (p.find("r=startsession") != std::string::npos) body = kSession;
            else if (p.find("r=awardachievement") != std::string::npos) {
                body = kAward; // answered for the achievement asked (the subset's is the last of its set)
                if (p.find("a=201") != std::string::npos) body.replace(body.find("101"), 3, "201");
            }
            else if (r.post_data.empty()) body.clear(), status = 404; // a badge: none here, the notice comes without it
            // Answered on another thread, as the system transport does.
            std::thread([done, status, body] { done(HttpResponse{status, body}); }).detach();
        };
    }
    std::vector<HttpRequest> seen() {
        std::lock_guard lock(mutex);
        return requests;
    }
};

struct Notices {
    std::mutex mutex;
    std::vector<Notice> list;
    void add(Notice n) {
        std::lock_guard lock(mutex);
        list.push_back(std::move(n));
    }
    bool has(Notice::Kind kind) {
        std::lock_guard lock(mutex);
        for (const auto &n : list) {
            if (n.kind == kind) return true;
        }
        return false;
    }
    bool has_title(const std::string &title) {
        std::lock_guard lock(mutex);
        for (const auto &n : list) {
            if (n.title == title) return true;
        }
        return false;
    }
    Notice by_title(const std::string &title) {
        std::lock_guard lock(mutex);
        for (const auto &n : list) {
            if (n.title == title) return n;
        }
        return {};
    }
    Notice get(Notice::Kind kind) {
        std::lock_guard lock(mutex);
        for (const auto &n : list) {
            if (n.kind == kind) return n;
        }
        return {};
    }
};

template <typename Pred> bool wait_for(Pred pred, Session *session = nullptr) {
    for (int i = 0; i < 400; ++i) {
        if (pred()) return true;
        if (session) session->idle();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

Options options(FakeServer &server, Notices &notices, std::vector<std::uint8_t> &memory) {
    Options o;
    o.username = "TestHunter";
    o.token = "TOKEN123";
    o.version = "1.2.3";
    o.game_hash = "0123456789abcdef0123456789abcdef";
    o.http = server.transport();
    o.notify = [&notices](Notice n) { notices.add(std::move(n)); };
    o.read_memory = [&memory](std::uint32_t address, std::uint8_t *buffer, std::uint32_t size) -> std::uint32_t {
        if (address >= memory.size()) return 0;
        const std::uint32_t n = std::min<std::uint32_t>(size, static_cast<std::uint32_t>(memory.size() - address));
        std::memcpy(buffer, memory.data() + address, n);
        return n;
    };
    return o;
}

} // namespace

// A fake server that lives until the program ends: answers still on their way when a block ends may send one more
// request to it. Kept from a global, so that LeakSanitizer sees it as reachable rather than leaked.
FakeServer &kept_server() {
    static auto *servers = new std::vector<std::unique_ptr<FakeServer>>;
    return *servers->emplace_back(std::make_unique<FakeServer>());
}

int main() {
    // The chimes: stereo at 44.1 kHz, about as long as said, loud enough to hear over the game but with room left, and
    // silent at the end (no click).
    for (const auto &[sound, seconds] : {std::pair{unlock_sound(), 0.9}, std::pair{completion_sound(), 2.0}}) {
        MHF_CHECK(sound.size() == static_cast<std::size_t>(seconds * 44100) * 2);
        int peak = 0;
        for (const std::int16_t v : sound) peak = std::max(peak, std::abs(static_cast<int>(v)));
        MHF_CHECK(peak > 6000 && peak < 20000);
        MHF_CHECK(std::abs(static_cast<int>(sound[sound.size() - 1])) < 50 && std::abs(static_cast<int>(sound[sound.size() - 2])) < 50);
    }
    // The disc hash is MD5 of PARAM.SFO followed by EBOOT.BIN: MD5("abc").
    MHF_CHECK(psp_disc_hash({'a'}, {'b', 'c'}) == "900150983cd24fb0d6963f7d28e17f72");
    MHF_CHECK(ps2_disc_hash("a", {'b', 'c'}) == "900150983cd24fb0d6963f7d28e17f72");
    // The User-Agent RetroAchievements parses: our name, our version, the OS in parentheses, no "/" in the name.
    const std::string base = base_user_agent("0.18.0");
    MHF_CHECK(base.rfind("MHForever/0.18.0 (", 0) == 0 && base.back() == ')');

    {
        // Never freed (kept_server): answers still on their way when a block ends may send one more request to it.
        FakeServer &server = kept_server();
        Notices notices;
        std::vector<std::uint8_t> memory(0x100, 0);
        Session session(options(server, notices, memory));
        MHF_CHECK(!session.hardcore());
        MHF_CHECK(session.user_agent().rfind("MHForever/1.2.3 (", 0) == 0);
        MHF_CHECK(session.user_agent().find("rcheevos/") != std::string::npos);

        MHF_CHECK(wait_for([&] { return session.active(); }, &session));
        MHF_CHECK(wait_for([&] { return notices.has(Notice::Kind::game_ready); }));
        const Notice ready = notices.get(Notice::Kind::game_ready);
        MHF_CHECK(ready.title == "Sample Hunt");
        MHF_CHECK(ready.detail == "1 of 3 achievements unlocked \xC2\xB7 5 of 20 points."); // the core set's
        MHF_CHECK(ready.eyebrow.find("1 subset") != std::string::npos);

        for (int i = 0; i < 3; ++i) session.do_frame(); // false first: the achievement becomes active
        memory[0x10] = 5;
        memory[0x12] = 1; // would start the leaderboard: never in casual mode
        session.do_frame();
        memory[0x12] = 2;
        session.do_frame();
        MHF_CHECK(wait_for([&] { return notices.has(Notice::Kind::unlocked); }, &session));
        const Notice unlocked = notices.get(Notice::Kind::unlocked);
        MHF_CHECK(unlocked.title == "First Hunt");
        MHF_CHECK(unlocked.detail == "The byte becomes five");
        MHF_CHECK(unlocked.eyebrow.find("10 points") != std::string::npos);
        // Progress: the measured value moves, a progress notice with rcheevos' text ("1/4", then "2/4").
        memory[0x14] = 1;
        session.do_frame();
        memory[0x14] = 2;
        session.do_frame();
        MHF_CHECK(wait_for([&] { return notices.has(Notice::Kind::progress); }, &session));
        const Notice progress = notices.get(Notice::Kind::progress);
        MHF_CHECK(progress.title == "Four Carves");
        MHF_CHECK(progress.detail == "1/4" || progress.detail == "2/4");
        MHF_CHECK(wait_for([&] {
            for (const auto &r : server.seen()) {
                if (r.post_data.find("r=awardachievement") != std::string::npos) return true;
            }
            return false;
        }, &session));

        // The subset's achievement unlocks like the others, its card naming the subset; then the subset is complete.
        memory[0x16] = 1;
        session.do_frame();
        MHF_CHECK(wait_for([&] { return notices.has_title("Guild Test"); }, &session));
        MHF_CHECK(notices.by_title("Guild Test").eyebrow.find("Guild Master") != std::string::npos);
        MHF_CHECK(notices.by_title("Guild Test").eyebrow.find("25 points") != std::string::npos);
        // rcheevos raises the completion at the frame after the award's answer (the game runs a frame each 1/30 s).
        MHF_CHECK(wait_for([&] { session.do_frame(); return notices.has_title("Guild Master"); }, &session));
        MHF_CHECK(notices.by_title("Guild Master").eyebrow.find("Subset completed") == 0);
        MHF_CHECK(notices.by_title("Guild Master").eyebrow.find("1 achievement, 25 points") != std::string::npos);

        bool login_with_token = false, award = false, any_password = false, any_hardcore = false, any_leaderboard = false;
        for (const auto &r : server.seen()) {
            const std::string &p = r.post_data;
            if (p.find("r=login2") != std::string::npos && p.find("t=TOKEN123") != std::string::npos) login_with_token = true;
            if (p.find("&p=") != std::string::npos) any_password = true;
            if (p.find("&h=1") != std::string::npos) any_hardcore = true;
            if (p.find("r=submitlbentry") != std::string::npos) any_leaderboard = true;
            if (p.find("r=awardachievement") != std::string::npos && p.find("a=101") != std::string::npos &&
                p.find("h=0") != std::string::npos)
                award = true;
        }
        MHF_CHECK(login_with_token);
        MHF_CHECK(award);
        MHF_CHECK(!any_password);
        MHF_CHECK(!any_hardcore);
        MHF_CHECK(!any_leaderboard);
        MHF_CHECK(!session.hardcore());
    }

    { // A copy RetroAchievements does not know: a notice, and nothing is checked.
        // Never freed (kept_server): answers still on their way when a block ends may send one more request to it.
        FakeServer &server = kept_server();
        server.unknown_game = true;
        Notices notices;
        std::vector<std::uint8_t> memory(0x100, 0);
        Session session(options(server, notices, memory));
        MHF_CHECK(wait_for([&] { return notices.has(Notice::Kind::game_unknown); }, &session));
        MHF_CHECK(!session.active());
    }

    { // A token the server refuses: sign in again in the launcher.
        // Never freed (kept_server): answers still on their way when a block ends may send one more request to it.
        FakeServer &server = kept_server();
        server.bad_token = true;
        Notices notices;
        std::vector<std::uint8_t> memory(0x100, 0);
        Session session(options(server, notices, memory));
        MHF_CHECK(wait_for([&] { return notices.has(Notice::Kind::problem); }, &session));
        MHF_CHECK(notices.get(Notice::Kind::problem).detail.find("Sign in again") != std::string::npos);
        MHF_CHECK(!session.active());
    }

    { // Without a token nothing is sent.
        // Never freed (kept_server): answers still on their way when a block ends may send one more request to it.
        FakeServer &server = kept_server();
        Notices notices;
        std::vector<std::uint8_t> memory(0x100, 0);
        Options o = options(server, notices, memory);
        o.token.clear();
        Session session(std::move(o));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        MHF_CHECK(server.seen().empty());
    }

    { // The launcher's sign-in: the password once, for the token; nothing keeps the password.
        FakeServer &server = kept_server();
        const SignIn in = sign_in(server.transport(), "", "TestHunter", "hunter-password", "");
        MHF_CHECK(in.ok);
        MHF_CHECK(in.account.user == "TestHunter" && in.account.token == "TOKEN123" && in.account.points == 10);
        MHF_CHECK(in.account.points_hardcore == 760); // hardcore points earned elsewhere, kept apart
        MHF_CHECK(in.account.avatar_url == "http://server/UserPic/TestHunter.png");
        const auto seen = server.seen();
        MHF_CHECK(seen.size() == 1 && seen[0].post_data.find("p=hunter-password") != std::string::npos);
        MHF_CHECK(seen[0].url.find("hunter-password") == std::string::npos); // in the POST body, never the address

        // A saved token checked (and the points brought up to date): no password sent.
        const SignIn again = sign_in(server.transport(), "", "TestHunter", "", "TOKEN123");
        MHF_CHECK(again.ok && again.account.token == "TOKEN123");
        MHF_CHECK(server.seen().back().post_data.find("&p=") == std::string::npos);

        // The copy's achievements with the player's casual unlocks, the core set in order, no leaderboards.
        const GameAchievements game = game_achievements(server.transport(), "", in.account, "cfc5625956c606b5d0333033d28daffb");
        MHF_CHECK(game.ok);
        MHF_CHECK(game.game_id == 3732 && game.title == "Sample Hunt");
        MHF_CHECK(game.achievements.size() == 4);
        MHF_CHECK(game.sets.size() == 2);
        if (game.sets.size() == 2) {
            MHF_CHECK(game.sets[0].core && game.sets[0].title == "Sample Hunt" && game.sets[0].game_id == 3732);
            MHF_CHECK(!game.sets[1].core && game.sets[1].title == "Guild Master" && game.sets[1].game_id == 44728);
        }
        if (game.achievements.size() == 4) {
            MHF_CHECK(game.achievements[3].id == 201 && game.achievements[3].set == 1);
            MHF_CHECK(game.achievements[3].unlocked); // the subset's own unlocks, from its own game
            MHF_CHECK(game.achievements[0].set == 0);
            MHF_CHECK(game.achievements[0].title == "First Hunt" && !game.achievements[0].unlocked && game.achievements[0].points == 10);
            MHF_CHECK(game.achievements[1].id == 102 && game.achievements[1].unlocked);
            MHF_CHECK(!game.achievements[0].badge_url.empty() && !game.achievements[0].badge_locked_url.empty());
        }
        int unlock_requests = 0;
        bool unlocks_casual = true;
        for (const auto &r : server.seen()) {
            if (r.post_data.find("r=unlocks") == std::string::npos) continue;
            ++unlock_requests;
            unlocks_casual = unlocks_casual && r.post_data.find("h=0") != std::string::npos;
        }
        MHF_CHECK(unlock_requests == 2); // the core set's game and the subset's
        MHF_CHECK(unlocks_casual);
    }

    { // A wrong password: refused, said plainly.
        FakeServer &server = kept_server();
        server.bad_password = true;
        const SignIn in = sign_in(server.transport(), "", "TestHunter", "wrong", "");
        MHF_CHECK(!in.ok && in.refused);
        MHF_CHECK(in.error.find("did not accept") != std::string::npos);
        MHF_CHECK(in.account.token.empty());
    }

    { // A copy RetroAchievements does not know.
        FakeServer &server = kept_server();
        server.unknown_game = true;
        Account account;
        account.user = "TestHunter";
        account.token = "TOKEN123";
        const GameAchievements game = game_achievements(server.transport(), "", account, "00000000000000000000000000000000");
        MHF_CHECK(!game.ok && game.unknown_copy);
    }

    { // Nothing to send without a user name and a password or token.
        FakeServer &server = kept_server();
        MHF_CHECK(!sign_in(server.transport(), "", "", "x", "").ok);
        MHF_CHECK(!sign_in(server.transport(), "", "TestHunter", "", "").ok);
        MHF_CHECK(server.seen().empty());
    }

    // The launcher's User-Agent: the games' with rcheevos' clause.
    MHF_CHECK(launcher_user_agent("0.18.0").find("MHForever/0.18.0 (") == 0);
    MHF_CHECK(launcher_user_agent("0.18.0").find("rcheevos/12.5") != std::string::npos);

    return mhf::test::finish("test_achievements");
}
