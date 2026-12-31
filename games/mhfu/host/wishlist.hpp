#pragma once

// The wishlist in the game (docs/31-wishlist.md): reads what the hunter has (the pouch, the item box and the equipment box) for the
// launcher and for the card its key shows. It only reads the game's memory. The list is the loaded hunter's own when there is one,
// else the one every hunter shares.

#include "host/wishlist.hpp"
#include "mhf/psp/runtime.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace mhf::mhfu {

// What the hunter has; std::nullopt while no hunter is loaded, or where the release is not mapped.
[[nodiscard]] std::optional<host::Owned> read_owned(psp::Runtime &rt);

class Wishlist {
public:
    explicit Wishlist(std::filesystem::path folder) : folder_(std::move(folder)) {}

    // From the host poll: a few times a second it reads the list and the hunter's things again, and writes what changed.
    // True when what is to be shown may have changed.
    bool refresh(psp::Runtime &rt);

    [[nodiscard]] const host::Wanted &wanted() const { return wanted_; }
    // Whose list that is; empty for the shared one.
    [[nodiscard]] const std::string &owner() const { return owner_; }
    [[nodiscard]] const std::optional<host::Owned> &owned() const { return owned_; }

private:
    bool read_wanted();
    void write_owned();

    std::filesystem::path folder_;
    std::string hunter_, owner_; // the hunter last loaded; the one wanted_ belongs to
    std::filesystem::path wanted_path_;
    host::Wanted wanted_;
    std::optional<host::Owned> owned_;
    std::filesystem::file_time_type wanted_time_{};
    std::uint64_t next_us_{};
    bool unwritten_{}, failed_{};
};

} // namespace mhf::mhfu
