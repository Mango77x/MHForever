#pragma once

// The pictures between two of a title's (docs/24-mh3u.md): the newer one's draws again, each vertex part of the way from
// where the older one had it. What is here knows nothing of OpenGL.
//
// Vertices reach the backend shaded, in clip space, so there is no matrix to look at, and none is needed: a draw of the
// newer picture is found in the older one by what it draws, and its vertices go straight from there. Straight in clip space
// is the right way for a camera that turns: the sum of the two is as much shorter in x and y as in w, and the division
// by w takes it out.
//
// How the camera moved is worked out from the vertices of what stands still, most of a picture: it tells which of several
// alike a draw was, whether one is anywhere near where it was, and where what has no partner goes.

#include "pica.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace mhf::ctr::between {

using Vertex = Pica::Vertex;

struct Drawn {
    std::uint64_t key = 0;   // what it draws: the same in both pictures
    std::uint64_t place = 0; // where its vertices came from: another every time for what the processor makes for each picture
    const Vertex* vertices = nullptr;
    std::size_t count = 0;
    bool world = false; // not the HUD, the menus nor the passes over the whole screen
    bool label = false; // a letter of a name over somebody's head (is_label)
};

// The names over heads are drawn flat as the HUD is, a letter a draw, and alone of it behind this depth.
inline bool is_label(const Drawn& d) {
    if (d.world || d.count != 6) return false;
    const Pica::Vec4& c = d.vertices[0].clip;
    return c[3] == 1 && c[2] > -0.9999f && c[2] < -0.91f;
}
// Which letter it is, and of the letter or its shadow.
inline std::uint64_t letter(const Drawn& d) {
    std::uint64_t h = d.key;
    for (const float v : {d.vertices[0].uv[0][0], d.vertices[0].uv[0][1], d.vertices[5].uv[0][0], d.vertices[0].color[0], d.vertices[0].color[1], d.vertices[0].color[2]}) {
        h = (h ^ std::bit_cast<std::uint32_t>(v)) * 0x100000001B3u;
    }
    return h;
}

// From a place in the newer picture's clip space to the older one's, as x, y and w from x, y, w and 1: a camera's z is a
// line of its w.
struct Camera {
    std::array<std::array<double, 4>, 3> rows{};
    double z_slope = 0;
    [[nodiscard]] std::array<double, 3> operator()(const Pica::Vec4& clip) const {
        std::array<double, 3> out;
        for (std::size_t r = 0; r < 3; ++r) out[r] = rows[r][0] * clip[0] + rows[r][1] * clip[1] + rows[r][2] * clip[3] + rows[r][3];
        return out;
    }
};

class Pairs {
public:
    // Finds each of the newer picture's draws in the older one. False when nothing can stand between them: another place,
    // another view, the first picture of all.
    bool match(const std::vector<Drawn>& newer) {
        from_.assign(newer.size(), {});
        places_.clear();
        for (std::size_t i = 0; i < older_.size(); ++i) {
            if (older_[i].world || older_[i].label) places_[older_[i].key].push_back(static_cast<int>(i));
        }
        camera_ = find_camera(newer);
        if (!camera_ || cut(*camera_)) return false;
        std::size_t worlds = 0, found = 0;
        for (std::size_t i = 0; i < newer.size(); ++i) {
            const Drawn& n = newer[i];
            if (!n.world || n.count == 0) continue;
            ++worlds;
            const auto at = places_.find(n.key);
            if (at == places_.end() || at->second.empty()) continue;
            auto best = at->second.begin();
            float nearest = away(older_[static_cast<std::size_t>(*best)], n);
            for (auto o = best + 1; o != at->second.end(); ++o) {
                if (const float d = away(older_[static_cast<std::size_t>(*o)], n); d < nearest) nearest = d, best = o;
            }
            const int partner = *best;
            at->second.erase(best);
            const Drawn& o = older_[static_cast<std::size_t>(partner)];
            const bool made_anew = o.place != n.place; // its pieces may be others: it goes only if all of them are near
            ++found;
            const float most = kFarthest + 0.01f * std::fabs(n.vertices[0].clip[3]); // far away the sums are rounder
            if (nearest > most || (made_anew && farthest(o, n) > most)) continue;
            from_[i].partner = partner;
            for (std::size_t unit = 0; unit < 3; ++unit) from_[i].flows[unit] = flows(o, n, unit, made_anew);
        }
        match_labels(newer);
        return found * 2 >= worlds && found != 0;
    }

