// SPDX-License-Identifier: GPL-3.0-or-later
// Floating damage display shared by PSP games. The game supplies the event and camera.
#pragma once

#include "mhf/psp/abi.hpp"
#include "classic.hpp"
#include "modern_spacing.hpp"
#include "overlay/painter.hpp"
#include "overlay/song_panel.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <charconv>
#include <string_view>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace mhf::psp::damage_display {
using Memory = psprecomp::GuestMemory;
using Clock = std::uint64_t;
enum class Roll { none, positive, negative, unknown };
enum class Zone { unknown, normal, weak };
struct Grade {
    Zone zone = Zone::unknown;
    Roll roll = Roll::unknown;
    bool operator==(const Grade &) const = default;
};
using Point = std::array<float, 3>;
using Sprite = overlay::HintSprite;

// Independent C++ implementation for the PSP host. Motion timing and the idea of
// reserving a place once per hit are based on PurplefinNeptuna's MHGU Damage
// Numbers. See docs/06-mhfu-module.md.
struct Tuning {
    static constexpr int lift = 100;
    static constexpr int modern = 0, classic_mode = 1;
    static constexpr int min_size = 30, default_size = 100, max_size = 300, size_step = 5;
    int style = classic_mode, size = default_size, duration_ms = 900, spread = 80;
    // Keep the slider in whole percentages. Scale both styles from the same baseline.
    float number_scale() const { return (static_cast<float>(size) * .01f) * .70f; }
    int only_mine = 0;
    bool operator==(const Tuning &) const = default;
    Clock lifetime() const { return static_cast<Clock>(duration_ms) * 1000; }
};

// Movement is based on the age of the health event, independent of the frame rate.
// Convert the vertical travel to the same 272-high canvas that the host uses.
struct Pose { float scale, alpha, up; };
// One Rise animation for every hit. The style only determines its artwork and bounds.
inline Pose rise_motion(float ms, float duration) {
    const auto exit = [&](float span) { return std::clamp((ms - duration + span) / span, 0.f, 1.f); };
    // Four keyframes, then a short downward kick before the exit.
    const float phase = std::clamp(ms / std::min(300.f, duration * .30f), 0.f, 1.f) * 9.f;
    const float scale = phase < 2.f ? std::lerp(.64f, 1.2f, phase / 2.f)
                      : phase < 7.f ? std::lerp(1.2f, .88f, (phase - 2.f) / 5.f)
                                    : std::lerp(.88f, 1.f, (phase - 7.f) / 2.f);
    const float tail = exit(std::min(1000.f / 3.f, duration * .35f));
    const float dy = tail <= .1f ? -40.f * tail : std::lerp(-4.f, 50.f, (tail - .1f) / .9f);
    return {scale, 1.f - tail, dy * (272.f / 720.f)};
}

struct Offset { float x{}, y{}; };
using ScreenPoint = std::array<float, 2>;

inline float real(const Memory &m, std::uint32_t address) {
    return std::bit_cast<float>(m.load32(address));
}

inline std::optional<Point> point_at(const Memory &m, std::uint32_t base, std::uint32_t offset) {
    if (!base || (base & 3u) || !m.contains(base, offset + 12u)) return {};
    const auto p = base + offset;
    const Point v{real(m, p), real(m, p + 4), real(m, p + 8)};
    for (float axis : v) if (!std::isfinite(axis) || std::abs(axis) > 1.0e6f) return {};
    return v;
}

struct Camera {
    std::array<float, 16> view{}, projection{};
    static std::optional<Camera> read(const Memory &m, std::uint32_t view_at, std::uint32_t projection_at) {
        if (!view_at || !projection_at || ((view_at | projection_at) & 3u) ||
            !m.contains(view_at, 64) || !m.contains(projection_at, 64)) return {};
        Camera c;
        for (std::uint32_t i = 0; i < 16; ++i) {
            c.view[i] = real(m, view_at + i * 4u);
            c.projection[i] = real(m, projection_at + i * 4u);
            if (!std::isfinite(c.view[i]) || !std::isfinite(c.projection[i])) return {};
        }
        if (std::abs(c.view[15] - 1.f) > 0.01f || std::abs(c.projection[11] + 1.f) > 0.01f ||
            c.projection[0] <= 0.f || c.projection[5] <= 0.f) return {};
        return c;
    }

