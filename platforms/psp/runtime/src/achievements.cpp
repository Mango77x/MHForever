#include "mhf/psp/achievements.hpp"

#include "base/version.hpp"
#include "iso9660.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <span>
#include <string_view>

namespace mhf::psp {

namespace {

constexpr std::uint32_t kRamBase = 0x08000000u; // RetroAchievements address 0

std::string take_env(const char *name) {
    std::string out;
#if defined(_WIN32)
    char *v = nullptr;
    std::size_t n = 0;
    if (_dupenv_s(&v, &n, name) == 0 && v) {
        out = v;
        std::free(v);
        _putenv_s(name, "");
    }
#else
    if (const char *v = std::getenv(name)) {
        out = v;
        unsetenv(name);
    }
#endif
    return out;
}

} // namespace

std::string achievements_disc_hash(const std::filesystem::path &disc_image) {
    try {
        IsoImage iso(disc_image);
        const auto sfo = iso.find("/PSP_GAME/PARAM.SFO");
        const auto eboot = iso.find("/PSP_GAME/SYSDIR/EBOOT.BIN");
        if (!sfo || !eboot) return {};
        return achievements::psp_disc_hash(iso.read_file(*sfo, 0, sfo->size), iso.read_file(*eboot, 0, eboot->size));
    } catch (const std::exception &) {
        return {};
    }
}

std::uint32_t achievements_read(Runtime &rt, std::uint32_t address, std::uint8_t *buffer, std::uint32_t size) {
    const auto &memory = rt.memory();
    const std::uint32_t ram = memory.size(); // 32 MB (64 MB on a PSP with the extended RAM)
    if (address >= ram || size == 0) return 0;
    const std::uint32_t n = std::min(size, ram - address);
    memory.copy_out(kRamBase + address, std::span<std::uint8_t>(buffer, n));
    return n;
}

std::function<void(achievements::Notice)> achievement_log_notices() {
    return [](achievements::Notice n) {
        using Kind = achievements::Notice::Kind;
        if (n.kind == Kind::progress || n.kind == Kind::progress_done) return; // too frequent for the log
        std::fprintf(stderr, "[achievements] %s | %s | %s\n", n.eyebrow.c_str(), n.title.c_str(), n.detail.c_str());
    };
}

std::unique_ptr<achievements::Session> start_achievements(Runtime &rt, const std::filesystem::path &disc_image,
                                                          std::function<void(achievements::Notice)> notify) {
    achievements::Options o;
    o.username = take_env("MHF_RA_USER");
    o.token = take_env("MHF_RA_TOKEN");
    o.host = take_env("MHF_RA_HOST");
    if (o.username.empty() || o.token.empty() || disc_image.empty()) return nullptr;
    if (!rt.options().mods.empty()) { // the launcher does not sign in either: achievements are for the game as it is
        std::fprintf(stderr, "[achievements] paused while mods are on\n");
        return nullptr;
    }
    o.game_hash = achievements_disc_hash(disc_image);
    if (o.game_hash.empty()) {
        std::fprintf(stderr, "[achievements] the disc image cannot be read: achievements are off\n");
        return nullptr;
    }
    o.version = std::string(mhf::version());
    o.console = achievements::kConsolePsp;
    o.read_memory = [&rt](std::uint32_t address, std::uint8_t *buffer, std::uint32_t size) {
        return achievements_read(rt, address, buffer, size);
    };
    o.notify = std::move(notify);
    o.log = [](std::string_view line) { std::fprintf(stderr, "[achievements] %.*s\n", static_cast<int>(line.size()), line.data()); };
    auto session = std::make_unique<achievements::Session>(std::move(o));
    rt.set_frame_hook([s = session.get()] { s->do_frame(); });
    rt.set_pause_hook([s = session.get()] { s->idle(); });
    return session;
}

} // namespace mhf::psp
