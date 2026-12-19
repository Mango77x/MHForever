#pragma once

// Drawing with the game's own windows, font and icons (docs/06-mhfu-module.md, "Weapon tree"), for the screens the host
// adds to its menus: the weapon tree and the item sets. The host calls the game's routines from a hook, once a frame.

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

#include "mhf/psp/runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>

namespace mhf::mhfu {

inline constexpr bool kGameUiMapped = [] {
    namespace region = psp::generated::mhfu_region_data;
    return region::mh_cockpit && region::mh_font_ptr && region::mh_weapon_tree_fill && region::mh_weapon_tree_print &&
           region::mh_weapon_tree_box && region::mh_weapon_tree_item_icon && region::mh_weapon_tree_weapon_icon &&
           region::mh_weapon_tree_title_bar && region::mh_weapon_tree_frame && region::mh_weapon_tree_pages &&
           region::mh_confirm_button;
}();

class GameUi {
public:
    // The PSP's buttons. Cross confirms and Circle goes back in the West, the other way round in Japan.
    static constexpr std::uint32_t kSelect = 0x1, kStart = 0x8, kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80, kL = 0x100,
                                   kR = 0x200, kTriangle = 0x1000, kCircle = 0x2000, kCross = 0x4000, kSquare = 0x8000;
    static constexpr bool kCrossConfirms = psp::generated::mhfu_region_data::mh_confirm_button.value_or(kCross) == kCross;
    static constexpr std::uint32_t kConfirm = kCrossConfirms ? kCross : kCircle, kBack = kCrossConfirms ? kCircle : kCross;
    // Their icons in a printed text.
    static constexpr const char *kConfirmIcon = kCrossConfirms ? "~B01" : "~B00", *kBackIcon = kCrossConfirms ? "~B00" : "~B01";

    // The game's text colours.
    static constexpr std::uint8_t kWhite = 0, kElementGreen = 3, kYellow = 5, kGrey = 10, kRed = 19, kGreen = 20;

    static constexpr int kAdvance = 7, kSmallAdvance = 6; // a column of each size of the font
    static constexpr std::uint8_t kGlyph = 14, kSmallGlyph = 12;
    static constexpr int kIcon = 16, kRowH = 16;

    // `block`: kBlockBytes of guest memory for what the game's routines read through pointers, set up once.
    static constexpr std::uint32_t kBlockBytes = 0x100;
    static void set_up(psp::Runtime &rt, std::uint32_t block);

    GameUi(psp::Runtime &rt, const psp::Context &ctx, std::uint32_t block) : rt_(rt), m_(rt.memory()), ctx_(ctx), block_(block) {}

protected:
    // Draws over the game's menu, under its cards, between these two; false when there is nothing to draw on.
    bool begin_drawing();
    void end_drawing();

    // The game's calls take eight arguments in registers and a ninth on the stack.
    std::uint32_t call(std::uint32_t address, std::initializer_list<std::uint32_t> args);
    static std::uint32_t u(int v) { return static_cast<std::uint32_t>(v); }

    void fill(int x, int y, int w, int h, std::uint32_t rgb);
    void print(const std::string &s, int x, int y, std::uint8_t colour, std::uint8_t size = kGlyph);
    void print_right(const std::string &s, int right, int y, std::uint8_t colour) {
        print(s, right - static_cast<int>(s.size()) * kAdvance, y, colour);
    }
    void title(const std::string &s);
    void frame(int x, int y, int w, int h);
    void item_icon(std::uint16_t item, int x, int y);
    void piece_icon(std::uint32_t kind, std::uint16_t id, int x, int y, int size, bool dim);
    // The game's list window, with its title, its "1/11" and its bar on a row (-1: none). Rows start at `rows_y`.
    void list_window(int x, int y, int w, int h, int rows_y, const std::string &name, int bar, std::uint32_t page, std::uint32_t pages);
    void scroll_bar(int x, int y, int rows, std::size_t top, std::size_t count);
    // Moves `top` so that `cursor` is among the `rows` shown.
    static void keep_shown(std::size_t &top, std::size_t cursor, std::size_t rows, std::size_t count);

    psp::Runtime &rt_;
    psprecomp::GuestMemory &m_;
    const psp::Context &ctx_;
    std::uint32_t block_ = 0, hud_ = 0, printer_ = 0;

private:
    std::uint8_t layer_ = 0;
    std::array<std::uint8_t, 4> printer_state_{};
};

// At most `room` columns of UTF-8 text: a character of three bytes or more is two columns wide.
std::string cut_text(const std::string &s, int room);

} // namespace mhf::mhfu
