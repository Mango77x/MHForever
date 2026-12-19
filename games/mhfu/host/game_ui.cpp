#include "game_ui.hpp"

#include <algorithm>

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;

// The cockpit (the HUD and the menus' drawing) and the text printer.
constexpr std::uint32_t kHudLayer = 0x534;
constexpr std::uint32_t kPrinterGlyphW = 0x12C, kPrinterGlyphH = 0x12D, kPrinterColour = 0x12E, kPrinterLayer = 0x12F;
constexpr std::uint8_t kScreenLayer = 13, kTextLayer = 4; // over the game's menu, under its cards

constexpr std::uint32_t kBlockList = 0x00;   // the list window
constexpr std::uint32_t kBlockFormat = 0x40; // "%s"
constexpr std::uint32_t kBlockLine = 0x50;
constexpr std::size_t kLineBytes = 160;
static_assert(kBlockLine + kLineBytes <= GameUi::kBlockBytes);

constexpr int kTitleX = 220, kTitleW = 140, kTitleH = 24;
constexpr std::uint32_t kThumbColour = 0xE8E0D0, kTrackColour = 0x302C26;

} // namespace

void GameUi::set_up(psp::Runtime &rt, std::uint32_t block) {
    auto &m = rt.memory();
    for (std::uint32_t i = 0; i < kBlockBytes; ++i) m.store8(block + i, 0);
    m.store8(block + kBlockFormat, '%');
    m.store8(block + kBlockFormat + 1, 's');
}

bool GameUi::begin_drawing() {
    if constexpr (kGameUiMapped) {
        hud_ = m_.load32(*region::mh_cockpit);
        printer_ = m_.load32(*region::mh_font_ptr);
        if (!m_.contains(hud_, kHudLayer + 1) || !m_.contains(printer_, kPrinterLayer + 1)) return false;
        layer_ = m_.load8(hud_ + kHudLayer);
        for (std::uint32_t i = 0; i < printer_state_.size(); ++i) printer_state_[i] = m_.load8(printer_ + kPrinterGlyphW + i);
        m_.store8(hud_ + kHudLayer, kScreenLayer);
        m_.store8(printer_ + kPrinterLayer, kTextLayer);
        return true;
    }
    return false;
}

void GameUi::end_drawing() {
    m_.store8(hud_ + kHudLayer, layer_);
    for (std::uint32_t i = 0; i < printer_state_.size(); ++i) m_.store8(printer_ + kPrinterGlyphW + i, printer_state_[i]);
}

std::uint32_t GameUi::call(std::uint32_t address, std::initializer_list<std::uint32_t> args) {
    psp::Context c = ctx_;
    std::uint32_t k = 0;
    for (const std::uint32_t a : args) {
        if (k < 8) {
            c.gpr[4 + k] = a;
        } else {
            c.gpr[29] -= 16;
            m_.store32(c.gpr[29], a);
        }
        ++k;
    }
    for (; k < 8; ++k) c.gpr[4 + k] = 0;
    rt_.call(c, address);
    return c.gpr[2];
}

void GameUi::fill(int x, int y, int w, int h, std::uint32_t rgb) {
    if constexpr (kGameUiMapped) {
        if (w > 0 && h > 0) call(*region::mh_weapon_tree_fill, {hud_, u(x), u(y), u(w), u(h), rgb >> 16, (rgb >> 8) & 0xFF, rgb & 0xFF, 0xFF});
    }
}

// The print reads the game's codes: ~C05 a colour, ~B02 a button's icon.
void GameUi::print(const std::string &s, int x, int y, std::uint8_t colour, std::uint8_t size) {
    if constexpr (kGameUiMapped) {
        std::string line = s.substr(0, kLineBytes - 6);
        if (line.find("~C") != std::string::npos) line += "~C00";
        for (std::uint32_t i = 0; i <= line.size(); ++i)
            m_.store8(block_ + kBlockLine + i, i < line.size() ? static_cast<std::uint8_t>(line[i]) : std::uint8_t{0});
        m_.store8(printer_ + kPrinterGlyphW, size);
        m_.store8(printer_ + kPrinterGlyphH, size);
        m_.store8(printer_ + kPrinterColour, colour);
        call(*region::mh_weapon_tree_print, {printer_, u(x), u(y), block_ + kBlockFormat, block_ + kBlockLine});
    }
}