    // The frontend centres its logical 480 by 272 hint canvas even in widescreen.
    std::optional<ScreenPoint> screen(Point point, float half_width, bool clip_edges = true) const {
        auto transform = [](const auto &matrix, const std::array<float, 4> &v) {
            std::array<float, 4> out{};
            for (std::size_t row = 0; row < 4; ++row)
                for (std::size_t col = 0; col < 4; ++col)
                    out[row] += matrix[col * 4 + row] * v[col];
            return out;
        };
        const auto eye = transform(view, {point[0], point[1], point[2], 1.f});
        const auto clip = transform(projection, eye);
        if (!(clip[3] > 0.1f) || !std::isfinite(clip[3])) return {};
        const float x = clip[0] / clip[3], y = clip[1] / clip[3];
        if (clip_edges && !(std::abs(x) <= 1.f && std::abs(y) <= 1.f)) return {};
        const ScreenPoint pixel{240.f + x * half_width, 136.f - y * 136.f};
        if (!std::isfinite(pixel[0]) || !std::isfinite(pixel[1])) return {};
        return pixel;
    }
};

// Two soft changes of brightness per actual tick. No independent damage clock.
// Keep the number readable at its dimmest and leave the regular fade intact.
inline float poison_light(Clock age, Clock life) {
    const float t = static_cast<float>(age) / static_cast<float>(std::clamp<Clock>(life, 400000, 900000));
    return t >= .78f ? 1.f : .73f + .27f * std::cos(t * (12.5663706f / .78f));
}

struct Hit {
    Clock born{};
    int amount{};
    std::optional<Point> point;
    std::optional<Offset> gap;
    Grade grade{};
    std::uint32_t poison_actor{}; // nonzero only for a measured periodic loss
    unsigned poison_kind{};
    bool poison_painted{};
    std::optional<ScreenPoint> project(const Camera &camera, float half, Clock) const {
        return point ? camera.screen(*point, half) : std::nullopt;
    }
};

// Keep a single displacement for a number until it expires. The world anchor
// still follows the current camera. Only a new number searches for open space.
// Neighbours reserve their largest footprint, including the entrance animation.
struct Footprint {
    float x, y, rx, ry;
    float overlap(const Footprint &other) const {
        const float w = std::min(x + rx, other.x + other.rx) - std::max(x - rx, other.x - other.rx);
        const float h = std::min(y + ry, other.y + other.ry) - std::max(y - ry, other.y - other.ry);
        return std::max(0.f, w) * std::max(0.f, h);
    }
};
inline Offset place(const Footprint &origin, const Footprint *used, std::size_t n,
                    float half, float spacing) {
    if (n == 0 || spacing <= 0.f) return {};
    Offset result{};
    float penalty = -1.f, travel = 0.f;
    // Search a local grid. An area of zero wins, then the shortest move.
    // At the default 80%, a step is just enough for an equal-width neighbour.
    for (int ring = 0; ring <= 3; ++ring) {
        for (int y = -ring; y <= ring; ++y) {
            for (int x = -ring; x <= ring; ++x) {
                if (std::max(std::abs(x), std::abs(y)) != ring) continue;
                const float dx = static_cast<float>(x) * (2.f * origin.rx + 1.f) * spacing;
                const float dy = static_cast<float>(y) * (2.f * origin.ry + 1.f) * spacing;
                const Footprint test{origin.x + dx, origin.y + dy, origin.rx, origin.ry};
                if (std::abs(test.x - 240.f) + test.rx > half || std::abs(test.y - 136.f) + test.ry > 136.f) continue;
                float area = 0.f;
                for (std::size_t j = 0; j < n; ++j) area += test.overlap(used[j]);
                if (ring == 0 && area == 0.f) return {};
                const float shift = dx*dx + dy*dy;
                if (penalty < 0.f || area < penalty || (area == penalty && shift < travel)) {
                    result = {dx, dy};
                    penalty = area;
                    travel = shift;
                }
            }
        }
    }
    return result;
}

