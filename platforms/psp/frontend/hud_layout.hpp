#pragma once

// HUD size and widescreen for the game's 2D (LiveSettings::hud_size and wide_aspect), apart from the renderer that draws
// it (gl_backend.cpp), so that another one can place it the same way: where each 2D batch on a shown screen goes, which 3D
// overlay is widened with a wider picture, and the shape the picture is shown at. The renderer hands over each batch's
// vertices (screen positions in PSP pixels, through-mode texture coordinates 0..1 across the texture) and draws what comes
// back; the scissor of a placed batch follows it (Placement::x, y) unless it holds pieces that go to places of their own
// (Placement::keep_scissor). Pure: no SDL and no GPU, so the tests use it as it is.
//
// MHF_HUD_LOG=1 describes the 2D draws of every 300th flip (MHF_HUD_LOG_EVERY=<n>: of every n-th).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace mhf::psp {

class HudLayout {
public:
    struct Box {
        float x1{1e9f}, y1{1e9f}, x2{-1e9f}, y2{-1e9f};
        void add(float x, float y) {
            x1 = std::min(x1, x);
            y1 = std::min(y1, y);
            x2 = std::max(x2, x);
            y2 = std::max(y2, y);
        }
    };
    template <typename Vertex> static Box box_of(std::span<const Vertex> vertices) {
        Box box;
        for (const Vertex &v : vertices) box.add(v.x, v.y);
        return box;
    }

    // Where a 2D batch goes: scaled by `scale` toward (ax, ay) (the HUD size), then narrowed by `narrow` toward
    // x = `toward` (widescreen: 1 / the stretch, toward the left edge, the middle, the right edge or a name tag's own
    // middle), so that it keeps its shape once the picture is stretched to the window.
    struct Placement {
        float scale{1}, ax{0}, ay{0};
        float narrow{1}, toward{240};
        // Portable 3rd's names over hunters in one draw, or its HUD's text of both sides: several pieces, each toward a
        // point of its own (place_2d).
        bool names{}, text{};
        bool keep_scissor{}; // those two, and a name over a hunter: the scissor stays as the game set it
        bool clamp{}; // its texture coordinates stay inside the texture (no repeating pattern): sampled clamped
        [[nodiscard]] bool resized() const { return scale != 1.0f || narrow != 1.0f; }
        [[nodiscard]] float x(float p) const { return toward + (ax + (p - ax) * scale - toward) * narrow; }
        [[nodiscard]] float y(float p) const { return ay + (p - ay) * scale; }
    };

    // A 2D batch: what decides where it goes, and what the log tells about it.
    struct Batch2d {
        std::uint32_t layer{0xFFFFu}; // the game's layer its draws are in (gpu::DrawInfo::layer)
        std::uint32_t target{};       // the framebuffer it draws into (its offset in VRAM)
        bool clear{};                 // clear mode
        bool self_sampled{};          // it reads a copy of its own target
        bool textured{};
        float tex_width{1}, tex_height{1};
        std::uint32_t scissor1{}, scissor2{}, blend{}; // GE registers, for the log only
    };

    HudLayout();

    // Widescreen: the shape the game's 3D is drawn at (LiveSettings::wide_aspect, 0: off), taken for the next flip.
    void set_wide_aspect(float aspect) {
        frame_stretch_ = aspect > kPspAspect ? aspect / kPspAspect : 1.0f;
    }
    // A screen the game shows (present): the HUD is sized on those (two or three, in turn).
    void shown(std::uint32_t target);
    [[nodiscard]] bool is_shown(std::uint32_t target) const {
        return std::find(shown_.begin(), shown_.end(), target) != shown_.end();
    }
    // Whether a layer is the one with the quest HUD's clock, this flip (the sharpness gauge is in it).
    [[nodiscard]] bool in_quest_hud(std::uint32_t layer) const { return hud_layer_ != kNoLayer && layer == hud_layer_; }
    // The same for Portable 3rd, whose gauge comes before the clock: the clock's layer of the last flip.
    [[nodiscard]] bool in_third_quest_hud(std::uint32_t layer) const {
        return hud_layer_ == kNoLayer && last_third_hud_layer_ != kNoLayer && layer == last_third_hud_layer_;
    }
    // The shape the picture of this flip is shown at: stretched when the game drew it with 3D in it, the PSP's 480:272
    // otherwise (menus, movies, loading screens, and pictures the CPU made).
    [[nodiscard]] float picture_aspect(bool drawn) const {
        return drawn && frame_has_3d_ ? kPspAspect * frame_stretch_ : kPspAspect;
    }
    // Ends the flip `frame` (the next flip's 2D starts again). Returns whether it drew the quest HUD (its clock), for
    // LiveSettings::quest_hud.
    bool finish_flip(std::uint64_t frame);