void GameUi::title(const std::string &s) {
    if constexpr (kGameUiMapped) {
        call(*region::mh_weapon_tree_title_bar, {hud_, u(kTitleX), 0, u(kTitleW), u(kTitleH), 0xFF});
        print(s, kTitleX + (kTitleW - static_cast<int>(s.size()) * kAdvance) / 2, 5, kWhite);
    }
}

void GameUi::frame(int x, int y, int w, int h) {
    if constexpr (kGameUiMapped) call(*region::mh_weapon_tree_frame, {hud_, u(x), u(y), u(w), u(h), 0xFF});
}

void GameUi::item_icon(std::uint16_t item, int x, int y) {
    if constexpr (kGameUiMapped) call(*region::mh_weapon_tree_item_icon, {hud_, item, u(x), u(y), u(kIcon), u(kIcon), 0, 0xFF});
}

void GameUi::piece_icon(std::uint32_t kind, std::uint16_t id, int x, int y, int size, bool dim) {
    if constexpr (kGameUiMapped) call(*region::mh_weapon_tree_weapon_icon, {hud_, kind, id, u(x), u(y), u(size), u(size), 0xFF, dim ? 1u : 0u});
}

void GameUi::list_window(int x, int y, int w, int h, int rows_y, const std::string &name, int bar, std::uint32_t page, std::uint32_t pages) {
    if constexpr (kGameUiMapped) {
        // Its rectangle, text, rows and names, then where its title and cursor bar go.
        const std::uint32_t at = block_ + kBlockList;
        const int title_x = x + 8, title_y = y + 8;
        const auto half = [&](std::uint32_t offset, int v) { m_.store16(at + offset, static_cast<std::uint16_t>(v)); };
        half(0, x), half(2, y), half(4, w), half(6, h);
        m_.store8(at + 8, kGlyph), m_.store8(at + 9, kGlyph), m_.store8(at + 10, 0), m_.store8(at + 11, 6);
        half(12, x + 32), half(14, rows_y), half(16, kRowH), half(18, 8);
        m_.store32(at + 20, 0), m_.store32(at + 24, 0xCC00C040);
        half(28, x + 8), half(30, rows_y - 2), half(32, w - 16), half(34, kRowH + 2);
        half(36, title_x), half(38, title_y);
        call(*region::mh_weapon_tree_box, {hud_, at, 0, bar >= 0 ? u(bar) : 0xFFFFFFFFu, 0xFF});
        print(name, title_x, title_y, kYellow);
        if (pages > 1) call(*region::mh_weapon_tree_pages, {hud_, u(x + w - 62), u(title_y), page, pages});
    }
}

void GameUi::scroll_bar(int x, int y, int rows, std::size_t top, std::size_t count) {
    const int n = static_cast<int>(count);
    if (n <= rows) return;
    const int track = rows * kRowH, thumb = std::max(8, track * rows / n);
    fill(x, y, 2, track, kTrackColour);
    fill(x, y + (track - thumb) * static_cast<int>(top) / (n - rows), 2, thumb, kThumbColour);
}

void GameUi::keep_shown(std::size_t &top, std::size_t cursor, std::size_t rows, std::size_t count) {
    if (cursor < top) top = cursor;
    if (cursor >= top + rows) top = cursor - rows + 1;
    top = count <= rows ? 0 : std::min(top, count - rows);
}

std::string cut_text(const std::string &s, int room) {
    std::size_t at = 0;
    while (at < s.size()) {
        const auto c = static_cast<unsigned char>(s[at]);
        const std::size_t bytes = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        room -= bytes < 3 ? 1 : 2;
        if (room < 0 || at + bytes > s.size()) break;
        at += bytes;
    }
    return s.substr(0, at);
}

} // namespace mhf::mhfu
