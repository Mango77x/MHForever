#include "hud_layout.hpp"

#include <cstdio>
#include <cstdlib>
#include <utility>

namespace mhf::psp {

namespace {

// HUD size: only the quest HUD is sized. The game does not draw its 2D in one run: it sorts it into layers (a table of
// jumps at the start of its display list, one entry per layer, gpu::DrawInfo::layer), and the quest HUD has two layers
// to itself (seen in a quest with a long sword, 2026-11-09):
// - the layer with the clock holds, from the clock on, the clock, the health and stamina bars, the weapon's own gauge (the long
//   sword's spirit bar), the sharpness, the name plates of the hunter, a comrade and the other hunters, and the icons of
//   the effects next to them. All of it shrinks into the top left corner. The names over the other hunters' heads come
//   in it too, and stay over their heads (quest_tag_letter);
// - the next layer holds the minimap and the item panel (the item bar, also while L opens it, and with the list of
//   coatings or shots on top), which shrink into their corners. The game's start menu takes that layer over while it
//   is open, with the minimap and the item panel gone: it keeps its size.
// The supply box, the messages and every other menu are in later layers and keep their size (but for the cursor of the
// coatings' list, see hud_over), and so do the village and the start screens, where no layer has the clock. Nothing carries over from one flip to the next.
// Portable 3rd has all of its HUD in one layer, see place.
// Before, the HUD was found by where each piece lies, as one run of draws: every piece nobody had listed (a comrade's
// plate, a hot drink's icon, the long sword's spirit bar) ended the run and left what followed at full size.
// Sizing the menus too was tried and dropped: the game only hands over loose 2D draws, nothing says which belong to
// one panel or which corner it hangs from, and every rule that guessed it from positions pulled some menu apart or
// made screens change size back and forth. Doing it well needs the game's own layout code (where each element is
// anchored), not guesses from the outside.
constexpr float kHudClock[4] = {8.0f, 8.0f, 60.0f, 56.0f}; // the clock's box (measured, EU, US and JP alike)
constexpr float kHudClockRaised = 2.0f; // Freedom DX draws it this much higher
// The clock may come alone or in one batch with the pieces drawn next to it (draws with the same state are drawn
// together): a batch that starts at the clock's corner, covers the clock and stays within the HUD's rows (the fourth
// name plate ends at y 133). Menus start their windows at the screen's corner, not the clock's.
template <typename Box> bool hud_is_clock(const Box &b) {
    return std::fabs(b.x1 - kHudClock[0]) < 1.5f && b.y1 > kHudClock[1] - kHudClockRaised - 1.5f && b.y1 < kHudClock[1] + 1.5f &&
           b.x2 >= kHudClock[2] - 1.5f && b.y2 >= kHudClock[3] - kHudClockRaised - 1.5f && b.y2 <= 160.0f;
}
// Something in the clock's corner (for the log: a flip with it and no HUD found is described in full).
template <typename Box> bool hud_in_clock_corner(const Box &b) { return b.x1 < 16.0f && b.y1 < 16.0f && b.y2 <= 80.0f; }
// The layer after the clock's holds two things, one after the other. First the minimap: pieces inside a square in the
// top right corner (measured: 316,32 to 468,184; until the player takes the map from the supply box only the visited
// areas and marks, the smallest 12x12). Then the item panel, which starts with the corner of its frame at x 312, left
// of that square: the item bar in the bottom right (from y 208), taller while L opens it (from y 200), and taller
// still (from y 128, over the minimap's place) with the list of a bow's coatings or a bowgun's shots on top of it. It
// is one panel, so all of it shrinks into the bottom right corner, whatever its height. The start menu's window, which
// takes the layer over, starts with the 8-high corner of its frame at y 40 (x 344, 328 or 232 as the window is wide).
// Only the layer's first piece and the item panel's start are recognised; everything in between follows them, so a
// minimap mark that reaches past the square (a monster's icon at its edge) stays with the minimap, and a longer panel
// stays one panel. Checked against every recorded quest (EU and FUComplete, every weapon, menus): the minimap always
// comes first and the item panel always starts with that corner.
// Freedom's square is a few pixels further down and right (measured: 324,36 to 476,188); the bounds take both.
template <typename Box> bool hud_in_map_square(const Box &b) {
    return b.x1 >= 314.0f && b.y1 >= 30.0f && b.x2 <= 478.0f && b.y2 <= 190.0f;
}
// A small piece in the left half below the clock, as Freedom draws first in the layer after the clock's (measured:
// 16,80 to 67,131). Freedom Unite's layer starts with the minimap or the item panel, and its start menu with a corner
// at x 232 or more.
template <typename Box> bool hud_left_piece(const Box &b) {
    return b.x2 < 200.0f && b.y1 >= 60.0f && b.y2 <= 160.0f && b.x2 - b.x1 <= 64.0f && b.y2 - b.y1 <= 64.0f;
}
template <typename Box> bool hud_menu_frame(const Box &b) { return std::fabs(b.y1 - 40.0f) < 2.0f && b.y2 - b.y1 < 10.0f; }
template <typename Box> bool hud_on_map(const Box &b) { return hud_in_map_square(b) && !hud_menu_frame(b); }
// The item panel's first piece: the corner of its frame (x 312), or anything below the minimap's square.
template <typename Box> bool hud_item_panel_start(const Box &b) {
    return (b.x1 >= 304.0f && b.x1 < 314.0f && b.y1 >= 100.0f && b.x2 - b.x1 <= 32.0f) || b.y1 >= 190.0f;
}
// The coatings' or shots' list has a cursor (a bracket around the chosen row and two button marks), drawn in the layer
// after: pieces over the item panel while it is that tall (the supply box and the menus of that layer come with the
// item panel hidden, or leave it alone). They shrink with the panel.
constexpr float kHudItemPanelTall = 190.0f; // a panel that starts above this holds the list
// A window's background is one draw at least 32 wide, 12 high and 32x32 in area: the start menu's is 96x128, the
// banner over an area's exit ("To Pokke Farm") 176x16. A letter is 7x14, a name tag's pieces at most 24x24.
// A window's frame, around its background: 16 wide, and its lines of text start over it (the start menu's background
// starts at x 360, its text at 352).
constexpr float kPanelFrame = 24.0f; // and some windows' text starts further out (the quest details)
template <typename Box> bool hud_panel(const Box &b) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    return w >= 32.0f && h >= 12.0f && w * h >= 32.0f * 32.0f;
}
template <typename Box> bool hud_over(const Box &b, const Box &panel) {
    return b.x1 <= panel.x2 + 8.0f && panel.x1 <= b.x2 + 8.0f && b.y1 <= panel.y2 + 8.0f && panel.y1 <= b.y2 + 8.0f;
}

// The sight of a bowgun or a bow, in the middle of the screen (240,136). Freedom Unite and Freedom 2 draw it before the
// clock; Freedom draws it after the bars, in the clock's layer (measured 2027-01-01: four lines of 36x4 from the middle
// out, 204,100 to 275,171). Nothing that hangs from a corner lies all in there.
constexpr float kSightReach = 60.0f;
template <typename Box> bool hud_sight(const Box &b) {
    return b.x1 >= 240.0f - kSightReach && b.x2 <= 240.0f + kSightReach && b.y1 >= 136.0f - kSightReach && b.y2 <= 136.0f + kSightReach;
}

// Portable 3rd's scope (measured 2027-01-01) comes first in its HUD's layer, before the minimap: a ring of eight pieces,
// 104,0 to 376,272, with its marks, four black lines from there to the screen's edges, then a dot in the middle and four red
// lines around it. The first piece is a mark of 8x8 at 153,49; the sharpness, which starts the layer otherwise, is higher.
template <typename Box> bool third_hud_scope_start(const Box &b) {
    return b.x1 >= 100.0f && b.x1 < 240.0f && b.x2 <= 380.0f && b.y1 >= 36.0f;
}
template <typename Box> bool third_hud_scope_dot(const Box &b) {
    return b.x2 - b.x1 <= 24.0f && b.y2 - b.y1 <= 24.0f && std::fabs(b.x1 + b.x2 - 480.0f) < 3.0f && std::fabs(b.y1 + b.y2 - 272.0f) < 3.0f;
}

// In a quest the game draws the other hunters' names over their heads in the clock's layer, after the name plates on the
// left (measured 2026-12-17, Freedom Unite and Freedom 2): no weapon icon, each letter its own 8x14 draw. They belong to
// the hunters, not to the HUD: taken for a part of it, they shrank toward the top left corner with a sized HUD and went
// to the left edge in a wide window, far from their hunter. The plates' letters have the same size, two rows below the
// top of their plate.
template <typename Box> bool quest_tag_letter(const Box &b, const std::vector<std::array<float, 4>> &plates) {
    if (std::fabs(b.x2 - b.x1 - 8.0f) > 0.6f || std::fabs(b.y2 - b.y1 - 14.0f) > 0.6f) return false;
    for (const auto &p : plates) {
        if (std::fabs(b.y1 - p[1] - 2.0f) <= 0.6f && b.x1 >= p[0] - 1.0f && b.x2 <= p[2] + 8.0f) return false;
    }
    return true;
}
// The middle of a plate: 72x16, at the left edge (x 24).
template <typename Box> bool hud_name_plate(const Box &b) {
    return b.x1 >= 16.0f && b.x1 <= 32.0f && b.x2 - b.x1 >= 48.0f && b.x2 - b.x1 <= 96.0f && std::fabs(b.y2 - b.y1 - 16.0f) <= 1.0f;
}

// Portable 3rd's quest HUD starts with other pieces; its clock's frame (measured 2026-12-17: 2,4 to 69,50) marks its layer.
template <typename Box> bool third_hud_clock(const Box &b) {
    return std::fabs(b.x1 - 2.0f) < 1.5f && std::fabs(b.y1 - 4.0f) < 1.5f && std::fabs(b.x2 - 69.0f) < 1.5f && std::fabs(b.y2 - 50.0f) < 1.5f;
}
// The icon over the hunter where there is something to gather, take or use (measured 2026-12-24): after the clock, in the
// same layer, five pieces: the button's shadow and the button, the two halves of a 38x37 diamond, and the picture on it.
// They follow the hunter, so they are no part of a corner; text is lower than any of them (14).
template <typename Box> bool third_hud_icon(const Box &b, std::size_t vertices) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    return vertices == 6 && w >= 15.5f && w <= 40.0f && h >= 15.5f && h <= 40.0f && b.x1 >= 104.0f && b.y1 >= 56.0f;
}
// Another piece of it, once the first one said where it is: also when the hunter stands so high on the screen that the diamond
// is where the health bar ends.
template <typename Box> bool third_hud_icon_piece(const Box &b, std::size_t vertices, const std::array<float, 2> &middle) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    return vertices == 6 && w >= 12.0f && w <= 40.0f && h >= 15.5f && h <= 40.0f && b.x1 >= middle[0] - 21.0f && b.x2 <= middle[0] + 46.0f &&
           b.y1 >= middle[1] - 21.0f && b.y2 <= middle[1] + 36.0f;
}
// The middle of that icon's diamond, from the first of its pieces: the button hangs from its lower right.
template <typename Box> std::array<float, 2> third_hud_icon_middle(const Box &b) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    if (h > 30.0f && w < 0.6f * h) return {b.x2, 0.5f * (b.y1 + b.y2)}; // the diamond's left half
    if (w < 20.0f) return {b.x2 - 24.0f, b.y2 - 25.5f};                 // the button
    return {0.5f * (b.x1 + b.x2), 0.5f * (b.y1 + b.y2)};
}

} // namespace

