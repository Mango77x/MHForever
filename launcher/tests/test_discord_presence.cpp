// The game shown on Discord (native/discord_presence.cpp): what it says, and the talk with a stand-in for Discord's
// program at an address of its own. The real one is never called.

#include "discord_presence.hpp"
#include "json.hpp"

#include <chrono>
#include <cstdio>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace mhf::launcher;

static int failures = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);                                     \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

namespace {

// The other end: takes one connection, reads one message at a time, writes.
class StandIn {
public:
#if defined(_WIN32)
    StandIn() : address("\\\\.\\pipe\\mhf-test-discord-" + std::to_string(GetCurrentProcessId())) {
        pipe_ = CreateNamedPipeA(address.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, nullptr);
    }
    ~StandIn() { CloseHandle(pipe_); }
    bool accept() { return ConnectNamedPipe(pipe_, nullptr) != 0 || GetLastError() == ERROR_PIPE_CONNECTED; }
    void hang_up() { DisconnectNamedPipe(pipe_); }
    bool write(const std::string &s) {
        DWORD n = 0;
        return WriteFile(pipe_, s.data(), static_cast<DWORD>(s.size()), &n, nullptr) != 0;
    }

private:
    bool read(std::string &into) {
        char b[4096];
        DWORD n = 0;
        if (ReadFile(pipe_, b, sizeof b, &n, nullptr) == 0 || n == 0) return false;
        into.append(b, n);
        return true;
    }
    HANDLE pipe_;
#else
    StandIn() : address("/tmp/mhf-test-discord-" + std::to_string(getpid())) {
        ::unlink(address.c_str());
        listener_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un where{};
        where.sun_family = AF_UNIX;
        std::strncpy(where.sun_path, address.c_str(), sizeof(where.sun_path) - 1);
        if (::bind(listener_, reinterpret_cast<const sockaddr *>(&where), sizeof where) != 0 || ::listen(listener_, 1) != 0) std::perror("stand-in");
    }
    ~StandIn() {
        hang_up();
        ::close(listener_);
        ::unlink(address.c_str());
    }
    bool accept() {
        pollfd p{listener_, POLLIN, 0};
        if (::poll(&p, 1, 20000) <= 0) return false;
        peer_ = ::accept(listener_, nullptr, nullptr);
        return peer_ >= 0;
    }
    void hang_up() {
        if (peer_ >= 0) ::close(peer_);
        peer_ = -1;
    }
    bool write(const std::string &s) { return ::send(peer_, s.data(), s.size(), 0) == static_cast<ssize_t>(s.size()); }

private:
    bool read(std::string &into) {
        char b[4096];
        const ssize_t n = ::recv(peer_, b, sizeof b, 0);
        if (n <= 0) return false;
        into.append(b, static_cast<std::size_t>(n));
        return true;
    }
    int listener_ = -1, peer_ = -1;
#endif

public:
    const std::string address;
    // The next message; std::nullopt once the launcher has hung up.
    std::optional<DiscordMessage> next() {
        bool broken = false;
        while (true) {
            if (auto m = take_discord_message(received_, broken)) return m;
            if (broken || !read(received_)) return std::nullopt;
        }
    }

private:
    std::string received_;
};

void test_words() {
    const DiscordActivity fu = discord_activity("mhfu", "Freedom Unite", "");
    CHECK(fu.details == "MH: Freedom Unite" && fu.state.empty() && fu.image == "freedom_unite");
    CHECK(discord_activity("mhfu", "Freedom Unite", "FUComplete").state == "FUComplete");
    CHECK(discord_activity("mhf1", "Freedom", "Freedom DX (Japan, English)").state == "Freedom DX");
    CHECK(discord_activity("mhp3", "Portable 3rd", "HD Ver. (English patch)").state == "HD Ver.");
    CHECK(discord_activity("mhp3", "Portable 3rd", "English patch").state.empty());
    CHECK(discord_activity("mhdos", "Dos", "").image == "dos" && discord_activity("mh4u", "4 Ultimate", "").image == "4_ultimate");
    CHECK(discord_activity("another", "Another", "").image == "logo"); // a game without a picture yet

    DiscordActivity a = discord_activity("mhfu", "Freedom Unite", "FUComplete");
    a.since = 1798232231;
    const std::string text = discord_command(a, 4321, 1);
    CHECK(text.find("1798232231") != std::string::npos); // whole, not 1.79823e+09
    const auto json = Json::parse(text);
    CHECK(json.has_value());
    if (!json) return;
    CHECK((*json)["cmd"].as_string() == "SET_ACTIVITY" && (*json)["args"]["pid"].as_number() == 4321);
    const Json &shown = (*json)["args"]["activity"];
    CHECK(shown["details"].as_string() == "MH: Freedom Unite" && shown["state"].as_string() == "FUComplete");
    CHECK(shown["assets"]["large_image"].as_string() == "freedom_unite" && shown["assets"]["small_image"].as_string() == "logo");
    CHECK(!Json::parse(discord_command(fu, 1, 1))->operator[]("args")["activity"].has("state")); // Discord refuses an empty one
}

void test_frames() {
    bool broken = false;
    std::string in = discord_frame(DiscordOp::frame, "{}") + discord_frame(DiscordOp::ping, "abc");
    CHECK(in.substr(0, 10) == std::string("\1\0\0\0\2\0\0\0{}", 10));
    const std::string last = in.substr(in.size() - 1);
    in.pop_back();
    const auto first = take_discord_message(in, broken);
    CHECK(first && first->op == DiscordOp::frame && first->json == "{}");
    CHECK(!take_discord_message(in, broken) && !broken); // the rest has not arrived
    in += last;
    const auto second = take_discord_message(in, broken);
    CHECK(second && second->op == DiscordOp::ping && second->json == "abc" && in.empty());
    in = std::string("\1\0\0\0\xff\xff\xff\x7f", 8);
    CHECK(!take_discord_message(in, broken) && broken);
}

void test_talk() {
    StandIn discord;
    DiscordPresence presence({"mhf-test-no-such-address", discord.address});
    DiscordActivity a = discord_activity("mhdos", "Dos", "");
    a.since = 1000;
    presence.show(a);
    CHECK(discord.accept());
    const auto hello = discord.next();
    CHECK(hello && hello->op == DiscordOp::handshake && Json::parse(hello->json)->operator[]("client_id").as_string() == "1586122663515136102");
    CHECK(discord.write(discord_frame(DiscordOp::frame, R"({"cmd":"DISPATCH","evt":"READY"})")));
    const auto command = discord.next();
#if defined(_WIN32)
    const auto process = static_cast<std::int64_t>(GetCurrentProcessId());
#else
    const auto process = static_cast<std::int64_t>(getpid());
#endif
    CHECK(command && command->op == DiscordOp::frame && command->json == discord_command(a, process, 1));
    CHECK(discord.write(discord_frame(DiscordOp::ping, "{\"n\":1}")));
    const auto pong = discord.next();
    CHECK(pong && pong->op == DiscordOp::pong && pong->json == "{\"n\":1}");
    const auto asked = std::chrono::steady_clock::now();
    presence.show(std::nullopt); // the game has ended: the launcher hangs up, at once
    CHECK(std::chrono::steady_clock::now() - asked < std::chrono::seconds(2));
    CHECK(!discord.next());
    discord.hang_up();
}

void test_no_discord() {
    const auto started = std::chrono::steady_clock::now();
    {
        DiscordPresence presence({"mhf-test-no-such-address"});
        presence.show(discord_activity("mhfu", "Freedom Unite", ""));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(2)); // the wait for the next try does not hold the launcher
}

} // namespace

int main() {
    test_words();
    test_frames();
    test_talk();
    test_no_discord();
    if (failures == 0) std::printf("discord presence: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