    // The vertices of the newer picture's draw `i`, `t` of the way from the older one. False when they are its own.
    bool blend(const std::vector<Drawn>& newer, std::size_t i, float t, std::vector<Vertex>& out) const {
        const Drawn& n = newer[i];
        const From& from = from_[i];
        if (n.label ? from.partner < 0 : !n.world || (from.partner < 0 && !seen_by_camera(n))) return false;
        out.assign(n.vertices, n.vertices + n.count);
        const float s = 1 - t;
        if (n.label) {
            const Vertex* o = older_[static_cast<std::size_t>(from.partner)].vertices;
            for (Vertex& v : out) {
                v.clip[0] = s * o->clip[0] + t * v.clip[0];
                v.clip[1] = s * o->clip[1] + t * v.clip[1];
                ++o;
            }
            return true;
        }
        if (from.partner < 0) { // with the camera only
            for (Vertex& v : out) {
                const auto was = (*camera_)(v.clip);
                const float w = v.clip[3];
                v.clip[0] = s * static_cast<float>(was[0]) + t * v.clip[0];
                v.clip[1] = s * static_cast<float>(was[1]) + t * v.clip[1];
                v.clip[3] = s * static_cast<float>(was[2]) + t * w;
                v.clip[2] += static_cast<float>(camera_->z_slope) * (v.clip[3] - w);
            }
            return true;
        }
        const Vertex* o = older_[static_cast<std::size_t>(from.partner)].vertices;
        for (Vertex& v : out) {
            for (std::size_t k = 0; k < 4; ++k) v.clip[k] = s * o->clip[k] + t * v.clip[k];
            for (std::size_t k = 0; k < 4; ++k) v.color[k] = s * o->color[k] + t * v.color[k];
            for (std::size_t unit = 0; unit < 3; ++unit) {
                if (!from.flows[unit]) continue;
                for (std::size_t k = 0; k < 2; ++k) v.uv[unit][k] = s * o->uv[unit][k] + t * v.uv[unit][k];
            }
            if (from.flows[0]) v.uv0_w = s * o->uv0_w + t * v.uv0_w;
            // A quaternion and its opposite are the same turn.
            float along = 0;
            for (std::size_t k = 0; k < 4; ++k) along += o->quaternion[k] * v.quaternion[k];
            const float side = along < 0 ? -s : s;
            for (std::size_t k = 0; k < 4; ++k) v.quaternion[k] = side * o->quaternion[k] + t * v.quaternion[k];
            for (std::size_t k = 0; k < 3; ++k) v.view[k] = s * o->view[k] + t * v.view[k];
            ++o;
        }
        return true;
    }

    // The older picture's draw that `i` was, or -1.
    [[nodiscard]] int partner(std::size_t i) const { return from_[i].partner; }

    // The newer picture is the older one from here on: its vertices are copied.
    void keep(const std::vector<Drawn>& newer) {
        std::size_t total = 0;
        for (const Drawn& d : newer) total += d.world || d.label ? d.count : 0;
        kept_.resize(total);
        older_ = newer;
        Vertex* to = kept_.data();
        for (Drawn& d : older_) {
            if (!d.world && !d.label) {
                d.vertices = nullptr, d.count = 0;
                continue;
            }
            std::copy_n(d.vertices, d.count, to);
            d.vertices = to;
            to += d.count;
        }
    }
    void forget() { older_.clear(); }

private:
    static constexpr float kFarthest = 250; // in the game's units, a picture: about seven metres

    struct From {
        int partner = -1;
        std::array<bool, 3> flows{}; // its texture coordinates go between too
    };