    // Places a 2D batch (see hud_layout.cpp), and moves its vertices there. `hud_size`: LiveSettings::hud_size.
    template <typename Vertex> Placement place_2d(std::span<Vertex> vertices, const Batch2d &batch, int hud_size) {
        const Box box = box_of(std::span<const Vertex>(vertices));
        const bool names = hud_layer_ == kNoLayer && batch.textured && last_third_hud_layer_ != kNoLayer &&
                           batch.layer + 1u == last_third_hud_layer_ &&
                           each_quest_name(std::span<const Vertex>(vertices), [](std::size_t, std::size_t, float, float) {});
        Placement p = place(box, batch, hud_size, vertices.size(), names);
        if (!p.resized()) return p;
        if (p.names) { // each toward its own middle, here; the loop below then leaves their x alone
            each_quest_name(std::span<const Vertex>(vertices), [&](std::size_t start, std::size_t count, float x1, float x2) {
                const float middle = 0.5f * (x1 + x2);
                for (std::size_t i = start; i < start + count; ++i) vertices[i].x = middle + (vertices[i].x - middle) * p.narrow;
            });
        }
        bool inside = true; // texture coordinates (through mode: 0..1 across the texture)
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            Vertex &v = vertices[i];
            if (p.text && i % 6u == 0) { // the item panel's to its corner, the name plates' to theirs, the icon's with it
                const bool items = v.x >= 240.0f && v.y >= kThirdHudTop;
                p.ax = p.toward = items ? 480.0f : 0.0f;
                p.ay = items ? 272.0f : 0.0f;
                if (hud_icon_ && third_hud_icon_count(v.x, v.y, *hud_icon_)) {
                    p.ax = p.toward = (*hud_icon_)[0];
                    p.ay = (*hud_icon_)[1];
                }
            }
            if (!p.names) v.x = p.x(v.x);
            v.y = p.y(v.y);
            inside = inside && v.u >= -1e-3f && v.u <= 1.001f && v.v >= -1e-3f && v.v <= 1.001f;
        }
        // A sized piece is drawn filtered: at its edges the filter would take half a texel from outside the piece,
        // which in the game's HUD textures is the next piece over, and left thin dark lines along the health and
        // stamina bars (issue #91). Each triangle's texture coordinates are pulled in by half a texel at its extremes,
        // so the filter stays inside the piece (a sprite's two triangles each span its whole rectangle).
        if (batch.textured && batch.tex_width > 0.0f && batch.tex_height > 0.0f) {
            const float half_u = 0.5f / batch.tex_width, half_v = 0.5f / batch.tex_height;
            for (std::size_t i = 0; i + 3u <= vertices.size(); i += 3u) {
                Vertex *t = vertices.data() + i;
                const float u_low = std::min({t[0].u, t[1].u, t[2].u}), u_high = std::max({t[0].u, t[1].u, t[2].u});
                const float v_low = std::min({t[0].v, t[1].v, t[2].v}), v_high = std::max({t[0].v, t[1].v, t[2].v});
                const bool wide = u_high - u_low > 2.0f * half_u * 2.0f, tall = v_high - v_low > 2.0f * half_v * 2.0f;
                for (int k = 0; k < 3; ++k) {
                    if (wide) t[k].u += t[k].u == u_low ? half_u : t[k].u == u_high ? -half_u : 0.0f;
                    if (tall) t[k].v += t[k].v == v_low ? half_v : t[k].v == v_high ? -half_v : 0.0f;
                }
            }
        }
        p.clamp = inside;
        return p;
    }

    // A 3D batch drawn on a shown screen. Returns how much it is to be widened around x 240 when drawn (1: not at
    // all): a weather overlay sized to the PSP's picture (a snowstorm's darkening in front of the camera) still covers
    // the wider one. `overlay`: textured, blended and not writing the depth, as such an overlay is drawn; `skinned`: a
    // skinned draw (hunters, Felynes, monsters), whose box tells where a name tag sits.
    template <typename Vertex>
    float note_3d(std::span<const Vertex> vertices, bool clear, bool overlay, bool skinned) {
        if (log_flip_ && drawn_ != 0) ++after_3d_;
        if (!clear) frame_has_3d_ = true; // widescreen: this flip shows 3D
        float widen = 1.0f;
        if (frame_stretch_ > 1.0f && vertices.size() <= 24 && overlay) {
            // A weather overlay: a few textured, blended triangles in front of the camera, not writing the depth, from
            // above the screen's top to below its bottom and around its middle, as wide as the PSP's picture or a
            // little more. In a wider picture its sides showed as bands; it is widened with the picture.
            const Box b = box_of(vertices);
            const float middle = 0.5f * (b.x1 + b.x2), width = b.x2 - b.x1;
            if (b.y1 <= 4.0f && b.y2 >= 268.0f && std::fabs(middle - 240.0f) <= 40.0f &&
                width >= 480.0f / frame_stretch_ * 0.9f && width <= 640.0f) {
                widen = frame_stretch_;
            }
        }
        // (A busy village draws more than a thousand skinned pieces a flip: the hunter's head must not fall past the end.)
        if (frame_stretch_ > 1.0f && skinned && figure_draws_.size() < 8192) {
            const Box b = box_of(vertices);
            const bool on_screen = b.x2 >= 0.0f && b.x1 <= 480.0f && b.y2 >= 0.0f && b.y1 <= 272.0f;
            if (on_screen && b.y2 - b.y1 >= 4.0f && b.x2 - b.x1 <= 160.0f) figure_draws_.push_back({b.x1, b.y1, b.x2, b.y2});
        }
        return widen;
    }
    // Widens the vertices of such an overlay (note_3d's answer) around x 240.
    template <typename Vertex> static void widen(std::span<Vertex> vertices, float by) {
        if (by == 1.0f) return;
        for (Vertex &v : vertices) v.x = 240.0f + (v.x - 240.0f) * by;
    }

    static constexpr float kPspAspect = 480.0f / 272.0f;