// Widescreen: where a piece of 2D is narrowed toward. The game draws a name tag (a weapon icon, then each letter, each
// its own small 2D draw) where a hunter's head is on screen, after the 3D, in a layer of its own. Narrowed toward the
// middle like other 2D, a tag of a hunter away from the middle would leave its head; narrowed toward its own middle, it
// stays where the game put it (over the head, by the wider camera) and only gets thinner. A piece is a tag's when it is
// small and a skinned 3D draw (a hunter's head or hood) has its top right under the piece's bottom, across the piece's
// middle. Its anchor is the middle of the tag as the last flip drew it (found by its row), so it does not follow the
// figure's box, which changes with every arm and weapon movement; a tag new this flip takes the figure's middle. The
// other pieces of the same tag (on the same row, next to it) take the anchor the first one found, so the letters keep
// their spacing. A window's text is drawn the same way, letter by letter, and stays with its window: never a tag on a
// window's background (frame included) or in a layer that holds a window, this flip or the last (a tag's layer holds
// none; a menu's page counter over the hunter's head was taken for one). Anything else: the middle.
// Whether a piece is on a line of a window's text, this flip's or the last's: the same row, next to it.
bool HudLayout::window_row(float x1, float y2, float x2) const {
    for (const auto *rows : {&window_rows_, &last_window_rows_}) {
        for (const auto &r : *rows) {
            if (std::fabs(r[0] - y2) <= 2.0f && x1 <= r[2] + 24.0f && x2 >= r[1] - 24.0f) return true;
        }
    }
    return false;
}