    // A name has a letter twice or more: with as
    // many as before, each is the one it was in their order; or else the nearest.
    void match_labels(const std::vector<Drawn>& newer) {
        std::unordered_map<std::uint64_t, std::vector<std::size_t>> letters;
        for (std::size_t i = 0; i < newer.size(); ++i) {
            if (newer[i].label) letters[newer[i].key].push_back(i);
        }
        for (const auto& [key, now] : letters) {
            const auto at = places_.find(key);
            if (at == places_.end()) continue;
            std::vector<int>& before = at->second;
            const auto apart = [&](std::size_t i, int o) {
                const Pica::Vec4 &a = newer[i].vertices[0].clip, &b = older_[static_cast<std::size_t>(o)].vertices[0].clip;
                return std::hypot(a[0] - b[0], a[1] - b[1]);
            };
            bool in_order = now.size() == before.size();
            for (std::size_t k = 0; in_order && k < now.size(); ++k) in_order = apart(now[k], before[k]) < 0.4f;
            for (std::size_t k = 0; k < now.size(); ++k) {
                if (in_order) {
                    from_[now[k]].partner = before[k];
                    continue;
                }
                const auto nearest = std::min_element(before.begin(), before.end(), [&](int x, int y) { return apart(now[k], x) < apart(now[k], y); });
                if (nearest == before.end() || apart(now[k], *nearest) > 0.2f) continue;
                from_[now[k]].partner = *nearest;
                before.erase(nearest);
            }
        }
    }

    // Drawn with the picture's camera: not flat, as a shadow's picture or the HUD.
    static bool seen_by_camera(const Drawn& d) { return d.world && d.count != 0 && std::fabs(d.vertices[0].clip[3] - 1) > 1e-3f; }

    // How far the draw was from where the camera alone would have it, on the average of a few vertices.
    [[nodiscard]] float away(const Drawn& o, const Drawn& n) const {
        if (o.count != n.count) return 1e30f;
        const std::size_t step = std::max<std::size_t>(n.count / 8, 1);
        float sum = 0;
        int of = 0;
        for (std::size_t i = 0; i < n.count; i += step, ++of) sum += apart(o.vertices[i], n.vertices[i], seen_by_camera(n));
        return sum / static_cast<float>(of);
    }
    [[nodiscard]] float farthest(const Drawn& o, const Drawn& n) const {
        float most = 0;
        for (std::size_t i = 0; i < n.count; ++i) most = std::max(most, apart(o.vertices[i], n.vertices[i], seen_by_camera(n)));
        return most;
    }
    [[nodiscard]] float apart(const Vertex& o, const Vertex& n, bool seen) const {
        if (!seen) return std::hypot(o.clip[0] - n.clip[0], o.clip[1] - n.clip[1]);
        const auto was = (*camera_)(n.clip);
        return std::hypot(o.clip[0] - static_cast<float>(was[0]), o.clip[1] - static_cast<float>(was[1]), o.clip[3] - static_cast<float>(was[2]));
    }

    // Whether texture coordinates go between: a picture that flows does, one that changes for the next of a film, all of it
    // by the same step, does not. Of what is made anew each time, whose pieces may be others, only small steps do.
    static bool flows(const Drawn& o, const Drawn& n, std::size_t unit, bool made_anew) {
        const auto step = [&](std::size_t i) {
            return std::array{n.vertices[i].uv[unit][0] - o.vertices[i].uv[unit][0], n.vertices[i].uv[unit][1] - o.vertices[i].uv[unit][1]};
        };
        const auto first = step(0);
        bool even = true, small = true;
        for (std::size_t i = 0; i < n.count; ++i) {
            const auto s = step(i);
            even = even && std::fabs(s[0] - first[0]) < 1e-3f && std::fabs(s[1] - first[1]) < 1e-3f;
            small = small && std::fabs(s[0]) < 0.1f && std::fabs(s[1]) < 0.1f;
        }
        return small || (!made_anew && !even);
    }

    // Turned 35 degrees or more in one picture, or somewhere else.
    static bool cut(const Camera& c) {
        return c.rows[2][2] < 0.82 || std::hypot(c.rows[0][3], c.rows[1][3], c.rows[2][3]) > 900;
    }

