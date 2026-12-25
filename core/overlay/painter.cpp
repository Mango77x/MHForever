#include "overlay/painter.hpp"

#include "overlay/launcher_fonts.hpp"
#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace mhf::overlay {

namespace {

// Decodes one UTF-8 sequence; malformed bytes come out as U+FFFD.
std::uint32_t next_codepoint(const std::string &s, std::size_t &i) {
    const auto b = static_cast<unsigned char>(s[i++]);
    if (b < 0x80) return b;
    int extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : -1;
    if (extra < 0) return 0xFFFD;
    std::uint32_t cp = b & (0x3F >> extra);
    for (; extra > 0; --extra) {
        if (i >= s.size() || (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    }
    return cp;
}

// Premultiplied "over" in 8-bit integers: dst = src * a + dst * (1 - a), alpha included.
void blend_px(std::uint32_t &d, std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a) {
    if (a == 0) return;
    const std::uint32_t inv = 255u - a;
    const auto mix = [&](std::uint32_t src, unsigned shift) {
        const std::uint32_t v = (src * a + ((d >> shift) & 0xFFu) * inv + 127u) / 255u;
        return std::min(v, 255u) << shift;
    };
    d = mix(r, 0) | mix(g, 8) | mix(b, 16) | mix(255u, 24);
}

// The shapes of a controller's buttons, which the fonts lack: drawn as lines, in ems from the pen and the baseline.
constexpr bool shape(std::uint32_t cp) { return cp == 0x25B3 || cp == 0x25CB || cp == 0x25A1 || cp == 0x2715; }
constexpr float kShapeAdvance = 0.88f;

float to_segment(float x, float y, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay;
    const float t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(x - ax - t * dx, y - ay - t * dy);
}

// How far (x, y) is from the shape's line.
float to_shape(std::uint32_t cp, float x, float y) {
    constexpr float cx = 0.44f, cy = 0.36f, r = 0.33f; // the middle of the capitals
    x -= cx;
    y -= cy;
    switch (cp) {
    case 0x25CB: return std::fabs(std::hypot(x, y) - r);
    case 0x25A1: {
        constexpr float s = 0.29f;
        return std::fabs(std::max(std::fabs(x), std::fabs(y)) - s);
    }
    case 0x25B3:
        return std::min({to_segment(x, y, 0.0f, 0.36f, -0.37f, -0.28f), to_segment(x, y, 0.0f, 0.36f, 0.37f, -0.28f),
                         to_segment(x, y, -0.37f, -0.28f, 0.37f, -0.28f)});
    default: return std::min(to_segment(x, y, -0.28f, -0.28f, 0.28f, 0.28f), to_segment(x, y, -0.28f, 0.28f, 0.28f, -0.28f));
    }
}

std::uint32_t byte(float v) { return static_cast<std::uint32_t>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f)); }

} // namespace

Painter::Painter(const std::filesystem::path &font_directory) : font_(std::make_unique<stbtt_fontinfo>()) {
    std::ifstream f(font_directory / "LiberationSans-Regular.ttf", std::ios::binary);
    font_data_.assign(std::istreambuf_iterator<char>(f), {});
    font_ok_ = !font_data_.empty() &&
               stbtt_InitFont(font_.get(), font_data_.data(), stbtt_GetFontOffsetForIndex(font_data_.data(), 0)) != 0;
    if (!font_ok_) std::fprintf(stderr, "[overlay] no font in %s\n", font_directory.string().c_str());
    std::ifstream j(font_directory / "NotoSansJP-Regular.otf", std::ios::binary);
    japanese_data_.assign(std::istreambuf_iterator<char>(j), {});
    if (!japanese_data_.empty()) {
        japanese_ = std::make_unique<stbtt_fontinfo>();
        if (stbtt_InitFont(japanese_.get(), japanese_data_.data(), stbtt_GetFontOffsetForIndex(japanese_data_.data(), 0)) == 0)
            japanese_.reset();
    }
    for (std::size_t i = 0; i < kFaces; ++i) {
        faces_[i] = std::make_unique<stbtt_fontinfo>();
        if (stbtt_InitFont(faces_[i].get(), kLauncherFonts[i].data(), 0) == 0) faces_[i].reset();
    }
}

Painter::~Painter() = default;

void Painter::begin(std::vector<std::uint32_t> &pixels, int width, int height, float scale, std::uint32_t background) {
    width_ = width;
    height_ = height;
    scale_ = scale;
    pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), background);
    px_ = &pixels;
    unclip();
}