float HudLayout::tag_anchor(float x1, float y1, float x2, float y2, std::uint32_t layer) {
    if (x2 - x1 > 24.0f || y2 - y1 > 24.0f || figure_draws_.empty()) return 240.0f;
    if (panel_layers_.contains(layer) || last_panel_layers_.contains(layer)) return 240.0f;
    const float middle = 0.5f * (x1 + x2);
    const float row = 0.5f * (y1 + y2);
    for (const auto &p : panels_) {
        if (middle >= p[0] - kPanelFrame && middle <= p[2] + kPanelFrame && row >= p[1] - kPanelFrame &&
            row <= p[3] + kPanelFrame) {
            // A line of the window's text: its first letter may come before the window's background reaches it
            // (it starts over the frame), and is then known by the line it starts (window_row).
            if (window_rows_.size() < 128) {
                bool joined = false;
                for (auto &r : window_rows_) {
                    if (std::fabs(r[0] - y2) <= 2.0f && x1 <= r[2] + 24.0f && x2 >= r[1] - 24.0f) {
                        r[1] = std::min(r[1], x1);
                        r[2] = std::max(r[2], x2);
                        joined = true;
                        break;
                    }
                }
                if (!joined) window_rows_.push_back({y2, x1, x2});
            }
            return 240.0f;
        }
    }
    if (window_row(x1, y2, x2)) return 240.0f;
    for (std::size_t i = 0; i < tags_.size(); ++i) { // a piece of a tag already placed this flip; the tag grows with it
        auto &tag = tags_[i];
        if (std::fabs(tag[1] - y2) <= 4.0f && x1 <= tag[3] + 40.0f && x2 >= tag[2] - 40.0f) {
            tag[2] = std::min(tag[2], x1);
            tag[3] = std::max(tag[3], x2);
            if (tag_pieces_[i].size() < 32) tag_pieces_[i].push_back(x1);
            return tag[0];
        }
    }
    // The same tag in the last flip: its middle then, moved as this piece moved since. The piece is matched to the
    // nearest piece of that tag, not to its first one (the game does not always draw them in the same order), and a
    // tag known from the last flip needs no figure under it: the head's box changes with every movement, and the
    // weapon icon, a little higher than the letters, lost its figure in some flips and went to the middle alone.
    float best = 240.0f, nearest = 1e9f;
    for (std::size_t i = 0; i < last_tags_.size(); ++i) {
        const auto &last = last_tags_[i];
        if (std::fabs(last[1] - y2) > 8.0f || x1 > last[3] + 24.0f || x2 < last[2] - 24.0f) continue;
        for (const float piece : last_tag_pieces_[i]) {
            if (std::fabs(piece - x1) < nearest) {
                nearest = std::fabs(piece - x1);
                best = 0.5f * (last[2] + last[3]) + (x1 - piece);
            }
        }
    }
    if (nearest >= 1e9f) { // a new tag: the figure under it, a skinned draw whose top is right under the piece
        float best_above = 1e9f;
        for (const auto &d : figure_draws_) {
            if (d[3] - d[1] < 4.0f || d[2] - d[0] > 160.0f) continue; // a speck, or a monster
            const float above = d[1] - y2; // the draw's top under the piece's bottom
            if (above < -12.0f || above > 28.0f || middle < d[0] - 24.0f || middle > d[2] + 24.0f) continue;
            if (std::fabs(above) < best_above) {
                best_above = std::fabs(above);
                best = 0.5f * (d[0] + d[2]);
            }
        }
        if (best_above >= 1e9f) return 240.0f;
    }
    if (tags_.size() < 64) {
        tags_.push_back({best, y2, x1, x2});
        tag_pieces_.push_back({x1});
    }
    return best;
}

