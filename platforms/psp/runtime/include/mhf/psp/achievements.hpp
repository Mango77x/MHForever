#pragma once

// RetroAchievements for a PSP game (core/achievements, docs/21-retroachievements.md): the PSP's memory as
// RetroAchievements numbers it (address 0 = 0x08000000: kernel RAM, then user RAM at 0x00800000, the same layout as the
// runtime's guest memory) and the disc's RetroAchievements hash, read from the player's own image.

#include "achievements/achievements.hpp"
#include "mhf/psp/runtime.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace mhf::psp {

// The RetroAchievements hash of a disc image (MD5 of PSP_GAME/PARAM.SFO followed by PSP_GAME/SYSDIR/EBOOT.BIN, as they
// are on the disc). Empty when the image cannot be read.
std::string achievements_disc_hash(const std::filesystem::path &disc_image);

// Copies RetroAchievements memory into `buffer` (what rcheevos' read_memory asks): 0 outside RAM.
std::uint32_t achievements_read(Runtime &rt, std::uint32_t address, std::uint8_t *buffer, std::uint32_t size);

// Starts RetroAchievements when the launcher signed the player in: the user name and the token come from the environment
// (MHF_RA_USER, MHF_RA_TOKEN; cleared once read, so nothing the game starts inherits them), MHF_RA_HOST names another
// server for local checks. Installs the runtime's frame hook. Returns nothing (and does nothing) when the player is not
// signed in or the image cannot be read. `notify` gets the notices from any thread.
// Notices in the log only (headless runs, or a window that did not open): one line per card, no progress.
std::function<void(achievements::Notice)> achievement_log_notices();

std::unique_ptr<achievements::Session> start_achievements(Runtime &rt, const std::filesystem::path &disc_image,
                                                          std::function<void(achievements::Notice)> notify);

} // namespace mhf::psp