void Painter::clip(float y0, float y1) {
    clip_y0_ = std::clamp(static_cast<int>(std::lround(y0 * scale_)), 0, height_);
    clip_y1_ = std::clamp(static_cast<int>(std::lround(y1 * scale_)), clip_y0_, height_);
}

void Painter::unclip() {
    clip_y0_ = 0;
    clip_y1_ = height_;
}

void Painter::blend(int x, int y, Color c, float a) {
    if (a <= 0.0f || x < 0 || y < clip_y0_ || x >= width_ || y >= clip_y1_) return;
    blend_px((*px_)[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)], byte(c.r),
             byte(c.g), byte(c.b), byte(std::min(a, 1.0f)));
}

void Painter::stroke(float x0, float y0, float x1, float y1, float width, Color c, float alpha) {
    const float s = scale_, ax = x0 * s, ay = y0 * s, dx = (x1 - x0) * s, dy = (y1 - y0) * s, r = width * s * 0.5f;
    const float length2 = std::max(dx * dx + dy * dy, 1e-6f);
    const int left = static_cast<int>(std::floor(std::min(ax, ax + dx) - r - 1.0f)), right = static_cast<int>(std::ceil(std::max(ax, ax + dx) + r + 1.0f));
    const int top = static_cast<int>(std::floor(std::min(ay, ay + dy) - r - 1.0f)), bottom = static_cast<int>(std::ceil(std::max(ay, ay + dy) + r + 1.0f));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            const float px = static_cast<float>(x) + 0.5f - ax, py = static_cast<float>(y) + 0.5f - ay;
            const float t = std::clamp((px * dx + py * dy) / length2, 0.0f, 1.0f);
            blend(x, y, c, alpha * std::clamp(r + 0.5f - std::hypot(px - dx * t, py - dy * t), 0.0f, 1.0f));
        }
    }
}

// Only the corners need the distance function; straight edges and the interior take fast paths.
void Painter::rrect(float x, float y, float w, float h, float radius, Color top, float alpha, float border,
                    const Color *bottom, float dash) {
    const float s = scale_;
    const float X = x * s, Y = y * s, Wd = w * s, Hd = h * s, R = radius * s, B = border * s;
    const int x0 = std::max(0, static_cast<int>(std::floor(X))), x1 = std::min(width_, static_cast<int>(std::ceil(X + Wd)));
    const int y0 = std::max(clip_y0_, static_cast<int>(std::floor(Y))), y1 = std::min(clip_y1_, static_cast<int>(std::ceil(Y + Hd)));
    const float cx = X + Wd * 0.5f, cy = Y + Hd * 0.5f, hx = Wd * 0.5f - R, hy = Hd * 0.5f - R;
    const std::uint32_t full = byte(std::min(alpha, 1.0f));
    std::uint32_t over_nothing = 0; // what a covered pixel becomes where nothing is drawn yet: most of a panel
    for (int py = y0; py < y1; ++py) {
        const float fy = static_cast<float>(py) + 0.5f;
        Color c = top;
        if (bottom != nullptr) {
            const float t = std::clamp((fy - Y) / std::max(Hd, 1.0f), 0.0f, 1.0f);
            c = {top.r + (bottom->r - top.r) * t, top.g + (bottom->g - top.g) * t, top.b + (bottom->b - top.b) * t};
        }
        const std::uint32_t r = byte(c.r), g = byte(c.g), b = byte(c.b);
        over_nothing = 0;
        blend_px(over_nothing, r, g, b, full);
        std::uint32_t *row = px_->data() + static_cast<std::size_t>(py) * static_cast<std::size_t>(width_);
        const float qy = std::fabs(fy - cy) - hy;
        // Rows clear of the top/bottom edges: the interior is fully covered (fill) or untouched (stroke).
        const bool middle = qy + R < -(B > 0.0f ? B : 0.0f) - 1.0f;
        const float edge = (B > 0.0f ? B : 0.0f) + 1.0f; // pixels from the left/right edge needing coverage
        for (int pxx = x0; pxx < x1; ++pxx) {
            const float fx = static_cast<float>(pxx) + 0.5f;
            if (middle && fx > X + edge && fx < X + Wd - edge) {
                if (B > 0.0f) {
                    pxx = static_cast<int>(std::ceil(X + Wd - edge)) - 1; // jump to the right edge
                    continue;
                }
                if (row[pxx] == 0) row[pxx] = over_nothing;
                else blend_px(row[pxx], r, g, b, full);
                continue;
            }
            const float qx = std::fabs(fx - cx) - hx;
            float d;
            if (qx > 0.0f && qy > 0.0f) d = std::sqrt(qx * qx + qy * qy) - R;
            else d = std::max(qx, qy) - R;
            float cov;
            if (B > 0.0f) cov = std::clamp(0.5f - (std::fabs(d + B * 0.5f) - B * 0.5f), 0.0f, 1.0f);
            else cov = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (dash > 0.0f && cov > 0.0f) { // along the edge it is on, or around the corner
                const float along = qx > 0.0f && qy > 0.0f ? std::atan2(qy, qx) * R + dash * s * 0.5f : qx > qy ? fy - Y : fx - X;
                if (std::fmod(along, dash * s * 2.0f) >= dash * s) continue;
            }
            if (cov > 0.0f) blend_px(row[pxx], r, g, b, byte(alpha * cov));
        }
    }
}