// Only immutable digit and marker images leave the game thread.
template<class Event>
class DisplayFor {
    static constexpr std::size_t capacity = 24;
    Clock painted_{};
    unsigned poison_painted_{};
    bool changed_{};
    float last_half_{};
    Tuning last_{};
    static constexpr int side = 96; // unmodified critical stars
    static constexpr int digit_side = modern_spacing::source;
    static constexpr float density = digit_side / 16.f;
    // Reserve space independently of glyph kerning. Changing an inner gap
    // should not move nearby hits, edge clamping or the critical star.
    static float reserve_step(float scale) {
        return std::max(9.5f * scale, 9.f * scale + .80f);
    }
    using Tile = std::shared_ptr<const std::vector<std::uint32_t>>;
    std::array<std::array<Tile, 10>, 3> digits_{};
    std::array<Tile, 2> stars_{};
    std::vector<Event> hits_;
    bool attempted_font_{};

    // Nominal positions for the compact star and the fallback renderer.
    // The host fits multi-digit hits on the final pixel grid at draw time.
    // Centre distances for all pairs, measured once from the existing
    // Modern tiles. All three ink colors have exactly the same alpha mask.
    std::array<std::array<float,10>,10> pair_width_{};
    void measure_pairs() {
        struct Row { int first = digit_side, end = 0; };
        std::array<std::array<Row,digit_side>,10> shape{};
        for (std::size_t d = 0; d < 10; ++d) {
            const auto &rgba = *digits_[0][d];
            for (int y = 0; y < digit_side; ++y) {
                auto &row = shape[d][static_cast<std::size_t>(y)];
                for (int x = 0; x < digit_side; ++x) {
                    const auto p = static_cast<std::size_t>(y*digit_side+x);
                    if ((rgba[p] >> 24) < 128u) continue;
                    row.first = std::min(row.first,x);
                    row.end = x + 1;
                }
            }
        }
        // Include nearby scanlines so diagonal contours keep clearance.
        // Limit how far pairs with large open corners (17, 74) can tuck in.
        for (std::size_t a = 0; a < 10; ++a) for (std::size_t b = 0; b < 10; ++b) {
            int distance = 0;
            for (int y = 0; y < digit_side; ++y) {
                const int right = shape[a][static_cast<std::size_t>(y)].end;
                for (int j = std::max(0,y-3); j <= std::min(digit_side-1,y+3); ++j)
                    distance = std::max(distance,right-shape[b][static_cast<std::size_t>(j)].first);
            }
            pair_width_[a][b] = std::max(7.25f, static_cast<float>(distance) / density);
        }
    }
    float modern_step(char a, char b, float scale) const {
        // Preserve a little room for the renderer rounding each X separately.
        const float pitch = pair_width_[static_cast<std::size_t>(a-'0')][static_cast<std::size_t>(b-'0')];
        return pitch * scale + std::max(.65f, .20f * scale);
    }
    void make_digits(const std::filesystem::path &font_dir) {
        attempted_font_ = true;
        overlay::Painter painter(font_dir);
        if (!painter.font_ok()) return;
        constexpr std::array<overlay::Color, 3> ink{{{.94f, .955f, .975f}, {1.f, .665f, .135f}, {.875f, .608f, 1.f}}};
        // Draw the same face once per digit. Grow a round stroke from
        // its coverage boundary, avoiding the square corners and ridges
        // left by several offset copies of the letter.
        using Pixels = std::vector<std::uint32_t>;
        constexpr int w = digit_side;
        constexpr float radius = .87f * density;
        constexpr float softness = 2.6f;
        constexpr int reach = static_cast<int>(radius + softness) + 2;
        Pixels face;
        std::vector<float> dist(w*w);
        for (std::size_t i = 0; i < 10; ++i) {
            painter.begin(face, w, w, density);
            const auto s = std::to_string(i);
            const float x = 8.f - painter.measure(s, 15.f, true) * .5f;
            painter.text(x, 12.7f, s, 15.f, overlay::kWhite, 1.f, true);
            painter.end();
            std::fill(dist.begin(), dist.end(), static_cast<float>(reach*reach));
            // Subpixel edge seeds from the font coverage. Only boundary
            // samples can affect the exterior of the stroke.
            const auto cover = [&](int p) { return static_cast<float>(face[static_cast<std::size_t>(p)] >> 24) / 255.f; };
            for (int y = 1; y < w-1; ++y) for (int col = 1; col < w-1; ++col) {
                const int pos = y*w + col;
                const float f = cover(pos);
                if (f == 0.f) continue;
                dist[static_cast<std::size_t>(pos)] = 0.f;
                const float gx = cover(pos+1) - cover(pos-1), gy = cover(pos+w) - cover(pos-w);
                const float length = std::sqrt(gx*gx + gy*gy);
                if (length < .001f) continue;
                const float bias = (.5f - f) / length;
                const float sx = static_cast<float>(col) + bias * gx;
                const float sy = static_cast<float>(y) + bias * gy;
                for (int by = std::max(0,y-reach); by <= std::min(w-1,y+reach); ++by) {
                    const float v = static_cast<float>(by)-sy;
                    for (int bx = std::max(0,col-reach); bx <= std::min(w-1,col+reach); ++bx) {
                        const float u = static_cast<float>(bx)-sx;
                        auto &best = dist[static_cast<std::size_t>(by*w+bx)];
                        best = std::min(best, u*u+v*v);
                    }
                }
            }
            auto normal = std::make_shared<Pixels>(w*w);
            auto weak = std::make_shared<Pixels>(w*w);
            auto poison = std::make_shared<Pixels>(w*w);
            for (std::size_t p = 0; p < face.size(); ++p) {
                const float t = std::clamp(.5f + (radius - std::sqrt(dist[p])) / (2.f * softness), 0.f, 1.f);
                const auto a = static_cast<unsigned>(255.f*t*t*(3.f-2.f*t)+.5f);
                if (a == 0) continue;
                const float fill = static_cast<float>(face[p] >> 24);
                const auto pixel = [a,fill](overlay::Color c) {
                    const auto channel = [fill](float v) { return static_cast<unsigned>(fill*v + .5f); };
                    return (a << 24) | (channel(c.b) << 16) | (channel(c.g) << 8) | channel(c.r);
                };
                (*normal)[p] = pixel(ink[0]);
                (*weak)[p] = pixel(ink[1]);
                (*poison)[p] = pixel(ink[2]);
            }
            digits_[0][i] = std::move(normal);
            digits_[1][i] = std::move(weak);
            digits_[2][i] = std::move(poison);
        }
        measure_pairs();
        stars_[0] = sparkle(true);
        stars_[1] = sparkle(false);
    }