// Widescreen: such a name is narrowed toward its own middle, wherever its hunter is, also far away or behind a hill,
// where no figure is drawn under it. Its letters come one after the other, so its width is the one the same name had
// in the last flip (they come in the hunters' order); a new name counts as four letters wide for one flip.
float HudLayout::quest_tag_anchor(float x1, float x2, float y2) {
    if (!quest_tags_.empty()) {
        QuestTag &tag = quest_tags_.back();
        if (std::fabs(tag.y2 - y2) <= 0.6f && x1 >= tag.x2 - 1.0f && x1 <= tag.x2 + 17.0f) { // its next letter, or a space
            tag.x2 = x2;
            return tag.anchor;
        }
    }
    const std::size_t i = quest_tags_.size();
    const float width = i < last_quest_tags_.size() ? last_quest_tags_[i].x2 - last_quest_tags_[i].x1 : 32.0f;
    const float anchor = x1 + 0.5f * width;
    if (i < 16) quest_tags_.push_back({x1, x2, y2, anchor});
    return anchor;
}

HudLayout::HudLayout() {
    const char *log = std::getenv("MHF_HUD_LOG");
    log_ = log != nullptr && log[0] == '1';
    if (const char *every = std::getenv("MHF_HUD_LOG_EVERY")) log_every_ = static_cast<std::uint64_t>(std::max(1, std::atoi(every)));
}