Painter::Source Painter::source(std::uint32_t cp, float pixel_size, int face) const {
    if (face != kPlain) {
        if (const stbtt_fontinfo *own = faces_[static_cast<std::size_t>(face)].get()) {
            if (const int gi = stbtt_FindGlyphIndex(own, static_cast<int>(cp)); gi != 0 || cp == ' ') return {own, gi, stbtt_ScaleForMappingEmToPixels(own, pixel_size)};
        }
    }
    const float scale = face != kPlain ? stbtt_ScaleForMappingEmToPixels(font_.get(), pixel_size) : stbtt_ScaleForPixelHeight(font_.get(), pixel_size);
    if (const int gi = stbtt_FindGlyphIndex(font_.get(), static_cast<int>(cp)); gi != 0 || cp == ' ') return {font_.get(), gi, scale};
    if (japanese_) {
        if (const int gi = stbtt_FindGlyphIndex(japanese_.get(), static_cast<int>(cp)); gi != 0) {
            // The same em as the main font (the two fonts' ascent-to-descent heights differ).
            const float em = scale / stbtt_ScaleForMappingEmToPixels(font_.get(), 1.0f);
            return {japanese_.get(), gi, stbtt_ScaleForMappingEmToPixels(japanese_.get(), em)};
        }
    }
    return {font_.get(), stbtt_FindGlyphIndex(font_.get(), '?'), scale};
}

const Painter::Glyph &Painter::glyph(std::uint32_t cp, float pixel_size, float subx, int face) {
    const int size_key = static_cast<int>(pixel_size * 4.0f + 0.5f);
    const int sub_key = static_cast<int>(subx * 4.0f) & 3;
    const auto key = std::make_tuple(cp, size_key, sub_key, face);
    if (auto it = glyphs_.find(key); it != glyphs_.end()) return it->second;
    Glyph g{};
    if (face != kPlain && shape(cp)) {
        const float em = static_cast<float>(size_key) / 4.0f, line = std::max(0.075f * em, 1.0f);
        g.w = static_cast<int>(std::ceil(kShapeAdvance * em)) + 2;
        g.h = static_cast<int>(std::ceil(em)) + 2;
        g.y0 = -static_cast<int>(std::ceil(0.85f * em));
        g.bitmap.resize(static_cast<std::size_t>(g.w) * static_cast<std::size_t>(g.h));
        for (int y = 0; y < g.h; ++y) {
            for (int x = 0; x < g.w; ++x) {
                const float d = to_shape(cp, (static_cast<float>(x) + 0.5f - static_cast<float>(sub_key) / 4.0f) / em, -(static_cast<float>(y + g.y0) + 0.5f) / em) * em;
                g.bitmap[static_cast<std::size_t>(y * g.w + x)] = static_cast<unsigned char>(byte(line * 0.5f + 0.5f - d));
            }
        }
        return glyphs_.emplace(key, std::move(g)).first->second;
    }
    const auto [font, gi, scale] = source(cp, static_cast<float>(size_key) / 4.0f, face);
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(font, gi, scale, scale, static_cast<float>(sub_key) / 4.0f, 0.0f, &x0, &y0,
                                    &x1, &y1);
    g.x0 = x0;
    g.y0 = y0;
    g.w = std::max(0, x1 - x0);
    g.h = std::max(0, y1 - y0);
    g.bitmap.resize(static_cast<std::size_t>(g.w) * static_cast<std::size_t>(g.h));
    if (g.w > 0 && g.h > 0)
        stbtt_MakeGlyphBitmapSubpixel(font, g.bitmap.data(), g.w, g.h, g.w, scale, scale,
                                      static_cast<float>(sub_key) / 4.0f, 0.0f, gi);
    return glyphs_.emplace(key, std::move(g)).first->second;
}

