#include "gs_frame_blend.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace ps2_blend
{
    namespace
    {
        constexpr float kCentreX = 256.0f, kCentreY = 224.0f;

        float length(float x, float y) { return std::sqrt(x * x + y * y); }

        // How a point in space moved from the newer picture to the older one: (x w, y w, w) from the middle of the screen,
        // with depth in units of `depth`.
        struct Camera
        {
            double m[3][4]{};
            double depth = 1.0;

            // False when it lands behind the viewer.
            bool apply(const Vertex &v, float &x, float &y, float &q) const
            {
                const double w = 1.0 / (static_cast<double>(v.q) * depth);
                const double p[4] = {(v.x - kCentreX) * w, (v.y - kCentreY) * w, w, 1.0};
                double r[3];
                for (int i = 0; i < 3; ++i)
                    r[i] = m[i][0] * p[0] + m[i][1] * p[1] + m[i][2] * p[2] + m[i][3] * p[3];
                if (!(r[2] > w * 0.05))
                    return false;
                x = static_cast<float>(r[0] / r[2]) + kCentreX;
                y = static_cast<float>(r[1] / r[2]) + kCentreY;
                q = static_cast<float>(1.0 / (r[2] * depth));
                return true;
            }
        };

        struct Sample
        {
            const Vertex *older, *newer;
            float size; // of its triangle, in space
            float weight;
        };

        bool solve(double a[4][4], double b[4][3], double out[3][4])
        {
            for (int c = 0; c < 4; ++c)
            {
                int pivot = c;
                for (int r = c + 1; r < 4; ++r)
                    if (std::fabs(a[r][c]) > std::fabs(a[pivot][c]))
                        pivot = r;
                if (std::fabs(a[pivot][c]) < 1e-12)
                    return false;
                std::swap(a[c], a[pivot]);
                std::swap(b[c], b[pivot]);
                for (int r = 0; r < 4; ++r)
                {
                    if (r == c)
                        continue;
                    const double f = a[r][c] / a[c][c];
                    for (int k = c; k < 4; ++k)
                        a[r][k] -= f * a[c][k];
                    for (int k = 0; k < 3; ++k)
                        b[r][k] -= f * b[c][k];
                }
            }
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < 3; ++k)
                    out[k][r] = b[r][k] / a[r][r];
            return true;
        }

        // The motion most of the samples agree with: least squares, again and again, each time minding less those that are
        // far from it (what moves on its own). By size and not by number: a hunter that the camera follows is hundreds of small
        // triangles that hardly move on the screen, and the ground a few large ones. And every part of the picture counts the
        // same: the place is all over it, and the hunter or a monster, whose triangles agree among themselves, is in one.
        // `from`, if any, is a motion to begin with.
        bool findCamera(std::vector<Sample> &samples, Camera &camera, float &agrees, const Camera *from = nullptr)
        {
            if (samples.size() < 24u)
                return false;
            std::vector<float> depths;
            depths.reserve(samples.size());
            for (const Sample &s : samples)
                depths.push_back(1.0f / s.newer->q);
            std::nth_element(depths.begin(), depths.begin() + static_cast<std::ptrdiff_t>(depths.size() / 2), depths.end());
            camera.depth = depths[depths.size() / 2];
            std::vector<float> sizes;
            sizes.reserve(samples.size());
            float all = 0.0f;
            for (const Sample &s : samples)
                sizes.push_back(s.size);
            // None counts more than one of the larger ones.
            const auto large = sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() * 9u / 10u);
            std::nth_element(sizes.begin(), large, sizes.end());
            constexpr int kParts = 8; // to each side, a quarter of the screen each; the outer ones go on without end
            const auto partOf = [](const Sample &s)
            {
                const auto along = [](float at, float middle) { return std::clamp(static_cast<int>(std::floor((at / middle - 1.0f) * 2.0f)) + kParts / 2, 0, kParts - 1); };
                return along(s.newer->y, kCentreY) * kParts + along(s.newer->x, kCentreX);
            };
            float parts[kParts * kParts]{};
            for (Sample &s : samples)
            {
                s.size = std::max(std::min(s.size / std::max(*large, 1e-20f), 1.0f), 1e-3f);
                parts[partOf(s)] += s.size;
            }
            for (Sample &s : samples)
            {
                s.weight = s.size = s.size / std::max(parts[partOf(s)], 1.0f);
                all += s.size;
            }
            const auto weigh = [&](float width)
            {
                float close = 0.0f;
                for (Sample &s : samples)
                {
                    float x = 0.0f, y = 0.0f, q = 0.0f, off = 1e6f;
                    if (camera.apply(*s.newer, x, y, q))
                        off = length(x - s.older->x, y - s.older->y) + 256.0f * std::fabs(s.older->q / q - 1.0f);
                    close += off < 1.0f ? s.size : 0.0f;
                    s.weight = s.size / (1.0f + (off / width) * (off / width));
                }
                agrees = close / all;
            };
            if (from)
            {
                std::memcpy(camera.m, from->m, sizeof(camera.m));
                for (auto &row : camera.m)
                    row[3] *= from->depth / camera.depth;
                weigh(4.0f);
            }
            for (int round = from ? 3 : 0; round < 12; ++round)
            {
                double a[4][4]{}, b[4][3]{};
                for (const Sample &s : samples)
                {
                    const double w = 1.0 / (static_cast<double>(s.newer->q) * camera.depth), o = 1.0 / (static_cast<double>(s.older->q) * camera.depth);
                    const double p[4] = {(s.newer->x - kCentreX) * w, (s.newer->y - kCentreY) * w, w, 1.0};
                    // Depth counts as much as a move across the screen does at a side of it.
                    const double r[3] = {(s.older->x - kCentreX) * o, (s.older->y - kCentreY) * o, o};
                    const double weight = s.weight / (o * o);
                    for (int i = 0; i < 4; ++i)
                    {
                        for (int k = 0; k < 4; ++k)
                            a[i][k] += weight * p[i] * p[k];
                        for (int k = 0; k < 3; ++k)
                            b[i][k] += weight * p[i] * r[k];
                    }
                }
                double was[3][4];
                std::memcpy(was, camera.m, sizeof(was));
                if (!solve(a, b, camera.m))
                    return false;
                weigh(std::max(0.3f, 16.0f / static_cast<float>(1 << std::min(round, 10))));
                double change = 0.0;
                for (int i = 0; i < 12; ++i)
                    change = std::max(change, std::fabs(camera.m[i / 4][i % 4] - was[i / 4][i % 4]));
                if (round > 5 && change < 2e-6) // a thousandth of a pixel
                    break;
            }
            return agrees > 0.2f;
        }

        constexpr uint32_t kNone = ~0u, kTorn = 1u << 31u;

        // Whether two triangles that meet at a corner say the same of where it was.
        bool agree(const Before &a, const Before &b) { return std::fabs(a.x - b.x) < 0.6f && std::fabs(a.y - b.y) < 0.6f; }

        float sameness(const Vertex &v) { return std::fabs(v.q) < 1e-30f ? 1.0f : v.q; }

        bool sameTexel(const Vertex &a, const Vertex &b)
        {
            const float qa = sameness(a), qb = sameness(b), s = a.s / qa, t = a.t / qa;
            return std::fabs(s - b.s / qb) < 0.01f + 1e-4f * std::fabs(s) && std::fabs(t - b.t / qb) < 0.01f + 1e-4f * std::fabs(t);
        }

        // A number near the same for triangles that show the same, to look for them in order.
        float lookOf(const Vertex *v)
        {
            float look = 0.0f;
            const float weights[3][2] = {{1.0f, 2.3f}, {3.7f, 5.1f}, {6.1f, 7.9f}};
            for (int k = 0; k < 3; ++k)
                look += (weights[k][0] * v[k].s + weights[k][1] * v[k].t) / sameness(v[k]);
            return std::isfinite(look) ? look : 0.0f;
        }

        // Whole numbers in the order of the floats.
        uint32_t orderOf(float f)
        {
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            return bits & 0x80000000u ? ~bits : bits | 0x80000000u;
        }

        bool sameTriangle(const Vertex *a, const Vertex *b) { return sameTexel(a[0], b[0]) && sameTexel(a[1], b[1]) && sameTexel(a[2], b[2]); }

        bool samePacket(const Frame &fa, const Packet &a, const Frame &fb, const Packet &b)
        {
            if (!a.texture)
                return true;
            const uint32_t last = a.count - 1u;
            for (const uint32_t i : {0u, last / 2u, last})
                if (!sameTexel(fa.vertices[a.first + i], fb.vertices[b.first + i]))
                    return false;
            return true;
        }

        constexpr float kMarkReach = 24.0f; // how far 2D goes from one picture to the next

        // 2D: the same piece of the same picture, at the same size and in the same color, but for what rounding does to them, and
        // not far. A name is drawn more than once, for its edge and itself.
        bool sameMark(const Frame &fa, const Packet &a, const Frame &fb, const Packet &b)
        {
            const Vertex *va = &fa.vertices[a.first], *vb = &fb.vertices[b.first];
            if (a.texture != b.texture || a.kind != b.kind || a.count != b.count || std::memcmp(va->rgba, vb->rgba, 3) != 0 || length(va->x - vb->x, va->y - vb->y) >= kMarkReach)
                return false;
            for (uint32_t i = 0; i < a.count; ++i)
                if (std::fabs((va[i].x - va[0].x) - (vb[i].x - vb[0].x)) > 1.0f || std::fabs((va[i].y - va[0].y) - (vb[i].y - vb[0].y)) > 1.0f || (a.texture && !sameTexel(va[i], vb[i])))
                    return false;
            return true;
        }

        // 2D moves only with something in the world: it is as far from its place as it was. A menu's own text and pictures
        // jump, and a letter that is in the row below now is not the same one. The game puts each letter on a whole pixel, and
        // so is the place: together they are up to two apart.
        bool sameMotion(const Frame &fa, const Vertex &a, const Frame &fb, const Vertex &b)
        {
            constexpr float kAcross = 160.0f, kDown = 64.0f, kRounding = 2.5f;
            for (const Place &now : fb.places)
                if (std::fabs(b.x - now.x) < kAcross && std::fabs(b.y - now.y) < kDown)
                    for (const Place &was : fa.places)
                        if (std::fabs((a.x - was.x) - (b.x - now.x)) < kRounding && std::fabs((a.y - was.y) - (b.y - now.y)) < kRounding)
                            return true;
            return false;
        }

        uint64_t mix(uint64_t h, uint64_t v) { return ((h ^ v) * 0x9E3779B97F4A7C15ull) ^ ((h ^ v) >> 29); }

        uint64_t keyOf(const Packet &p)
        {
            return mix(mix(mix(0x243F6A8885A308D3ull, p.texture), p.kind), p.count);
        }

        // 2D goes by color too, and by where it is: the square of kMarkReach it is in, or one beside it.
        uint64_t keyOfMark(const Frame &f, const Packet &p, int right, int down)
        {
            const Vertex &v = f.vertices[p.first];
            const auto square = [](float at) { return static_cast<int>(std::floor(std::clamp(at, -4096.0f, 4096.0f) / kMarkReach)); };
            const uint64_t color = static_cast<uint64_t>(v.rgba[0]) << 16 | static_cast<uint64_t>(v.rgba[1]) << 8 | v.rgba[2];
            return mix(mix(keyOf(p), color), static_cast<uint64_t>((square(v.x) + right + 1024) * 4096 + square(v.y) + down + 1024));
        }

        void put(Before &b, const Vertex &v, How how)
        {
            b.x = v.x;
            b.y = v.y;
            b.z = v.z;
            b.q = v.q;
            std::memcpy(b.rgba, v.rgba, 4);
            b.fog = v.fog;
            b.how = static_cast<float>(how);
        }

        // The longest side of a triangle, in the units of 1/Q.
        float sizeInSpace(const Vertex *v)
        {
            float longest = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
                const Vertex &a = v[k], &b = v[(k + 1) % 3];
                if (!(a.q > 0.0f) || !(b.q > 0.0f))
                    return 0.0f;
                const float wa = 1.0f / a.q, wb = 1.0f / b.q;
                // The console's pixels are about as many to the depth of the screen as in all its width.
                longest = std::max(longest, std::hypot((a.x - kCentreX) * wa - (b.x - kCentreX) * wb, (a.y - kCentreY) * wa - (b.y - kCentreY) * wb, 512.0f * (wa - wb)));
            }
            return longest;
        }

        float median(std::vector<float> &values)
        {
            const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
            std::nth_element(values.begin(), middle, values.end());
            return *middle;
        }

        // A picture flat to the screen, as the rays of the sun: how all of it went from the newer picture to the older one.
        // The game holds it before the viewer, so the camera says nothing of it, and it is cut at the edges of the screen, so
        // its corners are not the same points each time. But its texture says where each point of it is.
        struct Card
        {
            double m[2][3]{};
            float z = 0.0f, q = 0.0f;
            uint8_t rgba[4]{};

            void apply(float fromX, float fromY, float &x, float &y) const
            {
                x = static_cast<float>(m[0][0] * fromX + m[0][1] * fromY + m[0][2]);
                y = static_cast<float>(m[1][0] * fromX + m[1][1] * fromY + m[1][2]);
            }
        };

        // Triangles over their first vertices.
        bool isFlat(const Frame &frame, const std::vector<uint64_t> &triangles)
        {
            const Vertex &first = frame.vertices[static_cast<uint32_t>(triangles[0])];
            for (const uint64_t t : triangles)
                for (uint32_t k = 0; k < 3u; ++k)
                    if (const Vertex &v = frame.vertices[static_cast<uint32_t>(t) + k]; std::fabs(v.q - first.q) > 1e-4f * first.q || std::memcmp(v.rgba, first.rgba, 4) != 0)
                        return false;
            return first.q > 0.0f;
        }

        // The affine that takes `from` to `to`, or false for a sliver.
        bool affine(const float from[3][2], const float to[3][2], float least, double out[2][3])
        {
            const double ax = from[1][0] - from[0][0], ay = from[1][1] - from[0][1], bx = from[2][0] - from[0][0], by = from[2][1] - from[0][1];
            const double area = ax * by - bx * ay;
            if (std::fabs(area) < least)
                return false;
            for (int c = 0; c < 2; ++c)
            {
                const double a = to[1][c] - to[0][c], b = to[2][c] - to[0][c];
                out[c][0] = (a * by - b * ay) / area;
                out[c][1] = (b * ax - a * bx) / area;
                out[c][2] = to[0][c] - out[c][0] * from[0][0] - out[c][1] * from[0][1];
            }
            return true;
        }

        bool findCard(const Frame &older, const std::vector<uint64_t> &was, const Frame &newer, const std::vector<uint64_t> &is, Card &card)
        {
            constexpr float kLeast = 128.0f; // the console's pixels: anything smaller goes as the rest does
            if (was.size() > 64u || is.size() > 64u || !isFlat(older, was) || !isFlat(newer, is))
                return false;
            const auto corners = [](const Vertex *v, float place[3][2], float texel[3][2])
            {
                for (int k = 0; k < 3; ++k)
                {
                    place[k][0] = v[k].x;
                    place[k][1] = v[k].y;
                    texel[k][0] = v[k].s / v[k].q;
                    texel[k][1] = v[k].t / v[k].q;
                }
            };
            const auto areaOf = [&](const Vertex *v) { return std::fabs((v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y)); };
            const Vertex *largest = nullptr;
            float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
            for (const uint64_t t : is)
            {
                const Vertex *v = &newer.vertices[static_cast<uint32_t>(t)];
                if (!largest || areaOf(v) > areaOf(largest))
                    largest = v;
                for (int k = 0; k < 3; ++k)
                {
                    left = std::min(left, v[k].x);
                    right = std::max(right, v[k].x);
                    top = std::min(top, v[k].y);
                    bottom = std::max(bottom, v[k].y);
                }
            }
            if (std::max(right - left, bottom - top) < kLeast)
                return false;
            float place[3][2], texel[3][2];
            corners(largest, place, texel);
            // The tile that takes it the least far: its neighbours show the same mirrored.
            float best = 0.35f * std::max(right - left, bottom - top);
            bool found = false;
            for (const uint64_t t : was)
            {
                const Vertex *o = &older.vertices[static_cast<uint32_t>(t)];
                float from[3][2], shows[3][2], there[3][2];
                corners(o, from, shows);
                double tile[2][3], whole[2][3];
                if (areaOf(o) < 256.0f || !affine(shows, from, 1e-4f, tile))
                    continue;
                float off = 0.0f;
                for (int k = 0; k < 3; ++k)
                {
                    for (int c = 0; c < 2; ++c)
                        there[k][c] = static_cast<float>(tile[c][0] * texel[k][0] + tile[c][1] * texel[k][1] + tile[c][2]);
                    off = std::max(off, length(there[k][0] - place[k][0], there[k][1] - place[k][1]));
                }
                if (off >= best || !affine(place, there, 256.0f, whole))
                    continue;
                best = off;
                found = true;
                std::memcpy(card.m, whole, sizeof(whole));
                card.z = o->z;
                card.q = o->q;
                std::memcpy(card.rgba, o->rgba, 4);
            }
            const double turned = card.m[0][0] * card.m[1][1] - card.m[0][1] * card.m[1][0];
            if (!found || turned < 0.25 || turned > 4.0)
                return false;
            // It is one thing only if the other tiles went that way too.
            uint32_t with = 0, apart = 0;
            for (const uint64_t t : is)
            {
                const Vertex *v = &newer.vertices[static_cast<uint32_t>(t)];
                if (areaOf(v) < 256.0f)
                    continue;
                corners(v, place, texel);
                bool agrees = false;
                for (size_t i = 0; i < was.size() && !agrees; ++i)
                {
                    const Vertex *o = &older.vertices[static_cast<uint32_t>(was[i])];
                    float from[3][2], shows[3][2];
                    corners(o, from, shows);
                    double tile[2][3];
                    agrees = areaOf(o) >= 256.0f && affine(shows, from, 1e-4f, tile);
                    for (int k = 0; k < 3 && agrees; ++k)
                    {
                        float x = 0.0f, y = 0.0f;
                        card.apply(place[k][0], place[k][1], x, y);
                        agrees = length(static_cast<float>(tile[0][0] * texel[k][0] + tile[0][1] * texel[k][1] + tile[0][2]) - x,
                                        static_cast<float>(tile[1][0] * texel[k][0] + tile[1][1] * texel[k][1] + tile[1][2]) - y) < 4.0f;
                    }
                }
                ++(agrees ? with : apart);
            }
            return with >= apart;
        }

        // How the triangles found of a thing went across the screen, from the newer picture to the older one: moved, turned and
        // stretched as one.
        struct Along
        {
            double count = 0.0;
            double apart = 0.0; // how far from where the camera says, all together
            double depth = 0.0; // the older Q over the newer one, on the whole
            double sum[5][5]{}; // of 1, x, y and where they were, against each other
            double m[2][3]{};

            void add(const Vertex &n, const Before &was, float fromCamera)
            {
                const double of[5] = {1.0, n.x - kCentreX, n.y - kCentreY, was.x - n.x, was.y - n.y};
                for (int a = 0; a < 5; ++a)
                    for (int b = 0; b < 5; ++b)
                        sum[a][b] += of[a] * of[b];
                depth += was.q / n.q;
                apart += fromCamera;
                count += 1.0;
            }

            bool solve()
            {
                depth /= count;
                // About the middle, and held a little so that a few in a row say nothing across it.
                const double x = sum[0][1] / count, y = sum[0][2] / count, held = count * 4.0;
                const double xx = sum[1][1] - x * sum[0][1] + held, yy = sum[2][2] - y * sum[0][2] + held, xy = sum[1][2] - x * sum[0][2];
                const double d = xx * yy - xy * xy;
                if (!(d > 0.0))
                    return false;
                for (int c = 0; c < 2; ++c)
                {
                    const double mean = sum[0][3 + c] / count, byX = sum[1][3 + c] - x * sum[0][3 + c], byY = sum[2][3 + c] - y * sum[0][3 + c];
                    m[c][0] = (byX * yy - byY * xy) / d;
                    m[c][1] = (byY * xx - byX * xy) / d;
                    m[c][2] = mean - m[c][0] * x - m[c][1] * y;
                }
                return true;
            }

            void apply(const Vertex &v, float &x, float &y) const
            {
                const double fromX = v.x - kCentreX, fromY = v.y - kCentreY;
                x = v.x + static_cast<float>(m[0][0] * fromX + m[0][1] * fromY + m[0][2]);
                y = v.y + static_cast<float>(m[1][0] * fromX + m[1][1] * fromY + m[1][2]);
            }
        };
    }

    // Bodies bend: while a hunter walks as the camera goes, an arm that goes elsewhere looks like a tile taken for another. But
    // the arm holds on to the shoulder in both pictures, by a side, and the wrong tile does not. Those that do get back the
    // triangle they had, so that no crack opens between them. Returns how many had none.
    uint32_t Matcher::keepWhole(const Frame &older, const Frame &newer, std::vector<Before> &before)
    {
        if (m_doubts.empty())
            return 0u;
        // The corners of the doubtful ones by where they are now, and what is known of each: two lists, of the doubtful triangles
        // that have it and of the older picture's vertices that are surely it.
        constexpr uint32_t kEnd = ~0u;
        const auto placeOf = [](const Vertex &v)
        {
            uint32_t bits[3];
            std::memcpy(&bits[0], &v.x, 4);
            std::memcpy(&bits[1], &v.y, 4);
            std::memcpy(&bits[2], &v.q, 4);
            return mix(mix(bits[0], bits[1]), bits[2]);
        };
        const auto together = [&](uint32_t a, uint32_t b)
        {
            const Vertex &va = older.vertices[a], &vb = older.vertices[b];
            return std::fabs(va.x - vb.x) < 0.01f && std::fabs(va.y - vb.y) < 0.01f && std::fabs(va.q - vb.q) <= 1e-4f * std::fabs(va.q);
        };
        size_t size = 64u;
        while (size < m_doubts.size() * 6u)
            size *= 2u;
        m_corners.assign(size, {0u, kEnd, kEnd});
        m_links.clear();
        const auto cornerOf = [&](const Vertex &v) -> Corner &
        {
            const uint64_t key = placeOf(v) | 1u; // 0 is an empty one
            size_t at = (key >> 7u) & (size - 1u);
            while (m_corners[at].key && m_corners[at].key != key)
                at = (at + 1u) & (size - 1u);
            return m_corners[at];
        };
        const auto add = [&](uint32_t &list, uint32_t what)
        {
            m_links.push_back({what, list});
            list = static_cast<uint32_t>(m_links.size()) - 1u;
        };
        for (uint32_t d = 0; d < m_doubts.size(); ++d)
            for (uint32_t k = 0; k < 3u; ++k)
            {
                const Vertex &v = newer.vertices[m_doubts[d].newer + k];
                Corner &corner = cornerOf(v);
                corner.key = placeOf(v) | 1u;
                add(corner.doubts, d);
            }
        for (uint32_t t = 0; t < m_chosen.size(); ++t)
            for (uint32_t k = 0; m_chosen[t] >= 0 && k < 3u; ++k)
                if (Corner &corner = cornerOf(newer.vertices[t * 3u + k]); corner.key)
                    add(corner.was, static_cast<uint32_t>(m_chosen[t]) + k);

        std::vector<uint8_t> taken(older.vertices.size() / 3u, 0);
        for (const int32_t c : m_chosen)
            if (c >= 0)
                taken[static_cast<uint32_t>(c) / 3u] = 1;
        uint32_t found = 0;
        std::vector<uint32_t> open(m_doubts.size());
        for (uint32_t d = 0; d < open.size(); ++d)
            open[d] = d;
        while (!open.empty())
        {
            const uint32_t d = open.back();
            open.pop_back();
            Doubt &doubt = m_doubts[d];
            if (doubt.settled)
                continue;
            uint32_t was = ~0u;
            for (uint32_t c = doubt.first; c < doubt.last && was == ~0u; ++c)
            {
                if (taken[m_could[c] / 3u])
                    continue;
                uint32_t holds = 0;
                bool apart = false;
                for (uint32_t k = 0; k < 3u; ++k)
                    if (const uint32_t sure = cornerOf(newer.vertices[doubt.newer + k]).was; sure != kEnd)
                    {
                        bool here = false;
                        for (uint32_t l = sure; l != kEnd && !here; l = m_links[l].next)
                            here = together(m_links[l].what, m_could[c] + k);
                        holds += here;
                        apart = apart || !here; // a tile and its reflection share a side, but not all
                    }
                if (holds > 1u && !apart)
                    was = m_could[c];
            }
            if (was == ~0u)
                continue;
            doubt.settled = true;
            m_sure[doubt.newer / 3u] = 1;
            m_chosen[doubt.newer / 3u] = static_cast<int32_t>(was);
            taken[was / 3u] = 1;
            found += !doubt.hasAnother;
            for (uint32_t k = 0; k < 3u; ++k)
            {
                put(before[doubt.newer + k], older.vertices[was + k], InSpace);
                Corner &corner = cornerOf(newer.vertices[doubt.newer + k]);
                add(corner.was, was + k);
                for (uint32_t l = corner.doubts; l != kEnd; l = m_links[l].next)
                    if (!m_doubts[m_links[l].what].settled)
                        open.push_back(m_links[l].what);
            }
        }
        return found;
    }

    // The vertices that are in the same place, by the first of them. It does not depend on the picture before, so another
    // thread does it while the camera is worked out.
    void Matcher::findCorners(const Frame &newer)
    {
        size_t size = 1024u;
        while (size < newer.vertices.size() * 2u)
            size *= 2u;
        m_first.assign(size, kNone);
        m_corner.assign(newer.vertices.size(), kNone);
        for (const Packet &p : newer.packets)
        {
            if (!p.solid || !p.perspective)
                continue;
            for (uint32_t v = p.first; v < p.first + p.count; ++v)
            {
                const Vertex &at = newer.vertices[v];
                uint32_t bits[2];
                std::memcpy(&bits[0], &at.x, 4);
                std::memcpy(&bits[1], &at.y, 4);
                size_t slot = static_cast<size_t>(mix(bits[0], bits[1]) >> 7u) & (size - 1u);
                const auto here = [&](uint32_t other)
                {
                    const Vertex &o = newer.vertices[other];
                    return o.x == at.x && o.y == at.y && o.q == at.q;
                };
                while (m_first[slot] != kNone && !here(m_first[slot]))
                    slot = (slot + 1u) & (size - 1u);
                if (m_first[slot] == kNone)
                    m_first[slot] = v;
                m_corner[v] = m_first[slot];
            }
        }
    }

    // What meets at a corner in the newer picture met there before. This finds the corners where the triangles say otherwise:
    // a crack would open there.
    void Matcher::findTorn(const Frame &newer, const std::vector<Before> &before)
    {
        m_first.assign(newer.vertices.size(), kNone);
        m_next.assign(newer.vertices.size(), kNone);
        m_meets.assign(newer.vertices.size(), kNone);
        m_torn.clear();
        for (uint32_t v = 0; v < m_corner.size(); ++v)
        {
            if (m_corner[v] == kNone || before[v].how != static_cast<float>(InSpace))
                continue;
            uint32_t &first = m_first[m_corner[v]];
            if (first == kNone)
                first = v;
            m_meets[v] = first;
            if (first == v)
                continue;
            if (!agree(before[first], before[v]) && (m_torn.empty() || m_torn.back() != first))
                m_torn.push_back(first);
            m_next[v] = m_next[first];
            m_next[first] = v;
        }
        std::sort(m_torn.begin(), m_torn.end());
        m_torn.erase(std::unique(m_torn.begin(), m_torn.end()), m_torn.end());
    }

    // Of the parts of a body that do not hold together as they were found, all but the largest are in doubt: a leg taken for the
    // other one.
    void Matcher::doubtSmaller(const std::vector<Before> &before)
    {
        m_partOf.resize(m_sure.size());
        for (uint32_t t = 0; t < m_partOf.size(); ++t)
            m_partOf[t] = t;
        const auto partOf = [&](uint32_t t)
        {
            while (m_partOf[t] != t)
                t = m_partOf[t] = m_partOf[m_partOf[t]];
            return t;
        };
        for (const uint32_t first : m_first)
            for (uint32_t a = first; a != kNone; a = m_next[a])
                if (m_sure[a / 3u])
                    for (uint32_t b = m_next[a]; b != kNone; b = m_next[b])
                        if (m_sure[b / 3u] && agree(before[a], before[b]))
                        {
                            m_partOf[partOf(b / 3u)] = partOf(a / 3u);
                            break; // and that one with the next
                        }
        m_partSize.assign(m_sure.size(), 0u);
        for (uint32_t t = 0; t < m_partOf.size(); ++t)
            m_partSize[partOf(t)] += m_sure[t];
        m_partDoubted.assign(m_sure.size(), 0);
        for (const uint32_t first : m_torn)
        {
            uint32_t largest = kNone;
            for (uint32_t v = first; v != kNone; v = m_next[v])
                if (m_sure[v / 3u])
                    if (const uint32_t part = partOf(v / 3u); largest == kNone || m_partSize[part] > m_partSize[largest])
                        largest = part;
            for (uint32_t v = first; v != kNone; v = m_next[v])
                if (m_sure[v / 3u])
                    if (const uint32_t part = partOf(v / 3u); part != largest)
                        m_partDoubted[part] = 1;
        }
        for (uint32_t t = 0; t < m_partOf.size(); ++t)
            m_partSize[t] = m_sure[t] && m_partDoubted[partOf(t)] ? 1u : 0u; // not in m_partOf: partOf still reads it
        m_partOf.swap(m_partSize);
    }

    // One with no partner goes with those it holds on to that have one, and takes along the next.
    void Matcher::goAlong(const Frame &newer, std::vector<Before> &before)
    {
        for (int round = 0; round < 4; ++round)
        {
            m_torn.clear(); // the triangles this round places
            for (const Doubt &d : m_doubts)
            {
                if (m_sure[d.newer / 3u])
                    continue;
                uint32_t sure[3];
                float byX = 0.0f, byY = 0.0f, byQ = 0.0f, count = 0.0f;
                for (uint32_t k = 0; k < 3u; ++k)
                {
                    const uint32_t v = d.newer + k;
                    sure[k] = kNone;
                    for (uint32_t o = m_meets[v] == kNone ? kNone : m_meets[v] & ~kTorn; o != kNone && sure[k] == kNone; o = m_next[o])
                        if (m_sure[o / 3u])
                            sure[k] = o;
                    if (sure[k] == kNone)
                        continue;
                    byX += before[sure[k]].x - before[v].x;
                    byY += before[sure[k]].y - before[v].y;
                    byQ += before[sure[k]].q / newer.vertices[v].q;
                    count += 1.0f;
                }
                if (count == 0.0f)
                    continue;
                for (uint32_t k = 0; k < 3u; ++k)
                {
                    Before &b = before[d.newer + k];
                    if (sure[k] != kNone)
                    {
                        const Before &o = before[sure[k]];
                        b.x = o.x;
                        b.y = o.y;
                        b.z = o.z;
                        b.q = o.q;
                        continue;
                    }
                    b.x += byX / count;
                    b.y += byY / count;
                    b.q = newer.vertices[d.newer + k].q * byQ / count;
                }
                m_torn.push_back(d.newer / 3u);
            }
            if (m_torn.empty())
                return;
            for (const uint32_t t : m_torn)
                m_sure[t] = 1;
        }
    }

    Report Matcher::match(const Frame &older, const Frame &newer, std::vector<Before> &before)
    {
        Report report;
        before.resize(newer.vertices.size());
        m_beside.give([&] { findCorners(newer); });
        m_crew.split(before.size(), 16384u, [&](size_t first, size_t last)
        {
            for (size_t i = first; i < last; ++i)
                put(before[i], newer.vertices[i], Still);
        });
        m_partner.assign(newer.packets.size(), -1);
        m_taken.assign(older.packets.size(), 0);

        std::unordered_map<uint64_t, Group> groups;
        groups.reserve(older.packets.size());
        std::unordered_map<uint64_t, std::vector<uint32_t>> marks; // the older picture's 2D
        for (uint32_t i = 0; i < older.packets.size(); ++i)
            if (older.packets[i].solid)
                groups[keyOf(older.packets[i])].packets.push_back(i);
            else
                marks[keyOfMark(older, older.packets[i], 0, 0)].push_back(i);
        std::vector<Group *> groupOf(newer.packets.size(), nullptr);
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
            if (const auto it = newer.packets[j].solid ? groups.find(keyOf(newer.packets[j])) : groups.end(); it != groups.end())
            {
                groupOf[j] = &it->second;
                ++it->second.newer;
            }

        // In the order they were drawn: first those there are as many of as before.
        const auto pairInOrder = [&](uint32_t j)
        {
            Group &g = *groupOf[j];
            for (uint32_t c = g.cursor; c < g.packets.size(); ++c)
            {
                const uint32_t i = g.packets[c];
                if (m_taken[i] || !samePacket(older, older.packets[i], newer, newer.packets[j]))
                    continue;
                m_partner[j] = static_cast<int32_t>(i);
                m_taken[i] = 1;
                if (c == g.cursor)
                    ++g.cursor;
                return;
            }
        };
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
            if (groupOf[j] && groupOf[j]->newer == groupOf[j]->packets.size())
                pairInOrder(j);

        // The camera, from a few vertices of each packet found.
        std::vector<Sample> samples;
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            const Packet &p = newer.packets[j];
            if (m_partner[j] < 0 || !p.perspective)
                continue;
            const Packet &o = older.packets[static_cast<size_t>(m_partner[j])];
            for (const uint32_t i : {0u, p.count / 2u, p.count - 1u})
            {
                const Vertex &a = older.vertices[o.first + i], &b = newer.vertices[p.first + i];
                if (a.q > 0.0f && b.q > 0.0f)
                    samples.push_back({&a, &b, sizeInSpace(&newer.vertices[p.first + i / 3u * 3u]), 1.0f});
            }
        }
        Camera camera;
        report.camera = findCamera(samples, camera, report.cameraAgrees);
        // Near a wall few things tell, and tiles taken for the next ones may win. The camera seldom changes its way at once,
        // so what it did last is another place to begin at.
        if (report.cameraAgrees < 0.9f && m_motion[12] > 0.0)
        {
            Camera last, other;
            std::memcpy(last.m, m_motion, sizeof(last.m));
            last.depth = m_motion[12];
            float agrees = 0.0f;
            if (findCamera(samples, other, agrees, &last) && agrees > report.cameraAgrees)
            {
                camera = other;
                report.camera = true;
                report.cameraAgrees = agrees;
            }
        }
        m_motion[12] = report.camera ? camera.depth : 0.0;
        std::memcpy(m_motion, camera.m, sizeof(camera.m));

        // Where the camera says each vertex of the newer picture was, and its Q.
        m_expected.resize(newer.vertices.size());
        m_crew.split(newer.vertices.size(), 8192u, [&](size_t first, size_t last)
        {
            for (size_t i = first; i < last; ++i)
            {
                const Vertex &v = newer.vertices[i];
                Expected &e = m_expected[i];
                if (!report.camera || !(v.q > 0.0f) || !camera.apply(v, e.x, e.y, e.q))
                    e = {v.x, v.y, v.q};
            }
        });
        const auto expected = [&](const Vertex &v, float &x, float &y)
        {
            const Expected &e = m_expected[static_cast<size_t>(&v - newer.vertices.data())];
            x = e.x;
            y = e.y;
            return e.q;
        };
        // One of several alike that is not where it should be: something came as something else went, and the order lied.
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            const Packet &p = newer.packets[j];
            if (m_partner[j] < 0 || !p.solid || !report.camera || groupOf[j]->packets.size() < 2u)
                continue;
            const uint32_t i = static_cast<uint32_t>(m_partner[j]);
            const Vertex &o = older.vertices[older.packets[i].first + p.count / 2u];
            float x = 0.0f, y = 0.0f;
            expected(newer.vertices[p.first + p.count / 2u], x, y);
            if (length(o.x - x, o.y - y) > 8.0f)
            {
                m_partner[j] = -1;
                m_taken[i] = 0;
            }
        }
        // Those that came or went: the one nearest to where the camera says it was.
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            if (m_partner[j] >= 0 || !groupOf[j] || !newer.packets[j].solid)
                continue;
            const Packet &p = newer.packets[j];
            const Vertex &v = newer.vertices[p.first + p.count / 2u];
            float x = 0.0f, y = 0.0f, best = 96.0f;
            expected(v, x, y);
            int32_t found = -1;
            for (const uint32_t i : groupOf[j]->packets)
            {
                if (m_taken[i])
                    continue;
                const Vertex &o = older.vertices[older.packets[i].first + p.count / 2u];
                const float off = length(o.x - x, o.y - y);
                if (off < best && samePacket(older, older.packets[i], newer, p))
                {
                    best = off;
                    found = static_cast<int32_t>(i);
                }
            }
            if (found >= 0)
            {
                m_partner[j] = found;
                m_taken[static_cast<size_t>(found)] = 1;
            }
        }

        // 2D: in the order it is drawn, from the last one found on.
        uint32_t mark = 0;
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            if (newer.packets[j].solid)
                continue;
            const uint32_t all = static_cast<uint32_t>(older.packets.size());
            uint32_t soonest = all;
            for (int near = 0; near < 9; ++near)
                if (const auto it = marks.find(keyOfMark(newer, newer.packets[j], near % 3 - 1, near / 3 - 1)); it != marks.end())
                    for (const uint32_t i : it->second)
                        if (const uint32_t later = (i + all - mark) % all; later < soonest && !m_taken[i] && sameMark(older, older.packets[i], newer, newer.packets[j]) &&
                            sameMotion(older, older.vertices[older.packets[i].first], newer, newer.vertices[newer.packets[j].first]))
                            soonest = later;
            if (soonest == all)
                continue;
            const uint32_t found = (mark + soonest) % all;
            m_partner[j] = static_cast<int32_t>(found);
            m_taken[found] = 1;
            mark = (found + 1u) % all;
        }

        // z = a + b q, for what has no partner.
        double depthSlope = 1.0;
        if (!samples.empty())
        {
            const auto [near, far] = std::minmax_element(samples.begin(), samples.end(), [](const Sample &a, const Sample &b) { return a.newer->q < b.newer->q; });
            if (far->newer->q > near->newer->q * 1.001f)
                depthSlope = (static_cast<double>(far->newer->z) - near->newer->z) / (static_cast<double>(far->newer->q) - near->newer->q);
        }
        const auto follow = [&](const Vertex *v, Before *b, bool perspective, Report &counts)
        {
            Before moved[3];
            for (int k = 0; k < 3; ++k)
            {
                put(moved[k], v[k], InSpace);
                if (!perspective || !report.camera || !(v[k].q > 0.0f) || !camera.apply(v[k], moved[k].x, moved[k].y, moved[k].q))
                {
                    ++counts.still;
                    return;
                }
                moved[k].z = v[k].z + static_cast<float>(depthSlope * (static_cast<double>(moved[k].q) - v[k].q));
            }
            std::memcpy(b, moved, sizeof(moved));
            ++counts.followed;
        };

        // How far a triangle of the older picture is from where `n` should have been: its farthest corner. One corner says
        // little: tiles that show the same meet at them.
        const auto away = [&](const Vertex *o, const Vertex *n, float ownX, float ownY)
        {
            float farthest = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
                float x = 0.0f, y = 0.0f;
                expected(n[k], x, y);
                farthest = std::max(farthest, length(o[k].x - x - ownX, o[k].y - y - ownY));
            }
            return farthest;
        };

        // Of a packet's triangles that show the same as `n`, the one nearest to where it should have been, and how many
        // there are.
        const auto nearest = [&](const Vertex *n, const Packet &in, float ownX, float ownY)
        {
            float best = 1e30f;
            std::pair<int32_t, uint32_t> found{-1, 0u};
            for (uint32_t c = in.first; c < in.first + in.count; c += 3u)
            {
                const Vertex *o = &older.vertices[c];
                if (!sameTriangle(o, n))
                    continue;
                ++found.second;
                if (const float off = away(o, n, ownX, ownY); off < best)
                {
                    best = off;
                    found.first = static_cast<int32_t>(c);
                }
            }
            return found;
        };

        // The place itself, by texture: what mostly goes just as the camera says, or nothing says otherwise. Its triangles have
        // nowhere of their own to go, so one that seems to is another tile that shows the same, maybe of another packet.
        struct Place
        {
            uint32_t with = 0, apart = 0;
            std::vector<uint64_t> older, newer; // its triangles: how they look, as orderOf says, over their first vertex
            bool isCard = false;
            Card card;
        };
        std::unordered_map<uint32_t, Place> places;
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            const Packet &p = newer.packets[j];
            if (!report.camera || !p.solid || !p.perspective || !p.texture)
                continue;
            Place &place = places[p.texture];
            for (uint32_t i = 0; i < p.count; i += 3u)
                place.newer.push_back(p.first + i);
            if (m_partner[j] < 0)
                continue;
            const Packet &o = older.packets[static_cast<size_t>(m_partner[j])];
            for (const uint32_t i : {0u, p.count / 2u, p.count - 1u})
            {
                float x = 0.0f, y = 0.0f;
                expected(newer.vertices[p.first + i], x, y);
                const Vertex &at = older.vertices[o.first + i];
                ++(length(at.x - x, at.y - y) < 2.0f ? place.with : place.apart);
            }
        }
        for (const Packet &p : older.packets)
            if (const auto it = p.solid && p.perspective ? places.find(p.texture) : places.end(); it != places.end())
                for (uint32_t i = 0; i < p.count; i += 3u)
                    it->second.older.push_back(p.first + i);
        const auto alikeIn = [](const std::vector<uint64_t> &in, float look)
        {
            const float close = 0.02f + 1e-4f * std::fabs(look);
            const auto from = std::lower_bound(in.begin(), in.end(), static_cast<uint64_t>(orderOf(look - close)) << 32u);
            const uint64_t last = static_cast<uint64_t>(orderOf(look + close)) << 32u | 0xFFFFFFFFu;
            auto to = from;
            while (to != in.end() && *to <= last)
                ++to;
            return std::pair(from, to);
        };

        std::vector<Place *> bySize;
        for (auto &[texture, place] : places)
            bySize.push_back(&place);
        std::sort(bySize.begin(), bySize.end(), [](const Place *a, const Place *b) { return a->older.size() + a->newer.size() > b->older.size() + b->newer.size(); });
        m_crew.each(bySize.size(), [&](size_t i)
        {
            Place &place = *bySize[i];
            place.isCard = !place.older.empty() && findCard(older, place.older, newer, place.newer, place.card);
            for (uint64_t &t : place.older)
                t |= static_cast<uint64_t>(orderOf(lookOf(&older.vertices[t]))) << 32u;
            for (uint64_t &t : place.newer)
                t |= static_cast<uint64_t>(orderOf(lookOf(&newer.vertices[t]))) << 32u;
            std::sort(place.older.begin(), place.older.end());
            std::sort(place.newer.begin(), place.newer.end());
        });
        std::unordered_map<uint32_t, Card> cards;
        for (const auto &[texture, place] : places)
            if (place.isCard)
                cards.emplace(texture, place.card);

        m_chosen.assign(newer.vertices.size() / 3u, -1);
        m_sure.assign(newer.vertices.size() / 3u, 0);
        m_doubts.clear();
        m_could.clear();
        std::vector<uint8_t> ofPlace(newer.packets.size(), 0);
        // Which of the older picture's triangles each could be. This goes in order: what one packet takes, the next cannot.
        m_triangles.assign(newer.vertices.size() / 3u, -1);
        std::vector<const Packet *> fromOf(newer.packets.size(), nullptr); // the older picture's
        uint32_t next = 0; // where to look in the older picture for a packet that changed
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            const Packet &p = newer.packets[j];
            if (!p.solid)
                continue;
            if (m_partner[j] >= 0)
            {
                fromOf[j] = &older.packets[static_cast<size_t>(m_partner[j])];
                next = static_cast<uint32_t>(m_partner[j]) + 1u;
                continue;
            }
            if (!p.texture)
                continue;
            // It lost or gained a few triangles.
            const uint32_t count = p.count / 3u;
            int32_t *triangles = m_triangles.data() + p.first / 3u;
            for (uint32_t i = next; i < older.packets.size() && i < next + 8u; ++i)
            {
                const Packet &o = older.packets[i];
                if (m_taken[i] || o.texture != p.texture || o.kind != p.kind)
                    continue;
                uint32_t found = 0;
                for (uint32_t k = 0; k < count; ++k)
                    found += (triangles[k] = nearest(&newer.vertices[p.first + k * 3u], o, 0.0f, 0.0f).first) >= 0;
                if (found * 2u >= count)
                {
                    fromOf[j] = &o;
                    m_taken[i] = 1;
                    next = i + 1u;
                    break;
                }
                std::fill_n(triangles, count, -1);
            }
        }

        // The packets in parts, each with its own of what is counted and listed. Put together in order they are as if one had
        // done them all.
        struct Part
        {
            uint32_t begin = 0, end = 0, solid = 0, matched = 0;
            Report report;
            std::vector<Doubt> doubts;
            std::vector<uint32_t> could;
            std::vector<float> dx, dy, moves;
        };
        std::vector<Part> parts(m_crew.hands() > 1u ? m_crew.hands() * 4u : 1u);
        for (size_t i = 0, vertices = 0, j = 0; i < parts.size(); ++i)
        {
            parts[i].begin = static_cast<uint32_t>(j);
            for (; j < newer.packets.size() && (i + 1u == parts.size() || vertices < newer.vertices.size() * (i + 1u) / parts.size()); ++j)
                vertices += newer.packets[j].count;
            parts[i].end = static_cast<uint32_t>(j);
        }
        const auto matchPart = [&](Part &part)
        {
            auto &[begin, end_, solid, matched, counts, doubts, could, dx, dy, moves] = part;
            for (uint32_t j = begin; j < end_; ++j)
            {
                const Packet &p = newer.packets[j];
                const Vertex *v = &newer.vertices[p.first];
                Before *b = &before[p.first];
                if (!p.solid)
                {
                    if (m_partner[j] < 0)
                        continue;
                    const Vertex *o = &older.vertices[older.packets[static_cast<size_t>(m_partner[j])].first];
                    for (uint32_t i = 0; i < p.count; ++i)
                        put(b[i], o[i], Straight);
                    continue;
                }
                const uint32_t count = p.count / 3u;
                solid += count;
                int32_t *triangles = m_triangles.data() + p.first / 3u;
                const Packet *from = fromOf[j];
                // Near the viewer the VU1 cuts triangles, and the corners of a cut are not the same points each time.
                if (m_partner[j] >= 0)
                    for (uint32_t i = 0; i < count; ++i)
                        if (!p.texture || sameTriangle(&older.vertices[from->first + i * 3u], &v[i * 3u]))
                            triangles[i] = static_cast<int32_t>(from->first + i * 3u);

                // What the game holds before the viewer goes as a whole.
                if (const auto card = p.perspective ? cards.find(p.texture) : cards.end(); card != cards.end())
                {
                    matched += count;
                    for (uint32_t i = 0; i < p.count; ++i)
                    {
                        Vertex was = v[i];
                        card->second.apply(v[i].x, v[i].y, was.x, was.y);
                        was.z = card->second.z;
                        was.q = card->second.q;
                        std::memcpy(was.rgba, card->second.rgba, 4);
                        put(b[i], was, InSpace);
                    }
                    std::fill_n(m_sure.begin() + p.first / 3u, count, uint8_t{1});
                    continue;
                }

                const auto found = p.perspective ? places.find(p.texture) : places.end();
                Place *place = found != places.end() && found->second.with >= found->second.apart ? &found->second : nullptr;
                ofPlace[j] = place != nullptr;

                // How far the packet went on its own.
                float ownX = 0.0f, ownY = 0.0f;
                const auto findOwn = [&]
                {
                    dx.clear();
                    dy.clear();
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        if (triangles[i] < 0)
                            continue;
                        float x = 0.0f, y = 0.0f;
                        expected(v[i * 3u], x, y);
                        const Vertex &o = older.vertices[static_cast<size_t>(triangles[i])];
                        dx.push_back(o.x - x);
                        dy.push_back(o.y - y);
                    }
                    ownX = dx.empty() ? 0.0f : median(dx);
                    ownY = dy.empty() ? 0.0f : median(dy);
                    return !dx.empty();
                };
                bool believable = findOwn();
                if (believable)
                {
                    // Tiles alike, all taken for the one beside them?
                    if (from && p.texture && length(ownX, ownY) > 3.0f)
                    {
                        for (uint32_t k = 0; k < count; ++k)
                            if (const int32_t there = nearest(&v[k * 3u], *from, 0.0f, 0.0f).first; there >= 0)
                                triangles[k] = there;
                        findOwn();
                    }
                    if (place)
                        ownX = ownY = 0.0f;
                    believable = length(ownX, ownY) < (groupOf[j] && groupOf[j]->packets.size() > 1u ? 96.0f : 192.0f);
                }
                for (uint32_t i = 0; i < count; ++i)
                {
                    const Vertex *n = &v[i * 3u];
                    const Vertex *o = believable && triangles[i] >= 0 ? &older.vertices[static_cast<size_t>(triangles[i])] : nullptr;
                    if (place)
                    {
                        if (!o || away(o, n, 0.0f, 0.0f) > 2.0f)
                        {
                            uint32_t alike = 0, now = 0;
                            float best = 1e30f;
                            const Vertex *there = nullptr;
                            const float look = lookOf(n);
                            for (auto [c, end] = alikeIn(place->older, look); c != end; ++c)
                                if (const Vertex *t = &older.vertices[static_cast<uint32_t>(*c)]; sameTriangle(t, n))
                                {
                                    ++alike;
                                    if (const float off = away(t, n, 0.0f, 0.0f); off < best)
                                    {
                                        best = off;
                                        there = t;
                                    }
                                }
                            if (best >= 2.0f && alike < 2u)
                                for (auto [c, end] = alikeIn(place->newer, look); c != end && now < 2u; ++c)
                                    now += sameTriangle(&newer.vertices[static_cast<uint32_t>(*c)], n);
                            if (best < 2.0f)
                                o = there;
                            else if (std::max(alike, now) > 1u)
                                o = nullptr;
                        }
                    }
                    const Vertex *own = believable && triangles[i] >= 0 ? &older.vertices[static_cast<size_t>(triangles[i])] : nullptr;
                    if (o)
                    {
                        float x = 0.0f, y = 0.0f;
                        const float q = expected(*n, x, y);
                        const float size = std::max({std::fabs(n[1].x - n[0].x), std::fabs(n[2].x - n[0].x), std::fabs(n[1].y - n[0].y), std::fabs(n[2].y - n[0].y)});
                        float off = away(o, n, ownX, ownY);
                        const float little = 4.0f + 0.35f * size;
                        if (off > little && from && p.texture)
                        {
                            // Ground is tiles that show the same, one beside another: only the one in its place will do.
                            const auto [index, alike] = nearest(n, *from, ownX, ownY);
                            if (alike > 1u)
                            {
                                o = &older.vertices[static_cast<size_t>(index)];
                                off = away(o, n, ownX, ownY);
                                if (off > little)
                                    o = nullptr;
                            }
                        }
                        // A triangle that went elsewhere, or much nearer or farther, is another one: a particle used again,
                        // or the next tree.
                        if (off > 24.0f + std::min(2.0f * size, 160.0f) || (o && p.perspective && std::fabs(o->q - q) > 0.3f * q))
                            o = nullptr;
                    }
                    if (p.perspective && (own ? o != own : o != nullptr))
                    {
                        // Not another thing altogether: as below, but that this one was seen to be elsewhere.
                        const auto mayBe = [&](const Vertex *t)
                        {
                            const float size = std::max({std::fabs(n[1].x - n[0].x), std::fabs(n[2].x - n[0].x), std::fabs(n[1].y - n[0].y), std::fabs(n[2].y - n[0].y)});
                            float x = 0.0f, y = 0.0f;
                            const float q = expected(*n, x, y);
                            if (away(t, n, 0.0f, 0.0f) <= 24.0f + std::min(2.0f * size, 160.0f) && std::fabs(t->q - q) <= 0.3f * q)
                                could.push_back(static_cast<uint32_t>(t - older.vertices.data()));
                        };
                        const uint32_t first = static_cast<uint32_t>(could.size());
                        if (own)
                            mayBe(own);
                        if (own && from && p.texture) // or another side of the same thing
                            for (uint32_t c = from->first; c < from->first + from->count; c += 3u)
                                if (const Vertex *t = &older.vertices[c]; t != own && sameTriangle(t, n))
                                    mayBe(t);
                        if (!own && place)
                            for (auto [c, end] = alikeIn(place->older, lookOf(n)); c != end; ++c)
                                if (const Vertex *t = &older.vertices[static_cast<uint32_t>(*c)]; sameTriangle(t, n))
                                    mayBe(t);
                        if (o)
                            could.push_back(static_cast<uint32_t>(o - older.vertices.data()));
                        doubts.push_back({p.first + i * 3u, first, static_cast<uint32_t>(could.size()), o != nullptr});
                    }
                    else if (o)
                        m_chosen[p.first / 3u + i] = static_cast<int32_t>(o - older.vertices.data());
                    if (!o)
                    {
                        follow(n, &b[i * 3u], p.perspective, counts);
                        continue;
                    }
                    ++matched;
                    m_sure[p.first / 3u + i] = 1;
                    moves.push_back(length(o->x - n->x, o->y - n->y));
                    bool space = p.perspective;
                    for (int k = 0; k < 3; ++k)
                        space = space && o[k].q > 0.0f && n[k].q > 0.0f;
                    for (int k = 0; k < 3; ++k)
                        put(b[i * 3u + static_cast<uint32_t>(k)], o[k], space ? InSpace : Straight);
                }
            }
        };
        m_crew.each(parts.size(), [&](size_t i) { matchPart(parts[i]); });
        uint32_t solid = 0, matched = 0;
        std::vector<float> moves;
        for (const Part &part : parts)
        {
            solid += part.solid;
            matched += part.matched;
            report.followed += part.report.followed;
            report.still += part.report.still;
            const uint32_t before = static_cast<uint32_t>(m_could.size());
            for (Doubt d : part.doubts)
            {
                d.first += before;
                d.last += before;
                m_doubts.push_back(d);
            }
            m_could.insert(m_could.end(), part.could.begin(), part.could.end());
            moves.insert(moves.end(), part.moves.begin(), part.moves.end());
        }

        const uint32_t kept = keepWhole(older, newer, before);
        matched += kept;
        report.followed -= std::min(report.followed, kept);
        // One of several alike that holds on to nothing sure: all of them go with the camera, and stay together.
        for (const Doubt &d : m_doubts)
            if (d.hasAnother && !d.settled)
            {
                follow(&newer.vertices[d.newer], &before[d.newer], true, report);
                m_sure[d.newer / 3u] = 0;
            }

        // A blow takes a weapon far in one picture, and turns it: its small triangles go farther from the rest than they may.
        // They are looked for again where the others of their packet, or of those beside it, say; and go along if they are not there.
        std::vector<uint32_t> loose;
        const auto addTo = [&](Along &along, const Packet &p)
        {
            for (uint32_t v = p.first; v < p.first + p.count; ++v)
                if (m_sure[v / 3u] && newer.vertices[v].q > 0.0f)
                    along.add(newer.vertices[v], before[v], length(before[v].x - m_expected[v].x, before[v].y - m_expected[v].y));
        };
        for (uint32_t j = 0; j < newer.packets.size(); ++j)
        {
            const Packet &p = newer.packets[j];
            if (!report.camera || !p.solid || !p.perspective || ofPlace[j])
                continue;
            const auto look = places.find(p.texture);
            if (look == places.end() || cards.contains(p.texture))
                continue;
            loose.clear();
            for (uint32_t v = p.first; v < p.first + p.count; v += 3u)
                if (!m_sure[v / 3u])
                    loose.push_back(v);
            for (int round = 0; round < 4 && !loose.empty(); ++round)
            {
                Along along;
                addTo(along, p);
                for (uint32_t beside = 1; beside < 4u && along.count < 9.0; ++beside)
                    for (const uint32_t other : {j - beside, j + beside})
                        if (other < newer.packets.size() && newer.packets[other].texture == p.texture && newer.packets[other].kind == p.kind && !ofPlace[other])
                            addTo(along, newer.packets[other]);
                if (along.count < 6.0 || along.apart < 4.0 * along.count || !along.solve())
                    break; // or it stands in the world, and the camera knows better
                size_t left = 0;
                for (const uint32_t v : loose)
                {
                    const Vertex *n = &newer.vertices[v];
                    float x[3], y[3];
                    for (int k = 0; k < 3; ++k)
                        along.apply(n[k], x[k], y[k]);
                    const float size = std::max({std::fabs(n[1].x - n[0].x), std::fabs(n[2].x - n[0].x), std::fabs(n[1].y - n[0].y), std::fabs(n[2].y - n[0].y)});
                    float best = 8.0f + std::min(0.5f * size, 40.0f) + 0.15f * length(x[0] - n->x, y[0] - n->y);
                    const Vertex *was = nullptr;
                    for (auto [c, end] = alikeIn(look->second.older, lookOf(n)); c != end; ++c)
                    {
                        const Vertex *t = &older.vertices[static_cast<uint32_t>(*c)];
                        if (!sameTriangle(t, n) || std::fabs(t->q - n->q * static_cast<float>(along.depth)) > 0.3f * n->q)
                            continue;
                        float off = 0.0f;
                        for (int k = 0; k < 3; ++k)
                            off = std::max(off, length(t[k].x - x[k], t[k].y - y[k]));
                        if (off < best)
                        {
                            best = off;
                            was = t;
                        }
                    }
                    if (!was)
                    {
                        loose[left++] = v;
                        continue;
                    }
                    for (uint32_t k = 0; k < 3u; ++k)
                        put(before[v + k], was[k], InSpace);
                    m_sure[v / 3u] = 1;
                    ++matched;
                    report.followed -= std::min(report.followed, 1u);
                }
                const bool more = left < loose.size();
                loose.resize(left);
                if (more)
                    continue;
                for (const uint32_t v : loose)
                    for (uint32_t k = 0; k < 3u; ++k)
                    {
                        const Vertex &n = newer.vertices[v + k];
                        Before &b = before[v + k];
                        put(b, n, InSpace);
                        along.apply(n, b.x, b.y);
                        b.q = n.q * static_cast<float>(along.depth);
                        b.z = n.z + static_cast<float>(depthSlope * (static_cast<double>(b.q) - n.q));
                    }
                break;
            }
        }

        m_beside.finish();
        findTorn(newer, before);
        if (!m_torn.empty())
        {
            doubtSmaller(before);
            for (const uint32_t first : m_torn)
                m_meets[first] |= kTorn;
            m_doubts.clear();
            m_could.clear();
            for (const Packet &p : newer.packets)
            {
                const auto found = p.solid && p.perspective ? places.find(p.texture) : places.end();
                if (found == places.end())
                    continue;
                // Those with no partner too, where one of them is at such a corner.
                bool torn = false;
                for (uint32_t v = p.first; v < p.first + p.count && !torn; ++v)
                    torn = !m_sure[v / 3u] && m_meets[v] != kNone && m_meets[m_meets[v] & ~kTorn] & kTorn;
                for (uint32_t v = p.first; v < p.first + p.count; v += 3u)
                {
                    if (!m_partOf[v / 3u] && (!torn || m_sure[v / 3u]))
                        continue;
                    const uint32_t first = static_cast<uint32_t>(m_could.size());
                    for (auto [c, end] = alikeIn(found->second.older, lookOf(&newer.vertices[v])); c != end; ++c)
                        if (const uint32_t t = static_cast<uint32_t>(*c); sameTriangle(&older.vertices[t], &newer.vertices[v]))
                            m_could.push_back(t);
                    m_chosen[v / 3u] = -1;
                    m_doubts.push_back({v, first, static_cast<uint32_t>(m_could.size()), m_sure[v / 3u] != 0});
                }
            }
            const uint32_t held = keepWhole(older, newer, before);
            matched += held;
            report.followed -= std::min(report.followed, held);
            goAlong(newer, before);
        }
        report.matched = solid ? static_cast<float>(matched) / static_cast<float>(solid) : 1.0f;
        if (solid)
        {
            const double *turn = camera.m[2];
            if (report.matched < 0.5f)
                report.cut = "another scene";
            else if (report.camera && turn[2] < 0.8)
                report.cut = "the camera turned at once";
            else if (report.camera && std::hypot(camera.m[0][3] / kCentreX, camera.m[1][3] / kCentreX, turn[3]) > 0.4)
                report.cut = "the camera moved at once";
            else if (!report.camera && !moves.empty() && median(moves) > 64.0f)
                report.cut = "everything moved at once";
        }
        return report;
    }
}
