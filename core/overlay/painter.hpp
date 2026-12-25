#pragma once

// CPU drawing for the overlays shown over a game (system dialogs, the in-game menu): rounded rectangles, anti-aliased
// text with a free font, in the launcher's style (dark surfaces, amber accent). Console-independent: coordinates are
// "logical" units of a canvas (480x272 for the PSP) scaled to the image size.

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

struct stbtt_fontinfo;

namespace mhf::overlay {

// Palette (the launcher's: launcher/ui/src/styles.css).
struct Color {
    float r, g, b;
};
inline constexpr Color kText{0.957f, 0.937f, 0.902f};   // --ink
inline constexpr Color kDim{0.647f, 0.616f, 0.565f};    // --mute
inline constexpr Color kAccent{0.949f, 0.647f, 0.255f}; // --accent, amber
inline constexpr Color kDanger{1.0f, 0.353f, 0.373f};
inline constexpr Color kInk{0.102f, 0.071f, 0.031f};    // --on-accent, text on amber
inline constexpr Color kPanelTop{0.090f, 0.102f, 0.129f};
inline constexpr Color kPanelBottom{0.055f, 0.063f, 0.082f};
inline constexpr Color kWhite{1.0f, 1.0f, 1.0f};
inline constexpr Color kBlack{0.0f, 0.0f, 0.0f};

// The launcher's letters (Manrope, and Sora for a title), which are part of the program.
enum class Face : std::uint8_t { regular, semibold, bold, title };

class Painter {
public:
    // `font_directory` holds LiberationSans-Regular.ttf, and NotoSansJP-Regular.otf for the characters it lacks
    // (Japanese save titles).
    explicit Painter(const std::filesystem::path &font_directory);
    ~Painter();
    Painter(const Painter &) = delete;
    Painter &operator=(const Painter &) = delete;

    [[nodiscard]] bool font_ok() const { return font_ok_; }

    // Starts drawing into `pixels`, initialized to `background` (premultiplied RGBA, R in the low byte).
    // The canvas is `width` x `height` pixels, with `scale` pixels per logical unit.
    void begin(std::vector<std::uint32_t> &pixels, int width, int height, float scale, std::uint32_t background = 0u);
    void end() { px_ = nullptr; }
    // Draws only between logical y0 and y1 until unclip() (a list scrolled under a header).
    void clip(float y0, float y1);
    void unclip();

    // Rounded rectangle in logical units. `border` > 0 strokes instead of filling. `bottom` blends a vertical gradient. `dash` > 0 breaks
    // the stroke into dashes that long.
    void rrect(float x, float y, float w, float h, float radius, Color top, float alpha, float border = 0.0f,
               const Color *bottom = nullptr, float dash = 0.0f);

    // Width in logical units of `text` at `size` logical pixels; `tracking` is extra space after every glyph.
    [[nodiscard]] float measure(const std::string &text, float size, bool bold = false, float tracking = 0.0f) const;
    // Draws `text` with its baseline at logical (x, baseline); returns the logical width.
    float text(float x, float baseline, const std::string &str, float size, Color c, float alpha = 1.0f, bool bold = false,
               float tracking = 0.0f);
    // The same in one of the launcher's faces, `size` being the em, as in its style sheet. Its fonts hold the Latin letters;
    // the other characters come from the fonts above, and the controller's shapes are drawn.
    [[nodiscard]] float measure(const std::string &text, float size, Face face, float tracking = 0.0f) const;
    float text(float x, float baseline, const std::string &str, float size, Color c, float alpha, Face face, float tracking = 0.0f);
    // From now on the text above is in the launcher's faces too, at the size it had.
    void use_launcher_faces() { launcher_ = true; }

    // A square image (premultiplied RGBA, `source_size` pixels a side) drawn `size` logical units wide at (x, y). Shrinking
    // averages the source pixels each destination pixel covers, so it stays smooth at any scale.
    void image(float x, float y, float size, const std::uint32_t *source, int source_size, float opacity = 1.0f);
    // A line of `thickness` logical units: an axis-aligned filled rectangle without rounding.
    void rect(float x, float y, float w, float h, Color c, float alpha);
    // A straight stroke with round ends, `width` logical units thick.
    void stroke(float x0, float y0, float x1, float y1, float width, Color c, float alpha);
    // Shortens `str` with an ellipsis to fit `max_width`.
    [[nodiscard]] std::string fit(const std::string &str, float size, float max_width) const;
    // Greedy word wrap.
    [[nodiscard]] std::vector<std::string> wrap(const std::string &str, float size, float max_width) const;

private:
    struct Glyph {
        int x0, y0, w, h;
        std::vector<unsigned char> bitmap;
    };
    // The font, glyph and scale that draw `cp` at `pixel_size`: the main font, else the Japanese one, else '?'.
    struct Source {
        const stbtt_fontinfo *font;
        int index;
        float scale;
    };
    static constexpr int kPlain = -1; // the font of `font_directory`; otherwise a Face
    static constexpr std::size_t kFaces = 4;
    [[nodiscard]] Source source(std::uint32_t cp, float pixel_size, int face) const;
    const Glyph &glyph(std::uint32_t cp, float pixel_size, float subx, int face);
    [[nodiscard]] float advance(std::uint32_t cp, float pixel_size, int face) const;
    [[nodiscard]] float find_advance(std::uint32_t cp, float pixel_size, int face) const;
    [[nodiscard]] float width(const std::string &text, float size, int face, float tracking) const;
    void draw(float x, float baseline, const std::string &str, float size, Color c, float alpha, int face, float tracking);
    void blend(int x, int y, Color c, float a);

    std::vector<unsigned char> font_data_;
    std::unique_ptr<stbtt_fontinfo> font_;
    bool font_ok_ = false;
    std::vector<unsigned char> japanese_data_;
    std::unique_ptr<stbtt_fontinfo> japanese_; // null when the file is missing
    std::array<std::unique_ptr<stbtt_fontinfo>, kFaces> faces_;
    bool launcher_ = false;
    std::map<std::tuple<std::uint32_t, int, int, int>, Glyph> glyphs_; // codepoint, pixel size * 4, subpixel quarter, face
    // Glyph widths by codepoint and face, then pixel size: laying the menu out asks for the same ones thousands of times a picture.
    mutable std::unordered_map<std::uint32_t, std::vector<std::pair<float, float>>> advances_;

    std::vector<std::uint32_t> *px_ = nullptr;
    int width_ = 0, height_ = 0;
    int clip_y0_ = 0, clip_y1_ = 0; // pixel rows drawn: [clip_y0_, clip_y1_)
    float scale_ = 1.0f;
};

} // namespace mhf::overlay