float Painter::advance(std::uint32_t cp, float pixel_size, int face) const {
    if (!font_ok_) return 0.0f; // no font loaded: nothing to measure (stb_truetype would read an empty font)
    auto &known = advances_[cp | static_cast<std::uint32_t>(face + 1) << 24];
    for (const auto &[size, width] : known) {
        if (size == pixel_size) return width;
    }
    if (known.size() >= 32) known.clear(); // another window size: the old ones are not asked for again
    const float width = find_advance(cp, pixel_size, face);
    known.emplace_back(pixel_size, width);
    return width;
}

float Painter::find_advance(std::uint32_t cp, float pixel_size, int face) const {
    if (face != kPlain && shape(cp)) return kShapeAdvance * pixel_size;
    const auto [font, gi, scale] = source(cp, pixel_size, face);
    int adv, lsb;
    stbtt_GetGlyphHMetrics(font, gi, &adv, &lsb);
    return static_cast<float>(adv) * scale;
}

float Painter::width(const std::string &text, float size, int face, float tracking) const {
    float w = 0.0f;
    int glyphs = 0;
    for (std::size_t i = 0; i < text.size(); ++glyphs) w += advance(next_codepoint(text, i), size * scale_, face);
    return w / scale_ + tracking * static_cast<float>(glyphs);
}

// The em of the plain font at a size, which is its height from ascent to descent.
constexpr float kPlainEm = 1.0f / 1.117f;

float Painter::measure(const std::string &text, float size, bool bold, float tracking) const {
    if (launcher_) return width(text, size * kPlainEm, static_cast<int>(bold ? Face::bold : Face::regular), tracking);
    return width(text, size, kPlain, tracking) + (bold ? 0.4f : 0.0f);
}

float Painter::measure(const std::string &text, float size, Face face, float tracking) const { return width(text, size, static_cast<int>(face), tracking); }

void Painter::image(float x, float y, float size, const std::uint32_t *source, int source_size, float opacity) {
    const auto fade = byte(opacity);
    if (!source || source_size <= 0 || fade == 0) return;
    const int dest = std::max(1, static_cast<int>(std::lround(size * scale_)));
    const int x0 = static_cast<int>(std::lround(x * scale_)), y0 = static_cast<int>(std::lround(y * scale_));
    const float ratio = static_cast<float>(source_size) / static_cast<float>(dest);
    for (int dy = 0; dy < dest; ++dy) {
        const int py = y0 + dy;
        if (py < clip_y0_ || py >= clip_y1_) continue;
        const int sy0 = static_cast<int>(static_cast<float>(dy) * ratio);
        const int sy1 = std::max(sy0 + 1, static_cast<int>(static_cast<float>(dy + 1) * ratio));
        for (int dx = 0; dx < dest; ++dx) {
            const int pxx = x0 + dx;
            if (pxx < 0 || pxx >= width_) continue;
            const int sx0 = static_cast<int>(static_cast<float>(dx) * ratio);
            const int sx1 = std::max(sx0 + 1, static_cast<int>(static_cast<float>(dx + 1) * ratio));
            std::uint32_t sum[4] = {};
            int count = 0;
            for (int sy = sy0; sy < std::min(sy1, source_size); ++sy) {
                for (int sx = sx0; sx < std::min(sx1, source_size); ++sx) {
                    const std::uint32_t p = source[sy * source_size + sx];
                    for (int c = 0; c < 4; ++c) sum[c] += (p >> (8 * c)) & 0xFFu;
                    ++count;
                }
            }
            if (count == 0) continue;
            const std::uint32_t a = ((sum[3] / static_cast<std::uint32_t>(count)) * fade + 127u) / 255u;
            if (a == 0) continue;
            // Premultiplied source: dst = src + dst * (1 - a).
            std::uint32_t &d = (*px_)[static_cast<std::size_t>(py) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(pxx)];
            const std::uint32_t inv = 255u - a;
            std::uint32_t out = 0;
            for (int c = 0; c < 4; ++c) {
                const std::uint32_t v = ((sum[c] / static_cast<std::uint32_t>(count)) * fade + 127u) / 255u +
                                        (((d >> (8 * c)) & 0xFFu) * inv + 127u) / 255u;
                out |= std::min(v, 255u) << (8 * c);
            }
            d = out;
        }
    }
}

