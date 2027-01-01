// The pictures between two of the game's: the newer one's draws again, with the camera and each object part of the way from
// where the older one had them (docs/32-mh3u-wiiu.md). What is here knows nothing of OpenGL.
//
// Every draw of 3 Ultimate gives its vertex shader the same block of 96 vectors. All have the camera and the projection
// together (0 to 3), the camera alone (78 to 80), the shadows' picture (86 to 91) and where the camera stands (92). One with
// bones has them from 5 to 77, in the world; some have the weights of its shapes first and the bones from 6. The others have
// the object in the world (5 to 7), its texture's matrix (8 and 9), its colour (10) and what else their shader wants, the
// shadows' picture among it. What a shader does not read is left over from another draw.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace mhf::wiiu::between {
inline constexpr size_t kBlockSize = 0x600;
using Rows = std::array<std::array<float, 4>, 96>;

struct Drawn {
    uint64_t key = 0;    // the program, the shape, the picture on it and where it is drawn
    bool world = false;  // drawn with the depth test: the HUD, the letters and the passes over the whole screen are not
    bool label = false;  // a name over a head: letters at a depth behind the HUD's, with their place on the screen in 8 and 9
    bool bones = false;  // its shader looks for them; in the other blocks they are left over from another draw
    Rows rows;
};