void HudLayout::shown(std::uint32_t target) {
    if (is_shown(target)) return;
    shown_[shown_next_] = target;
    shown_next_ = (shown_next_ + 1) % shown_.size();
}

// HUD size and widescreen for the 2D batch about to be drawn: where it goes (see above).
HudLayout::Placement HudLayout::place(const Box &box, const Batch2d &batch, int hud_size, std::size_t vertices, bool names) {
    const char *skip = nullptr;
    if (batch.clear) skip = "clear";
    else if (batch.self_sampled) skip = "copy of its own target";
    else if (!is_shown(batch.target)) skip = "not on a shown screen";
    else if ((box.x2 - box.x1 >= 448.0f && box.y2 - box.y1 >= 32.0f && (box.x1 < 8.0f || box.x2 > 472.0f)) ||
             box.y2 - box.y1 >= 256.0f ||
             (box.x1 <= 0.5f && box.x2 >= 479.5f && (box.y1 <= 0.5f || box.y2 >= 271.5f))) {
        // The whole screen, or all of its width or height: a fade, a background, the darkening of a snowstorm drawn in
        // strips the screen's height. Narrowed, it would leave bands at the sides; it stretches with the picture. (Not
        // a thin bar across: the quest HUD's longest health bar is one; nor a window with a margin at both sides, as
        // Portable 3rd's dialogs. A bar along the screen's top or bottom is: the frame of a quest's banners.)
        skip = "whole screen";
    }
    const std::uint32_t layer = batch.layer;
    const char *what = "";
    bool sized = false;
    bool text = false, icon = false; // Portable 3rd's: a letter every two triangles, the icon over the hunter
    float ax = 0.0f, ay = 0.0f;
    if (skip == nullptr) {
        ++drawn_;
        // Which layer this draw is in, and whether it is the first one of that layer placed.
        const bool first = layer != hud_seen_layer_;
        hud_seen_layer_ = layer;
        // The layer starts with the clock, or with the sight of a bowgun or a bow while aiming, which is no part of the
        // HUD and keeps its size: the HUD is the clock and what follows it.
        if (hud_layer_ == kNoLayer && hud_is_clock(box)) hud_layer_ = layer;
        if (hud_layer_ == kNoLayer && third_hud_clock(box)) {
            third_hud_layer_ = layer;
            hud_right_ = HudRight::unknown; // the pieces of the right are done
        }
        if (hud_layer_ != kNoLayer && layer == hud_layer_ && quest_tag_letter(box, name_plates_)) {
            what = "name over a hunter";
        } else if (hud_layer_ != kNoLayer && layer == hud_layer_ && hud_sight(box)) {
            what = "sight";
        } else if (hud_layer_ == kNoLayer && names) {
            what = "Names over hunters";
        } else if (hud_layer_ == kNoLayer && (layer == third_hud_layer_ || layer == last_third_hud_layer_)) {
            // Portable 3rd's HUD: all of it in one layer, known from the last flip until its clock comes. First the
            // sharpness, the minimap and the item panel, then the clock and what hangs from it, and last the text of
            // both sides, often in one draw.
            const bool before = third_hud_layer_ == kNoLayer;
            const bool scope = before && in_scope(box);
            const bool right = before && !scope && box.x2 > 240.0f;
            icon = !before && batch.textured && (hud_icon_ ? third_hud_icon_piece(box, vertices, *hud_icon_) : third_hud_icon(box, vertices));
            if (icon && !hud_icon_) hud_icon_ = third_hud_icon_middle(box);
            if (right && hud_right_ != HudRight::items) hud_right_ = hud_item_panel_start(box) ? HudRight::items : HudRight::map;
            text = !before && !icon && vertices % 6u == 0 &&
                   ((box.x2 > 240.0f && box.y2 > kThirdHudTop) || (hud_icon_ && third_hud_icon_count(box.x1, box.y1, *hud_icon_)));
            what = scope ? "sight" : icon ? "over the hunter" : text ? "HUD text" : !right ? "health" : hud_right_ == HudRight::map ? "minimap" : "items";
            sized = !scope;
            ax = icon ? (*hud_icon_)[0] : right ? 480.0f : 0.0f;
            ay = icon ? (*hud_icon_)[1] : right && hud_right_ == HudRight::items ? 272.0f : 0.0f;
        } else if (hud_layer_ != kNoLayer && layer == hud_layer_) {
            if (hud_name_plate(box)) name_plates_.push_back({box.x1, box.y1, box.x2, box.y2});
            // All of it but the names over the hunters, wherever it reaches: shrinking toward the top left corner keeps
            // everything on screen, and the HUD's pieces change with the game's state (a Max Potion's longer health bar
            // reaches the screen's right edge), so no limit from the outside fits them all.
            what = "health";
            sized = true;
            ax = 0.0f;
            ay = 0.0f;
        } else if (hud_layer_ != kNoLayer && layer == hud_layer_ + 1u && (first || hud_right_ == HudRight::unknown) &&
                   hud_left_piece(box)) {
            // Freedom starts the layer with a piece under the health bar, on the left, before the minimap: it shrinks
            // with the health bar, and the next piece tells what the layer is.
            hud_right_ = HudRight::unknown;
            what = "health (left)";
            sized = true;
            ax = 0.0f;
            ay = 0.0f;
        } else if (hud_layer_ != kNoLayer && layer == hud_layer_ + 1u) {
            if (first || hud_right_ == HudRight::unknown)
                hud_right_ = hud_item_panel_start(box) ? HudRight::items : hud_on_map(box) ? HudRight::map : HudRight::menu;
            if (hud_right_ == HudRight::map && hud_item_panel_start(box)) hud_right_ = HudRight::items; // the minimap is over
            if (hud_right_ == HudRight::menu || box.x1 < 240.0f) {
                what = hud_right_ == HudRight::menu ? "kept (menu)" : "kept";
            } else {
                const bool map = hud_right_ == HudRight::map;
                what = map ? "minimap" : "items";
                sized = true;
                ax = 480.0f;
                ay = map ? 0.0f : 272.0f;
                if (!map) {
                    hud_items_.add(box.x1, box.y1);
                    hud_items_.add(box.x2, box.y2);
                }
            }
        } else if (hud_layer_ != kNoLayer && layer == hud_layer_ + 2u && hud_right_ == HudRight::items &&
                   hud_items_.y1 < kHudItemPanelTall && hud_over(box, hud_items_)) {
            what = "items (cursor)";
            sized = true;
            ax = 480.0f;
            ay = 272.0f;
        } else {
            what = "kept";
        }
    }
    if (log_ && skip == nullptr) {
        flip_boxes_.push_back(box);
        flip_kinds_.push_back(what);
        corner_seen_ = corner_seen_ || hud_in_clock_corner(box);
    }
    if (log_flip_) {
        std::fprintf(stderr, "[hud] 2D layer=%u target=%06X tex=%s %gx%g verts=%zu box=(%.0f,%.0f)-(%.0f,%.0f) scissor=%u,%u-%u,%u blend=%u ",
                     static_cast<unsigned>(layer), static_cast<unsigned>(batch.target), batch.textured ? "yes" : "no", batch.tex_width, batch.tex_height, vertices,
                     box.x1, box.y1, box.x2, box.y2, batch.scissor1 & 0x3FFu, (batch.scissor1 >> 10u) & 0x3FFu,
                     batch.scissor2 & 0x3FFu, (batch.scissor2 >> 10u) & 0x3FFu, batch.blend & 1u);
        if (skip != nullptr) std::fprintf(stderr, "skip: %s\n", skip);
        else std::fprintf(stderr, "%s\n", what);
    }
    const float s = skip == nullptr && sized && hud_size > 0 && hud_size < 100 ? static_cast<float>(hud_size) / 100.0f : 1.0f;
    // Widescreen: over a 3D picture that will be stretched to the window, 2D is narrowed by as much, so it keeps its
    // shape. The quest HUD goes to the edge it sits at (the clock's layer to the left, the minimap and the item panel
    // to the right), everything else toward the middle. What covers the whole screen (fades, backgrounds) is stretched
    // with the picture, and so is all 2D on screens without 3D (menus, which are then shown at the PSP's shape).
    float narrow = 1.0f, toward = 240.0f;
    if (skip == nullptr && (frame_has_3d_ || last_flip_had_3d_) && frame_stretch_ > 1.0f) {
        narrow = 1.0f / frame_stretch_;
        if (icon) toward = ax;                                      // it stays over the hunter
        else if (what[0] == 'h') toward = 0.0f;                     // health: the clock's layer
        else if (what[0] == 'm' || what[0] == 'i') toward = 480.0f; // minimap, items, items (cursor)
        else if (what[0] == 's') {                                  // the sight: the middle, but its lines still reach the edges
            const bool left = box.x1 <= 0.5f && box.x2 < 240.0f, right = box.x2 >= 479.5f && box.x1 > 240.0f;
            if (left || right) {
                const float length = left ? box.x2 : 480.0f - box.x1;
                toward = left ? 0.0f : 480.0f;
                narrow = (240.0f - (240.0f - length) * narrow) / length;
            }
        }
        else if (what[0] == 'n') toward = quest_tag_anchor(box.x1, box.x2, box.y2); // a name over a hunter
        else if (what[0] != 'N') toward = tag_anchor(box.x1, box.y1, box.x2, box.y2, layer); // a name tag: its figure; else the middle
        if (hud_panel(box) && panels_.size() < 64) {
            panels_.push_back({box.x1, box.y1, box.x2, box.y2});
            panel_layers_.insert(layer);
        }
    }
    Placement p;
    if (s < 1.0f || narrow != 1.0f) {
        p.scale = s;
        p.ax = ax;
        p.ay = ay;
        p.narrow = narrow;
        p.toward = toward;
        p.names = what[0] == 'N';
        p.text = text;
        p.keep_scissor = p.names || p.text || what[0] == 'n';
    }
    return p;
}