    // Four-point outline with a small bright core. Generate once, at high
    // resolution, so every font and size uses the same silhouette.
    static Tile sparkle(bool positive) {
        auto rgba = std::make_shared<std::vector<std::uint32_t>>(side * side, 0u);
        const std::uint32_t bright = positive ? 0xFF9940FFu : 0xFFFBB568u;
        const std::uint32_t rim = positive ? 0xFF5018E4u : 0xFFE57634u;
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            const float u = std::abs((2.f * x + 1.f - side) / side);
            const float v = std::abs((2.f * y + 1.f - side) / side);
            const float a = std::max(u, v), b = std::min(u, v);
            const float edge = a + 1.83f * b;
            const auto i = static_cast<std::size_t>(y * side + x);
            if (edge <= 1.19f && a*a + b*b <= .975f)
                (*rgba)[i] = edge <= .36f ? 0xFFFFFFFFu : edge <= .81f ? bright : edge <= .92f ? rim : 0xFF171018u;
        }
        return rgba;
    }

    Roll marker(Grade g) const {
        return (g.roll == Roll::positive || g.roll == Roll::negative) ? g.roll : Roll::none;
    }
    void draw_classic(std::vector<Sprite> &out, const std::string &text, float x, float y, float scale,
                      float alpha, Grade grade, bool poison) const {
        const auto &art = classic::art();
        const auto &bank = art.digits[poison ? 2 : grade.zone == Zone::weak ? 1 : 0];
        const float tile = classic::cell * scale, step = classic::advance * scale;
        const float span = step * static_cast<float>(text.size());
        const auto roll = marker(grade);
        if (roll != Roll::none && !text.empty() && text.size() <= art.lines[0].size()) {
            // Critical sign controls the line alone. Hit zone controls the digit color.
            const bool above = roll == Roll::positive;
            const auto &line = art.lines[above ? 0 : 1][text.size()-1];
            const float line_y = y + (above ? -classic::line_offset : classic::line_offset) * scale;
            out.push_back({x - span*.5f, line_y - span*.5f, span, alpha,
                           classic::Art::rule_side(text.size()), line});
            out.back().group = {&classic::draw_rule, static_cast<int>(text.size()) + 1};
        }
        float left = x - .5f * (span - step + tile);
        for (char digit : text) {
            out.push_back({left, y - .5f * tile, tile, alpha, classic::side,
                           bank[static_cast<std::size_t>(digit - '0')]});
            left += step;
        }
    }
    void draw(std::vector<Sprite> &out, const std::string &text, float x, float y, float scale, float alpha,
              Grade g, bool poison, bool list = false) const {
        if (tuning.style == Tuning::classic_mode)
            return draw_classic(out, text, x, y, scale, alpha, g, poison);
        const float size = 16.f * scale;
        const auto &bank = digits_[poison ? 2 : g.zone == Zone::weak ? 1 : 0];
        float span = 0.f;
        for (std::size_t i = 1; i < text.size(); ++i)
            span += modern_step(text[i-1],text[i],scale);
        float left = x - size * .5f - span * .5f;
        const auto star = marker(g);
        if (star != Roll::none) {
            const bool up = star == Roll::positive;
            const float width = 9.f * scale;
            const float sx = list ? left - 2.f * scale : x;
            const float sy = list ? y : y + (up ? -10.35f : 10.35f) * scale;
            out.push_back({sx - width * .5f, sy - width * .5f, width, alpha, side, stars_[up ? 0 : 1]});
        }
        const auto first = out.size();
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (i != 0) left += modern_step(text[i-1],text[i],scale);
            out.push_back({left, y - .5f * size, size, alpha, digit_side, bank[static_cast<std::size_t>(text[i] - '0')]});
        }
        if (text.size() > 1) {
            out[first].group = {&modern_spacing::paint, static_cast<int>(text.size()), x,
                                modern_spacing::pair_mask(text)};
        }
    }