private:
    // Portable 3rd's health bar, which reaches past the middle, is above this; the item panel's text below.
    static constexpr float kThirdHudTop = 100.0f;
    // How many uses are left of what it asks for (nets, pickaxes): a letter of 8x14, or two, on a dark disc at the diamond's right.
    static bool third_hud_icon_count(float x, float y, const std::array<float, 2> &middle) {
        return x >= middle[0] + 8.0f && x <= middle[0] + 46.0f && y >= middle[1] - 14.0f && y <= middle[1] + 22.0f;
    }
    // In Portable 3rd all the names over the hunters may come in one draw, a letter of 8x14 every two triangles. Calls
    // f(first vertex, count, left, right) for each name; returns false, without a call, when the draw holds anything else.
    template <typename Vertex, typename F> static bool each_quest_name(std::span<const Vertex> batch, F f) {
        struct Name {
            std::size_t first, count;
            float x1, x2, y2;
        };
        std::vector<Name> found;
        if (batch.empty() || batch.size() % 6u != 0) return false;
        for (std::size_t i = 0; i < batch.size(); i += 6u) {
            const Box b = box_of(batch.subspan(i, 6u));
            if (std::fabs(b.x2 - b.x1 - 8.0f) > 0.6f || std::fabs(b.y2 - b.y1 - 14.0f) > 0.6f) return false;
            if (!found.empty() && std::fabs(found.back().y2 - b.y2) <= 0.6f && b.x1 >= found.back().x2 - 1.0f &&
                b.x1 <= found.back().x2 + 17.0f) {
                found.back().count += 6u;
                found.back().x2 = b.x2;
            } else {
                found.push_back({i, 6u, b.x1, b.x2, b.y2});
            }
        }
        for (const Name &n : found) f(n.first, n.count, n.x1, n.x2);
        return true;
    }

    Placement place(const Box &box, const Batch2d &batch, int hud_size, std::size_t vertices, bool names);
    float quest_tag_anchor(float x1, float x2, float y2);
    bool in_scope(const Box &box);
    bool window_row(float x1, float y2, float x2) const;
    float tag_anchor(float x1, float y1, float x2, float y2, std::uint32_t layer);

    // Widescreen: this flip's stretch, whether 3D was drawn on a shown screen yet this flip (2D drawn after it is
    // narrowed), and whether the flip before had (2D drawn before this flip's 3D, a title over a model, follows it).
    float frame_stretch_ = 1.0f;
    bool frame_has_3d_ = false;
    bool last_flip_had_3d_ = false;
    // The skinned 3D of this flip on screen (hunters, Felynes, monsters), each draw's box in PSP pixels (a name tag sits
    // on a head), and the tags placed this flip: anchor, bottom, and the span of their pieces' middles.
    std::vector<std::array<float, 4>> figure_draws_;
    std::vector<std::array<float, 4>> tags_, last_tags_; // anchor, bottom, the span of the pieces' boxes; the last flip's
    std::vector<std::vector<float>> tag_pieces_, last_tag_pieces_; // each tag's pieces' left edges, by tags_' index
    std::vector<std::array<float, 4>> panels_; // this flip's big 2D draws (a window's background): text on them is no tag
    std::set<std::uint32_t> panel_layers_, last_panel_layers_; // the game's 2D layers that hold a window, this flip and the last
    std::vector<std::array<float, 3>> window_rows_, last_window_rows_; // lines of a window's text: bottom, left, right

    // HUD size. Each 2D draw of a shown screen is placed as it comes, from this flip's draws only: the game draws its
    // 2D in layers, and the quest HUD has two of its own, so nothing carries over from one flip to the next and
    // nothing jumps when a menu opens.
    enum class HudRight { unknown, map, items, menu };
    static constexpr std::uint32_t kNoLayer = 0xFFFFFFFFu;
    std::uint32_t hud_layer_ = kNoLayer;        // this flip's layer with the clock, the bars and the name plates
    std::uint32_t hud_seen_layer_ = kNoLayer;   // the layer of the last 2D draw placed
    HudRight hud_right_ = HudRight::unknown;    // where the layer after it is: in the minimap, in the item panel, or a menu
    Box hud_items_;                             // this flip's item panel so far
    // In a quest the other hunters' names over their heads come in the clock's layer (see quest_tag_letter): this flip's
    // names as drawn so far and the last flip's widths, in the order they come.
    struct QuestTag {
        float x1, x2, y2, anchor;
    };
    std::vector<QuestTag> quest_tags_, last_quest_tags_;
    std::vector<std::array<float, 4>> name_plates_; // this flip's name plates on the left, whose letters are the HUD's
    // Portable 3rd draws those names in the layer right before its HUD's: where the HUD was in the last flip.
    std::uint32_t third_hud_layer_ = kNoLayer, last_third_hud_layer_ = kNoLayer;
    enum class Scope { unknown, ring, middle, over };
    Scope scope_ = Scope::unknown; // Portable 3rd's scope, this flip: in its ring, in its middle, or over (most often from the start)
    std::optional<std::array<float, 2>> hud_icon_; // the middle of Portable 3rd's icon over the hunter, this flip
    std::array<std::uint32_t, 4> shown_{~0u, ~0u, ~0u, ~0u}; // the screens presented lately
    std::size_t shown_next_ = 0;

    // MHF_HUD_LOG
    bool log_ = false, log_flip_ = false;
    std::uint64_t log_every_ = 300;
    std::vector<Box> flip_boxes_; // this flip's 2D draws and where they went
    std::vector<const char *> flip_kinds_;
    bool corner_seen_ = false;
    std::uint64_t missed_logged_ = 0;
    std::size_t drawn_ = 0, after_3d_ = 0; // in the logged flip: 2D draws sized, 3D draws on a screen after them
};

} // namespace mhf::psp