    // The camera's move that most of what has one partner, in the same place of memory, agrees on.
    std::optional<Camera> find_camera(const std::vector<Drawn>& newer) {
        struct Sample {
            std::array<double, 4> x;  // x, y, w and 1 in the newer picture, over the distance
            std::array<double, 3> y;  // x, y, w in the older one, over the same
            double z, over;
        };
        constexpr std::size_t kOfEach = 12;
        std::vector<Sample> samples;
        std::vector<std::size_t> ends;
        for (const Drawn& n : newer) {
            if (!seen_by_camera(n)) continue;
            const auto at = places_.find(n.key);
            if (at == places_.end() || at->second.size() != 1) continue;
            const Drawn& o = older_[static_cast<std::size_t>(at->second[0])];
            if (o.place != n.place || o.count != n.count) continue;
            const std::size_t step = std::max<std::size_t>(n.count / kOfEach, 1);
            for (std::size_t i = 0; i < n.count; i += step) {
                const Pica::Vec4 &a = n.vertices[i].clip, &b = o.vertices[i].clip;
                const double over = 1 / std::max(static_cast<double>(std::hypot(a[0], a[1], a[3])), 50.0);
                samples.push_back({{a[0] * over, a[1] * over, a[3] * over, over}, {b[0] * over, b[1] * over, b[3] * over}, a[2] * over, over});
            }
            ends.push_back(samples.size());
        }
        if (ends.size() < 3) return std::nullopt;
        std::vector<bool> stands(ends.size(), true);
        std::vector<double> off(ends.size());
        Camera c;
        for (int round = 0; round < 5; ++round) {
            std::array<std::array<double, 4>, 4> a{}; // the sums of least squares, and the right sides
            std::array<std::array<double, 4>, 4> b{};
            std::size_t at = 0;
            for (std::size_t d = 0; d < ends.size(); ++d) {
                for (; at < ends[d]; ++at) {
                    if (!stands[d]) continue;
                    const Sample& s = samples[at];
                    for (std::size_t i = 0; i < 4; ++i) {
                        for (std::size_t j = 0; j < 4; ++j) a[i][j] += s.x[i] * s.x[j];
                        for (std::size_t r = 0; r < 3; ++r) b[r][i] += s.x[i] * s.y[r];
                        b[3][i] += s.x[i] * s.z;
                    }
                }
            }
            std::array<std::array<double, 4>, 4> rows;
            if (!solve(a, b, rows)) return std::nullopt;
            c.rows = {rows[0], rows[1], rows[2]};
            c.z_slope = rows[3][2];
            at = 0;
            for (std::size_t d = 0; d < ends.size(); ++d) {
                double sum = 0;
                const std::size_t of = ends[d] - at;
                for (; at < ends[d]; ++at) {
                    for (std::size_t r = 0; r < 3; ++r) {
                        double v = 0;
                        for (std::size_t k = 0; k < 4; ++k) v += c.rows[r][k] * samples[at].x[k];
                        sum += std::fabs(v - samples[at].y[r]);
                    }
                }
                off[d] = sum / static_cast<double>(of);
            }
            std::vector<double> sorted = off;
            std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
            const double middle = sorted[sorted.size() / 2];
            if (round == 4) return middle < 0.02 ? std::optional(c) : std::nullopt;
            for (std::size_t d = 0; d < ends.size(); ++d) stands[d] = off[d] <= middle * 2 + 1e-4;
        }
        return std::nullopt;
    }

    // a * x = b for four right sides, by elimination.
    static bool solve(std::array<std::array<double, 4>, 4> a, std::array<std::array<double, 4>, 4> b, std::array<std::array<double, 4>, 4>& x) {
        double scale = 0;
        for (std::size_t i = 0; i < 4; ++i) scale = std::max(scale, a[i][i]);
        // The number 1 is small beside the distances: what is flat in depth leaves it, and the rest, as they are.
        for (std::size_t i = 0; i < 4; ++i) a[i][i] += scale * 1e-13;
        for (std::size_t i = 0; i < 4; ++i) {
            std::size_t p = i;
            for (std::size_t r = i + 1; r < 4; ++r) {
                if (std::fabs(a[r][i]) > std::fabs(a[p][i])) p = r;
            }
            std::swap(a[i], a[p]);
            for (auto& side : b) std::swap(side[i], side[p]);
            if (!(std::fabs(a[i][i]) > 0)) return false;
            for (std::size_t r = i + 1; r < 4; ++r) {
                const double f = a[r][i] / a[i][i];
                for (std::size_t k = i; k < 4; ++k) a[r][k] -= f * a[i][k];
                for (auto& side : b) side[r] -= f * side[i];
            }
        }
        for (std::size_t s = 0; s < 4; ++s) {
            for (std::size_t i = 4; i-- > 0;) {
                double v = b[s][i];
                for (std::size_t k = i + 1; k < 4; ++k) v -= a[i][k] * x[s][k];
                x[s][i] = v / a[i][i];
            }
        }
        return true;
    }

    std::vector<Drawn> older_;
    std::vector<Vertex> kept_; // the older picture's vertices
    std::vector<From> from_;
    std::unordered_map<std::uint64_t, std::vector<int>> places_;
    std::optional<Camera> camera_;
};

} // namespace mhf::ctr::between