public:
    bool enabled{};
    Tuning tuning;
    unsigned poison_painted() const { return poison_painted_; }
    const std::vector<Event> &hits() const { return hits_; }
    void clear() { hits_.clear(); changed_ = false; }
    // Status numbers follow a validated body for their short lifetime. A
    // despawn or area change must not turn them into fallback list entries.
    template<class Locate>
    void follow_poison(Locate locate) {
        std::erase_if(hits_, [&](Event &h) {
            if (!h.poison_actor) return false;
            h.point = locate(h.poison_actor, h.poison_kind);
            if (h.point) return false;
            changed_ = true;
            return true;
        });
    }
    void submit(Event h) {
        if (!enabled || h.amount <= 0) return;
        if (h.poison_actor) {
            // A status update has no attacker. Respect the strict hunter filter.
            if (tuning.only_mine || !h.point) return;
            h.grade = {};
        }
        if (hits_.size() >= capacity) hits_.erase(hits_.begin());
        hits_.push_back(std::move(h));
        changed_ = true;
    }
    void adjust(int Tuning::*member, int value) {
        clear();
        changed_ = true;
        tuning.*member = value;
    }
    bool due(Clock now) const {
        return changed_ || (!hits_.empty() && (now < painted_ || now - painted_ >= 16'000));
    }
    void paint(std::vector<Sprite> &out, const std::optional<Camera> &camera, Clock now,
                float aspect, const std::filesystem::path &font_dir) {
        painted_ = now;
        changed_ = false;
        if (!enabled) { clear(); return; }
        const Clock life = tuning.lifetime();
        std::erase_if(hits_, [now, life](const Event &h) { return h.born > now || now - h.born >= life; });
        if (hits_.empty()) return;
        const bool retro = tuning.style == Tuning::classic_mode;
        if (!retro) {
            if (!attempted_font_) make_digits(font_dir);
            if (!digits_[0][0]) return;
        }
        const float half = std::isfinite(aspect) && aspect > 0.f ? std::clamp(136.f * aspect, 240.f, 2176.f) : 240.f;
        if (half != last_half_ || tuning != last_) {
            for (auto &h : hits_) h.gap.reset();
            last_half_ = half;
            last_ = tuning;
        }
        std::array<Footprint, capacity> used{};
        std::size_t count = 0;
        const float scale = tuning.number_scale();
        const float peak = scale * 1.20f;
        const float spacing = static_cast<float>(tuning.spread) / 80.f;
        // Draw oldest first. Newer hits can choose gaps but never displace an existing hit.
        if (camera) {
            for (auto &h : hits_) {
                const auto anchor = h.project(*camera, half, now);
                if (!anchor) continue;
                const auto text = std::to_string(h.amount);
                const Pose pose = rise_motion(static_cast<float>(now - h.born) * .001f,
                                              static_cast<float>(tuning.duration_ms));
                const float factor = retro ? scale * classic::size_factor(h.amount) : scale;
                const float max_factor = factor * 1.20f;
                const float rx = retro ? .5f * classic::advance * static_cast<float>(text.size()) * max_factor + .5f
                                       : 4.75f * peak + .5f * reserve_step(peak) * static_cast<float>(text.size() - 1) + .5f;
                const Roll star = marker(h.grade);
                // Include the largest animated size and the marker in the bounds.
                const float shift = retro ? 0.f :
                    (star == Roll::positive ? -4.5f : star == Roll::negative ? 4.5f : 0.f) * peak;
                const float ry = retro ? (star == Roll::none ? 8.f : 9.8f) * max_factor + .5f
                                       : 6.5f * peak + .5f + std::abs(shift);
                const float left = 240.f - half + rx, right = 240.f + half - rx;
                const float top = ry, bottom = 272.f - ry;
                Footprint box{std::clamp((*anchor)[0], left, right),
                              std::clamp((*anchor)[1] - 3.f + shift, top, bottom), rx, ry};
                if (!h.gap) h.gap = place(box, used.data(), count, half, spacing);
                box.x = std::clamp(box.x + h.gap->x, left, right);
                box.y = std::clamp(box.y + h.gap->y, top, bottom);
                const float drawn_y = std::clamp(box.y - pose.up, top, bottom);
                used[count++] = {box.x, (box.y + drawn_y) * .5f, rx, ry + .5f * std::abs(box.y - drawn_y)};
                const float light = h.poison_actor ? poison_light(now - h.born, life) : 1.f;
                const auto before = out.size();
                draw(out, text, box.x, drawn_y - shift, factor * pose.scale, pose.alpha * light,
                     h.grade, h.poison_actor != 0);
                // A tick may be submitted while off camera. Count at most one
                // successful projection with sprites over its whole lifetime.
                if (h.poison_actor && !h.poison_painted && out.size() > before && pose.alpha > 0.f) {
                    h.poison_painted = true;
                    ++poison_painted_;
                }
            }
        }
        // Fall back to a compact display only for hits with no usable camera or anchor.
        int line = 0;
        for (auto it = hits_.rbegin(); it != hits_.rend() && line < 12; ++it) {
            if (it->poison_actor || (camera && it->point)) continue;
            const float ms_left = static_cast<float>(life - (now - it->born)) * .001f;
            draw(out, std::to_string(it->amount), 240.f + half - 39.f,
                 191.f - static_cast<float>(line++) * (retro ? 16.f : 14.f),
                 std::min(1.f, scale) * (retro ? .9f : 1.f),
                 std::min(1.f, ms_left / 200.f), it->grade, false, true);
        }
    }
};
using Display = DisplayFor<Hit>;
} // namespace mhf::psp::damage_display