// Whether a piece of Portable 3rd's HUD that comes before the clock is the scope's: from its first mark to the red lines around
// its dot, which come last.
bool HudLayout::in_scope(const Box &box) {
    if (scope_ == Scope::unknown) scope_ = third_hud_scope_start(box) ? Scope::ring : Scope::over;
    if (scope_ == Scope::middle && !hud_sight(box)) scope_ = Scope::over;
    if (scope_ == Scope::ring && third_hud_scope_dot(box)) scope_ = Scope::middle;
    return scope_ != Scope::over;
}

// At the flip: the next flip's 2D draws start the HUD's run again.
bool HudLayout::finish_flip(std::uint64_t frame) {
    // Both clock layouts identify a quest. Keep their sizing rules separate.
    const bool quest_hud = hud_layer_ != kNoLayer || third_hud_layer_ != kNoLayer;
    if (log_flip_) {
        std::fprintf(stderr, "[hud] flip %llu: %zu 2D draws on screen, %zu 3D draws on screen after the first of them%s\n",
                     static_cast<unsigned long long>(frame), drawn_, after_3d_, quest_hud ? ", in a quest" : "");
    }
    // A flip with something in the clock's corner but no HUD found: described in full (at most once a second).
    if (log_ && corner_seen_ && !quest_hud && frame >= missed_logged_ + 30) {
        missed_logged_ = frame;
        std::fprintf(stderr, "[hud] flip %llu: no HUD found, %zu 2D draws:\n", static_cast<unsigned long long>(frame), flip_boxes_.size());
        for (std::size_t i = 0; i < flip_boxes_.size(); ++i) {
            const Box &b = flip_boxes_[i];
            std::fprintf(stderr, "[hud]   (%.0f,%.0f)-(%.0f,%.0f) %s\n", b.x1, b.y1, b.x2, b.y2, flip_kinds_[i]);
        }
    }
    flip_boxes_.clear();
    flip_kinds_.clear();
    corner_seen_ = false;
    hud_layer_ = hud_seen_layer_ = kNoLayer;
    hud_right_ = HudRight::unknown;
    hud_items_ = Box{};
    last_quest_tags_ = std::move(quest_tags_);
    quest_tags_.clear();
    name_plates_.clear();
    last_third_hud_layer_ = third_hud_layer_;
    third_hud_layer_ = kNoLayer;
    hud_icon_.reset();
    scope_ = Scope::unknown;
    drawn_ = after_3d_ = 0;

    last_flip_had_3d_ = frame_has_3d_;
    frame_has_3d_ = false;
    figure_draws_.clear();
    last_tags_ = std::move(tags_);
    tags_.clear();
    last_tag_pieces_ = std::move(tag_pieces_);
    tag_pieces_.clear();
    last_window_rows_ = std::move(window_rows_);
    window_rows_.clear();
    panels_.clear();
    last_panel_layers_ = std::move(panel_layers_);
    panel_layers_.clear();
    log_flip_ = log_ && (frame + 1u) % log_every_ == 0;
    return quest_hud;
}

} // namespace mhf::psp
