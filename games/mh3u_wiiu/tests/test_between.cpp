// The pictures between two of 3 Ultimate's (platforms/wiiu/runtime/between.hpp).
#include "between.hpp"

#include "check.hpp"

using namespace mhf::wiiu::between;

namespace {
// A camera at `x`, `y`, 1500 away, turned by `angle` around the vertical, with the game's projection.
void put_camera(Rows& m, float angle, float x, float y) {
    const float c = std::cos(angle), s = std::sin(angle), eye[3] = {x, y, 1500};
    const float view[3][3] = {{c, 0, -s}, {0, 1, 0}, {s, 0, c}};
    for (size_t r = 0; r < 3; ++r) {
        float moved = 0;
        for (size_t k = 0; k < 3; ++k) m[78 + r][k] = view[r][k], moved -= view[r][k] * eye[k];
        m[78 + r][3] = moved;
    }
    for (size_t k = 0; k < 4; ++k) m[0][k] = 1.2f * m[78][k], m[1][k] = 2.14f * m[79][k], m[2][k] = -m[80][k] - (k == 3 ? 16 : 0), m[3][k] = -m[80][k];
    for (size_t k = 0; k < 3; ++k) m[92][k] = eye[k];
}
Drawn thing(uint64_t key, float x, float camera = 0) {
    Drawn d;
    d.key = key, d.world = true;
    for (auto& row : d.rows) row = {};
    for (size_t r = 0; r < 3; ++r) d.rows[5 + r][r] = 1, d.rows[11 + r][r] = 1;
    d.rows[5][3] = d.rows[11][3] = x;
    put_camera(d.rows, camera, camera * 1000, 100);
    return d;
}
bool near(float a, float b, float by = 0.01f) { return std::fabs(a - b) < by; }
}  // namespace

int main() {
    Rows out;
    Pairs pairs;
    {  // Halfway, the object is halfway and so is the camera; at the ends each is where it was.
        const std::vector<Drawn> a{thing(1, 0, 0)}, b{thing(1, 40, 0.2f)};
        MHF_CHECK(pairs.match(a, b) && pairs.blend(a, b, 0, 0.5f, out));
        Rows half{};
        put_camera(half, 0.1f, 100, 100);
        MHF_CHECK(near(out[5][3], 20));
        for (const size_t r : {0u, 1u, 2u, 3u, 78u, 79u, 80u, 92u})
            for (size_t k = 0; k < 4; ++k) MHF_CHECK(near(out[r][k], half[r][k], 0.05f));
        MHF_CHECK(pairs.blend(a, b, 0, 1, out));
        for (size_t r = 0; r < 4; ++r)
            for (size_t k = 0; k < 4; ++k) MHF_CHECK(near(out[r][k], b[0].rows[r][k], 0.05f));
    }
    {  // Of several alike: as many as before, in their order; fewer, the nearest. One that was not there goes with the camera only.
        const std::vector<Drawn> a{thing(1, 0), thing(1, 10), thing(1, 20)}, b{thing(1, 9), thing(1, 19), thing(1, 29)};
        MHF_CHECK(pairs.match(a, b));
        MHF_CHECK(pairs.blend(a, b, 0, 0.5f, out) && near(out[5][3], 4.5f));
        MHF_CHECK(pairs.blend(a, b, 2, 0.5f, out) && near(out[5][3], 24.5f));
        const std::vector<Drawn> c{thing(1, 14, 0.1f), thing(1, 24, 0.1f), thing(2, 7, 0.1f)};
        MHF_CHECK(pairs.match(a, c));
        MHF_CHECK(pairs.blend(a, c, 0, 0.5f, out) && near(out[5][3], 12));
        MHF_CHECK(pairs.blend(a, c, 1, 0.5f, out) && near(out[5][3], 22));
        MHF_CHECK(pairs.blend(a, c, 2, 0.5f, out) && near(out[5][3], 7) && near(out[92][0], 50));
        // Those that stand still are themselves, in whatever order.
        const std::vector<Drawn> d{thing(1, 20), thing(1, 0), thing(1, 10)};
        MHF_CHECK(pairs.match(a, d) && pairs.blend(a, d, 0, 0.5f, out) && near(out[5][3], 20));
    }
    {  // Put somewhere else, it does not cross what lies between.
        const std::vector<Drawn> a{thing(1, 0), thing(2, 0)}, b{thing(1, 900), thing(2, 0)};
        MHF_CHECK(pairs.match(a, b) && pairs.blend(a, b, 0, 0.5f, out) && near(out[5][3], 900));
    }
    {  // The bones, where the others have their texture's matrix: those go any way.
        std::vector<Drawn> a{thing(1, 0)}, b{thing(1, 0)};
        b[0].rows[20][3] = 10, b[0].rows[9][3] = 2;
        MHF_CHECK(pairs.match(a, b) && pairs.blend(a, b, 0, 0.5f, out) && near(out[20][3], 5) && near(out[9][3], 2));
        a[0].bones = true;
        MHF_CHECK(pairs.match(a, b) && pairs.blend(a, b, 0, 0.5f, out) && near(out[20][3], 5) && near(out[9][3], 1));
    }
    {  // A texture that flows does; the next picture of one does not pass through half of each.
        std::vector<Drawn> a{thing(1, 0), thing(2, 0)}, b{thing(1, 0), thing(2, 0)};
        b[0].rows[8][3] = 0.02f, b[1].rows[8][3] = 0.25f;
        MHF_CHECK(pairs.match(a, b) && pairs.blend(a, b, 0, 0.5f, out) && near(out[8][3], 0.01f, 0.0001f));
        MHF_CHECK(pairs.blend(a, b, 1, 0.5f, out) && near(out[8][3], 0.25f, 0.0001f));
    }
    {  // A name goes with the head it is over; the HUD's letters are nearer.
        const auto name = [](float x, float depth) {
            Drawn d = thing(9, 0);
            d.world = false, d.rows[8][3] = x, d.rows[12][0] = 1 / 960.0f, d.rows[12][1] = -1 / 540.0f, d.rows[5][2] = depth;
            d.label = is_label(d.rows);
            return d;
        };
        MHF_CHECK(!name(0, -0.9059f).label && !name(0, -0.84f).label);
        const std::vector<Drawn> a{thing(1, 0), name(100, -0.96f), name(700, -0.95f)}, b{thing(1, 0), name(720, -0.95f), name(110, -0.96f)};
        MHF_CHECK(pairs.match(a, b));
        MHF_CHECK(pairs.blend(a, b, 1, 0.5f, out) && near(out[8][3], 710));
        MHF_CHECK(pairs.blend(a, b, 2, 0.5f, out) && near(out[8][3], 105));
    }
    {  // Another view, another place or nothing the same: no way between them. The HUD stays as it is.
        MHF_CHECK(!pairs.match({thing(1, 0, 0)}, {thing(1, 0, 1)}));
        MHF_CHECK(!pairs.match({thing(1, 0), thing(2, 0), thing(3, 0)}, {thing(4, 0), thing(5, 0), thing(3, 0)}));
        MHF_CHECK(!pairs.match({}, {}));
        std::vector<Drawn> a{thing(1, 0), thing(2, 0)}, b{thing(1, 10), thing(2, 10)};
        b[1].world = false;
        MHF_CHECK(pairs.match(a, b) && !pairs.blend(a, b, 1, 0.5f, out));
    }
    return mhf::test::finish("mh3u_wiiu_between");
}
