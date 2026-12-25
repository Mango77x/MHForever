#pragma once

// The PlayStation 2 games' in-game menu (host/game_menu.hpp): the game's own settings, the volume, the picture and the
// bindings.

#include "host/game_menu.hpp"
#include "player.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace mhf::ps2 {

inline constexpr int kMaxScale = 10;
inline constexpr int kFpsStep = 30, kMaxFps = 180; // whole multiples of the games' own 30

struct PlaySettings {
    int scale = 4;          // what is drawn, times the console's resolution
    int fps = kFpsStep;     // pictures a second; above 30, the ones in between are made
    int texture_filter = 0; // 0 as the game asks, 1 linear, 2 nearest
    bool fullscreen = false;
    bool widescreen = false;
    int volume = 100;
    std::vector<GameOption> options; // the game's, with their values
};

class PlayMenu : public host::GameMenu {
public:
    // `widescreen`: the game can show a wider view, so the setting is there.
    PlayMenu(const std::filesystem::path& fonts, const std::string& name, bool widescreen) : GameMenu(fonts, name), widescreen_(widescreen) {}

    void open(const PlaySettings& settings);
    // Whatever the player changes goes into `settings` at once.
    Outcome step(host::SdlHost& host, const std::vector<host::KeyEvent>& keys, PlaySettings& settings);

private:
    [[nodiscard]] std::vector<Item> game_rows() const override;
    [[nodiscard]] std::vector<overlay::MenuTab> sections() const override;
    void changed(int id, int value) override;
    [[nodiscard]] bool reserved_key(const std::string& name) const override;
    [[nodiscard]] host::PadBindings default_pad() const override;
    [[nodiscard]] std::vector<host::ActionMenu::Camera> camera() const override;
    void set_camera(host::ActionMenu::CameraChoice choice) override;
    [[nodiscard]] bool option_shown(const GameOption& option) const;
    [[nodiscard]] Item option_row(std::size_t index) const;

    PlaySettings settings_;
    bool widescreen_;
};

// The console has two buttons on each shoulder, so the triggers are L2 and R2 unless the player gave them something else:
// the bindings shared by every game, where a trigger also stands for its shoulder, are taken without it.
[[nodiscard]] host::PadBindings console_pad(host::PadBindings pad);

} // namespace mhf::ps2