void Painter::rect(float x, float y, float w, float h, Color c, float alpha) {
    const int x0 = std::max(0, static_cast<int>(std::lround(x * scale_))), x1 = std::min(width_, static_cast<int>(std::lround((x + w) * scale_)));
    const int y0 = std::max(clip_y0_, static_cast<int>(std::lround(y * scale_))), y1 = std::min(clip_y1_, static_cast<int>(std::lround((y + h) * scale_)));
    const std::uint32_t a = byte(std::min(alpha, 1.0f)), r = byte(c.r), g = byte(c.g), b = byte(c.b);
    for (int py = y0; py < y1; ++py) {
        std::uint32_t *row = px_->data() + static_cast<std::size_t>(py) * static_cast<std::size_t>(width_);
        for (int pxx = x0; pxx < x1; ++pxx) blend_px(row[pxx], r, g, b, a);
    }
}

void Painter::draw(float x, float baseline, const std::string &str, float size, Color c, float alpha, int face, float tracking) {
    const float s = scale_;
    const float pixel_size = size * s;
    float pen = x * s;
    const float base = baseline * s;
    for (std::size_t i = 0; i < str.size();) {
        const std::uint32_t cp = next_codepoint(str, i);
        const float fl = std::floor(pen);
        const Glyph &g = glyph(cp, pixel_size, pen - fl, face);
        const int ox = static_cast<int>(fl) + g.x0, oy = static_cast<int>(std::lround(base)) + g.y0;
        for (int gy = 0; gy < g.h; ++gy)
            for (int gx = 0; gx < g.w; ++gx) {
                const unsigned char v = g.bitmap[static_cast<std::size_t>(gy * g.w + gx)];
                if (v != 0) blend(ox + gx, oy + gy, c, alpha * static_cast<float>(v) * (1.0f / 255.0f));
            }
        pen += advance(cp, pixel_size, face) + tracking * s;
    }
}

float Painter::text(float x, float baseline, const std::string &str, float size, Color c, float alpha, bool bold,
                    float tracking) {
    if (!font_ok_) return 0.0f;
    if (launcher_) return text(x, baseline, str, size * kPlainEm, c, alpha, bold ? Face::bold : Face::regular, tracking);
    draw(x, baseline, str, size, c, alpha, kPlain, tracking);
    if (bold) draw(x + 0.4f, baseline, str, size, c, alpha, kPlain, tracking);
    return measure(str, size, bold, tracking);
}

float Painter::text(float x, float baseline, const std::string &str, float size, Color c, float alpha, Face face, float tracking) {
    if (!font_ok_) return 0.0f;
    draw(x, baseline, str, size, c, alpha, static_cast<int>(face), tracking);
    return measure(str, size, face, tracking);
}

std::string Painter::fit(const std::string &str, float size, float max_width) const {
    if (measure(str, size) <= max_width) return str;
    std::string out = str;
    while (!out.empty() && measure(out + "\xE2\x80\xA6", size) > max_width) {
        out.pop_back();
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
    }
    return out + "\xE2\x80\xA6";
}

std::vector<std::string> Painter::wrap(const std::string &str, float size, float max_width) const {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= str.size()) {
        std::size_t end = str.find('\n', start);
        if (end == std::string::npos) end = str.size();
        const std::string para = str.substr(start, end - start);
        std::string line;
        std::size_t i = 0;
        while (i < para.size()) {
            std::size_t j = para.find(' ', i);
            if (j == std::string::npos) j = para.size();
            const std::string word = para.substr(i, j - i);
            const std::string candidate = line.empty() ? word : line + " " + word;
            if (measure(candidate, size) <= max_width) {
                line = candidate;
            } else if (measure(word, size) <= max_width) {
                lines.push_back(line);
                line = word;
            } else {
                // Too wide for any line (Japanese has no spaces): break it between characters.
                if (!line.empty()) line += ' ';
                for (std::size_t k = 0; k < word.size();) {
                    const std::size_t from = k;
                    next_codepoint(word, k);
                    const std::string ch = word.substr(from, k - from);
                    if (!line.empty() && measure(line + ch, size) > max_width) {
                        lines.push_back(line);
                        line.clear();
                    }
                    line += ch;
                }
            }
            i = j + 1;
        }
        lines.push_back(line);
        start = end + 1;
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

} // namespace mhf::overlay