using Vector = std::array<float, 3>;
inline float dot(const Vector& a, const Vector& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline Vector axis(const Rows& m, size_t row) { return {m[row][0], m[row][1], m[row][2]}; }

// Letters and pictures on the screen, by their scale (from -1 to 1 in 1920 steps), farther than the HUD's two depths.
inline bool is_label(const Rows& m) {
    return std::fabs(m[12][0] - 1 / 960.0f) < 2e-4f && std::fabs(m[12][1] + 1 / 540.0f) < 2e-4f && m[5][2] < -0.91f && m[5][2] > -1;
}

inline float distance(const Drawn& older, const Drawn& newer) {  // how far the object, or its first bone, went
    if (newer.label) return std::hypot(older.rows[8][3] - newer.rows[8][3], older.rows[9][3] - newer.rows[9][3]);
    const size_t r = older.bones ? 11 : 5;
    Vector gone;
    for (size_t i = 0; i < 3; ++i) gone[i] = older.rows[r + i][3] - newer.rows[r + i][3];
    return std::sqrt(dot(gone, gone));
}

// The camera part of the way between two: it turns and goes straight on. Straight from number to number, the picture would
// shrink and grow with each turn. False for one that is not a camera's with perspective (the sun's, for the shadows).
inline bool blend_camera(const Rows& a, const Rows& b, float t, Rows& out) {
    for (const Rows* m : {&a, &b})
        for (size_t k = 0; k < 4; ++k)
            if (std::fabs((*m)[3][k] + (*m)[80][k]) > 0.001f * std::max(1.0f, std::fabs((*m)[80][k]))) return false;
    Vector turned[3];
    for (size_t r = 0; r < 3; ++r) {  // each axis square to those before it, and one long
        for (size_t k = 0; k < 3; ++k) turned[2 - r][k] = a[80 - r][k] + (b[80 - r][k] - a[80 - r][k]) * t;
        for (size_t before = 0; before < r; ++before) {
            const float along = dot(turned[2 - r], turned[2 - before]);
            for (size_t k = 0; k < 3; ++k) turned[2 - r][k] -= along * turned[2 - before][k];
        }
        const float length = std::sqrt(dot(turned[2 - r], turned[2 - r]));
        if (!(length > 0.1f)) return false;
        for (float& k : turned[2 - r]) k /= length;
    }
    Vector eye;
    for (size_t k = 0; k < 3; ++k) eye[k] = a[92][k] + (b[92][k] - a[92][k]) * t;
    Rows view = b;
    for (size_t r = 0; r < 3; ++r) {
        for (size_t k = 0; k < 3; ++k) view[78 + r][k] = turned[r][k];
        view[78 + r][3] = -dot(turned[r], eye);
    }
    // The projection, out of the two together: each of its rows along the camera's own axes.
    for (size_t r = 0; r < 4; ++r) {
        std::array<float, 4> p{};
        for (const Rows* m : {&a, &b}) {
            const float part = m == &a ? 1 - t : t;
            float rest = (*m)[r][3];
            for (size_t k = 0; k < 3; ++k) {
                const float along = dot(axis(*m, r), axis(*m, 78 + k));
                p[k] += part * along, rest -= along * (*m)[78 + k][3];
            }
            p[3] += part * rest;
        }
        for (size_t k = 0; k < 4; ++k) out[r][k] = p[0] * view[78][k] + p[1] * view[79][k] + p[2] * view[80][k] + (k == 3 ? p[3] : 0);
    }
    for (size_t r = 78; r <= 80; ++r) out[r] = view[r];
    for (size_t k = 0; k < 3; ++k) out[92][k] = eye[k];
    return true;
}

class Pairs {
public:
    // Finds each draw of `newer` in `older`, and whether there is a way between the two at all.
    bool match(const std::vector<Drawn>& older, const std::vector<Drawn>& newer) {
        from_.assign(newer.size(), -1), cameras_.clear(), shadows_.clear(), places_.clear();
        for (size_t i = 0; i < older.size(); ++i)
            if (older[i].world || older[i].label) places_[older[i].key].push_back(static_cast<int>(i));
        alike_.clear();
        for (const Drawn& d : newer)
            if (d.world || d.label) ++alike_[d.key];
        size_t worlds = 0, found = 0;
        for (size_t i = 0; i < newer.size(); ++i) {
            if (!newer[i].world && !newer[i].label) continue;
            worlds += newer[i].world;
            const auto at = places_.find(newer[i].key);
            if (at == places_.end() || at->second.empty()) continue;
            // Of several alike, the one that stands where this one does; else, with as many of them as before, in their
            // order (the beads of a necklace go farther than they are apart); else, as the camera does not see some of
            // them, the nearest.
            auto best = at->second.begin();
            size_t& left = alike_[newer[i].key];
            if (at->second.size() > 1) {
                const auto away = [&](int o) { return distance(older[static_cast<size_t>(o)], newer[i]); };
                const auto nearest = std::min_element(best, at->second.end(), [&](int a, int b) { return away(a) < away(b); });
                if (newer[i].label || at->second.size() != left || away(*nearest) < 1) best = nearest;
            }
            --left;
            from_[i] = *best, found += newer[i].world;
            at->second.erase(best);
            if (newer[i].label) continue;
            // Draws without a partner still go with their camera, and with the shadows on them.
            const Rows &a = older[static_cast<size_t>(from_[i])].rows, &b = newer[i].rows;
            if (!same(cameras_, b, kView)) cameras_.push_back({&a, &b});
            if (!same(shadows_, b, kShadows)) shadows_.push_back({&a, &b});
        }
        if (!worlds || found * 2 < worlds) return false;
        return std::none_of(cameras_.begin(), cameras_.end(), [](const Camera& c) { return cut(*c.older, *c.newer); });
    }

    // The block of the newer picture's draw `i`, `t` of the way from the older one (0) to it (1). False: as it is.
    bool blend(const std::vector<Drawn>& older, const std::vector<Drawn>& newer, size_t i, float t, Rows& out) const {
        if (!newer[i].world && (!newer[i].label || from_[i] < 0)) return false;
        const Rows& b = newer[i].rows;
        out = b;
        const auto rows = [&](const Rows& a, int first, int last) {
            for (int r = first; r <= last; ++r)
                for (size_t k = 0; k < 4; ++k)
                    if (std::isfinite(a[r][k]) && std::isfinite(b[r][k])) out[r][k] = a[r][k] + (b[r][k] - a[r][k]) * t;
        };
        if (newer[i].label) {
            const Drawn& before = older[static_cast<size_t>(from_[i])];
            if (distance(before, newer[i]) < kFarthest) rows(before.rows, 5, 5), rows(before.rows, 8, 9);
            return true;
        }
        const Rows *const camera = same(cameras_, b, kView), *const shadows = same(shadows_, b, kShadows);
        if (camera && !blend_camera(*camera, b, t, out)) rows(*camera, 0, 3), rows(*camera, 78, 80), rows(*camera, 92, 92);
        if (shadows) rows(*shadows, 86, 91);
        if (from_[i] < 0) return camera != nullptr;
        const Drawn& partner = older[static_cast<size_t>(from_[i])];
        const Rows& a = partner.rows;
        if (distance(partner, newer[i]) > kFarthest) return true;  // put elsewhere, or another one
        rows(a, 5, partner.bones ? 77 : 7), rows(a, 86, 91);
        // A texture that flows, a colour that changes; one that goes to its next picture does so at once.
        for (int r = 8; r <= 77 && !partner.bones; ++r) {
            float gone = 0, large = 0;
            for (size_t k = 0; k < 4; ++k) gone = std::max(gone, std::fabs(a[r][k] - b[r][k])), large = std::max(large, std::fabs(b[r][k]));
            if (gone < 0.1f || large > 4) rows(a, r, r);
        }
        return true;
    }

private:
    struct Camera {
        const Rows *older, *newer;
    };
    struct Part {
        size_t first, rows;
    };
    static constexpr Part kView{0, 4}, kShadows{86, 6};
    // The older one of the pair whose newer one has that part as `rows` has.
    static const Rows* same(const std::vector<Camera>& pairs, const Rows& rows, Part part) {
        for (const Camera& c : pairs)
            if (!std::memcmp((*c.newer)[part.first].data(), rows[part.first].data(), part.rows * 16)) return c.older;
        return nullptr;
    }
    static constexpr float kFarthest = 250;
    // The camera turned or went too far for one picture: another view.
    static bool cut(const Rows& a, const Rows& b) {
        float along = 0, gone = 0;
        for (size_t k = 0; k < 3; ++k) along += a[80][k] * b[80][k], gone += (a[92][k] - b[92][k]) * (a[92][k] - b[92][k]);
        const float lengths = std::hypot(a[80][0], a[80][1], a[80][2]) * std::hypot(b[80][0], b[80][1], b[80][2]);
        return along < 0.82f * lengths || gone > 600.0f * 600.0f;  // 35 degrees
    }
    std::vector<int> from_;
    std::vector<Camera> cameras_, shadows_;
    std::unordered_map<uint64_t, std::vector<int>> places_;
    std::unordered_map<uint64_t, size_t> alike_;  // how many of each the newer picture still has
};
}  // namespace mhf::wiiu::between
