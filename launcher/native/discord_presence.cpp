#include "discord_presence.hpp"

#include "json.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__ANDROID__)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace mhf::launcher {
namespace {

using namespace std::chrono_literals;

constexpr const char *kApplicationId = "1586122663515136102"; // MHForever's application on Discord: public, not a secret
constexpr std::size_t kLongestMessage = 64 * 1024;
constexpr std::chrono::milliseconds kRetry = 15s, kLook = 250ms, kAnswerTime = 5s;

void append_u32(std::string &out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(v >> (8 * i) & 0xFF));
}

std::uint32_t read_u32(const std::string &in, std::size_t at) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[at + i])) << (8 * i);
    return v;
}

std::int64_t own_process_id() {
#if defined(_WIN32)
    return static_cast<std::int64_t>(GetCurrentProcessId());
#elif defined(__ANDROID__)
    return 0;
#else
    return static_cast<std::int64_t>(getpid());
#endif
}

// The connection to Discord's program: a named pipe on Windows, a Unix socket elsewhere. Neither call waits.
class Connection {
public:
    Connection() = default;
    ~Connection() { close(); }
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

#if defined(_WIN32)
    bool open(const std::string &address) {
        close();
        pipe_ = CreateFileA(address.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        return pipe_ != INVALID_HANDLE_VALUE;
    }
    void close() {
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    bool send(const std::string &data) {
        DWORD written = 0;
        return WriteFile(pipe_, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) != 0 && written == data.size();
    }
    // What has arrived is added to `received`; false once the other side has closed.
    bool receive(std::string &received) {
        while (true) {
            DWORD waiting = 0;
            if (PeekNamedPipe(pipe_, nullptr, 0, nullptr, &waiting, nullptr) == 0) return false;
            if (waiting == 0) return true;
            std::array<char, 4096> buffer{};
            DWORD read = 0;
            if (ReadFile(pipe_, buffer.data(), std::min(waiting, static_cast<DWORD>(buffer.size())), &read, nullptr) == 0 || read == 0) return false;
            received.append(buffer.data(), read);
        }
    }

private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
#elif defined(__ANDROID__)
    bool open(const std::string &) { return false; }
    void close() {}
    bool send(const std::string &) { return false; }
    bool receive(std::string &) { return false; }
#else
    bool open(const std::string &address) {
        close();
        sockaddr_un where{};
        where.sun_family = AF_UNIX;
        if (address.size() >= sizeof(where.sun_path)) return false;
        std::memcpy(where.sun_path, address.c_str(), address.size() + 1);
        socket_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (socket_ < 0) return false;
        ::fcntl(socket_, F_SETFD, FD_CLOEXEC); // the game must not inherit it
#if defined(__APPLE__)
        const int on = 1;
        ::setsockopt(socket_, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        if (::connect(socket_, reinterpret_cast<const sockaddr *>(&where), sizeof where) != 0) {
            close();
            return false;
        }
        ::fcntl(socket_, F_SETFL, ::fcntl(socket_, F_GETFL) | O_NONBLOCK);
        return true;
    }
    void close() {
        if (socket_ >= 0) ::close(socket_);
        socket_ = -1;
    }
    bool send(const std::string &data) {
#if defined(MSG_NOSIGNAL)
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        return ::send(socket_, data.data(), data.size(), flags) == static_cast<ssize_t>(data.size()); // far below the socket's buffer
    }
    bool receive(std::string &received) {
        while (true) {
            std::array<char, 4096> buffer{};
            const ssize_t read = ::recv(socket_, buffer.data(), buffer.size(), 0);
            if (read > 0) {
                received.append(buffer.data(), static_cast<std::size_t>(read));
                continue;
            }
            return read < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
        }
    }

private:
    int socket_ = -1;
#endif
};

} // namespace

DiscordActivity discord_activity(std::string_view game, std::string_view title, std::string_view edition_name) {
    static constexpr std::pair<std::string_view, const char *> kImages[] = {
        {"mhf1", "freedom"}, {"mhf2", "freedom_2"}, {"mhfu", "freedom_unite"}, {"mhp3", "portable_3rd"}, {"mhdos", "dos"}, {"mh4u", "4_ultimate"}, {"mh3u", "3_ultimate"}, {"mh3u_wiiu", "3_ultimate"},
    };
    DiscordActivity out;
    out.details = "MH: " + std::string(title);
    out.image = "logo";
    for (const auto &[module, image] : kImages) {
        if (module == game) out.image = image;
    }
    // "HD Ver. (Japan)" is "HD Ver.": the region is of no interest there, nor is the language of a translation.
    const std::string_view edition = edition_name.substr(0, edition_name.find(" ("));
    if (edition != "English patch") out.state = edition;
    return out;
}

std::string discord_frame(DiscordOp op, std::string_view json) {
    std::string out;
    out.reserve(8 + json.size());
    append_u32(out, static_cast<std::uint32_t>(op));
    append_u32(out, static_cast<std::uint32_t>(json.size()));
    out += json;
    return out;
}

std::optional<DiscordMessage> take_discord_message(std::string &received, bool &broken) {
    broken = false;
    if (received.size() < 8) return std::nullopt;
    const std::uint32_t op = read_u32(received, 0), length = read_u32(received, 4);
    if (op > static_cast<std::uint32_t>(DiscordOp::pong) || length > kLongestMessage) {
        broken = true;
        return std::nullopt;
    }
    if (received.size() < 8 + static_cast<std::size_t>(length)) return std::nullopt;
    DiscordMessage out{static_cast<DiscordOp>(op), received.substr(8, length)};
    received.erase(0, 8 + static_cast<std::size_t>(length));
    return out;
}

std::string discord_command(const DiscordActivity &activity, std::int64_t process_id, int nonce) {
    Json shown;
    shown["details"] = activity.details;
    if (!activity.state.empty()) shown["state"] = activity.state;
    shown["assets"]["large_image"] = activity.image;
    shown["assets"]["large_text"] = activity.details;
    if (activity.image != "logo") {
        shown["assets"]["small_image"] = "logo";
        shown["assets"]["small_text"] = "MHForever";
    }
    if (activity.since > 0) shown["timestamps"]["start"] = activity.since;
    Json command;
    command["cmd"] = "SET_ACTIVITY";
    command["args"]["pid"] = process_id;
    command["args"]["activity"] = shown;
    command["nonce"] = std::to_string(nonce);
    return command.dump();
}

std::vector<std::string> discord_addresses() {
    std::vector<std::string> out;
#if defined(_WIN32)
    for (int i = 0; i < 10; ++i) out.push_back("\\\\.\\pipe\\discord-ipc-" + std::to_string(i));
#elif !defined(__ANDROID__)
    // The folder of the session's sockets; Discord's Flatpak (the Steam Deck's) and Snap keep theirs in folders inside it.
    std::vector<std::string> folders;
    for (const char *name : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
        if (const char *value = std::getenv(name); value != nullptr && *value != '\0') folders.emplace_back(value);
    }
    folders.emplace_back("/tmp");
    for (std::string folder : folders) {
        while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
        for (const char *inside : {"", "/app/com.discordapp.Discord", "/app/dev.vencord.Vesktop", "/snap.discord"}) {
            for (int i = 0; i < 10; ++i) {
                std::string address = folder + inside + "/discord-ipc-" + std::to_string(i);
                if (std::find(out.begin(), out.end(), address) == out.end()) out.push_back(std::move(address));
            }
        }
    }
#endif
    return out;
}

struct DiscordPresence::Link {
    std::vector<std::string> addresses;
    DiscordActivity activity;
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;
    std::thread thread;

    Link(std::vector<std::string> where, DiscordActivity what) : addresses(std::move(where)), activity(std::move(what)) {
        thread = std::thread([this] {
            while (!wait(0ms)) {
                for (const std::string &address : addresses) {
                    Connection discord;
                    if (discord.open(address) && talk(discord)) break;
                }
                if (wait(kRetry)) return;
            }
        });
    }
    ~Link() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        thread.join();
    }

    // True once the presence is to end.
    bool wait(std::chrono::milliseconds time) {
        std::unique_lock lock(mutex);
        return wake.wait_for(lock, time, [this] { return stopping; });
    }

    // Says who is calling, then what is played, and stays until either side ends it. False when it is not Discord.
    bool talk(Connection &discord) {
        Json hello;
        hello["v"] = 1;
        hello["client_id"] = kApplicationId;
        if (!discord.send(discord_frame(DiscordOp::handshake, hello.dump()))) return false;
        const auto called = std::chrono::steady_clock::now();
        std::string received;
        bool ready = false, broken = false;
        while (!wait(kLook)) {
            const bool open = discord.receive(received);
            while (const auto message = take_discord_message(received, broken)) {
                if (message->op == DiscordOp::close) return ready;
                if (message->op == DiscordOp::ping && !discord.send(discord_frame(DiscordOp::pong, message->json))) return ready;
                if (message->op != DiscordOp::frame || ready) continue;
                const auto answer = Json::parse(message->json);
                if (!answer || (*answer)["evt"].as_string() != "READY") continue;
                ready = true;
                if (!discord.send(discord_frame(DiscordOp::frame, discord_command(activity, own_process_id(), 1)))) return true;
            }
            if (!open || broken) return ready;
            if (!ready && std::chrono::steady_clock::now() - called > kAnswerTime) return false;
        }
        return true;
    }
};

DiscordPresence::DiscordPresence(std::vector<std::string> addresses) : addresses_(std::move(addresses)) {}
DiscordPresence::~DiscordPresence() = default;

void DiscordPresence::show(const std::optional<DiscordActivity> &activity) {
    if (activity == shown_) return;
    shown_ = activity;
    link_.reset();
    if (activity && !addresses_.empty()) link_ = std::make_unique<Link>(addresses_, *activity);
}

} // namespace mhf::launcher
