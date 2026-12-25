// Frame interpolation's matching (frontend/frame_matching.*): draws of one frame found again in the next, the camera's
// motion, instances of one mesh paired by where they are, and cuts. Frames are made up the way MHFU draws: the view
// matrix stays put and the camera is inside every world matrix.

#include "frame_matching.hpp"

#include "check.hpp"

#include <cmath>
#include <vector>

namespace {

using namespace mhf::psp;
using namespace mhf::psp::interpolation;

constexpr float kPi = 3.14159265358979f;

// A camera at `eye`, turned `yaw` degrees about the vertical axis: what takes the world into eye space.
Matrix camera(float yaw, float x, float z) {
    const float a = yaw * kPi / 180.0f, c = std::cos(a), s = std::sin(a);
    Matrix turn = identity();
    turn[0] = c;
    turn[2] = -s;
    turn[8] = s;
    turn[10] = c;
    Matrix move = identity();
    move[12] = -x;
    move[14] = -z;
    return multiply(turn, move);
}

Matrix at(float x, float y, float z) {
    Matrix m = identity();
    m[12] = x;
    m[13] = y;
    m[14] = z;
    return m;
}

std::array<float, 12> to_4x3(const Matrix &m) {
    std::array<float, 12> out{};
    for (std::size_t column = 0; column < 4u; ++column) {
        for (std::size_t row = 0; row < 3u; ++row) out[column * 3u + row] = m[column * 4u + row];
    }
    return out;
}

// A draw of mesh `mesh` (its vertex address) placed at `place` in the world, seen by `cam`.
DrawSummary draw(std::uint32_t mesh, const Matrix &cam, const Matrix &place) {
    gpu::DrawInfo info;
    info.vertex_address = mesh;
    info.vertex_type = 0x11Cu;
    info.count = 36;
    info.primitive = 3;
    info.target = 0x88000u;
    info.world = to_4x3(multiply(cam, place)); // the camera inside the world matrix
    info.view = to_4x3(identity());
    info.projection = {1.5f, 0, 0, 0, 0, 2.6f, 0, 0, 0, 0, -1.0f, -1.0f, 0, 0, -20.0f, 0};
    return summarize(info);
}

struct Scene {
    std::vector<Matrix> props;  // drawn once each, from their own vertices
    std::vector<Matrix> tiles;  // one ground mesh drawn many times
};

std::vector<DrawSummary> frame(const Scene &scene, const Matrix &cam, const std::vector<std::size_t> &tile_order) {
    std::vector<DrawSummary> out;
    for (std::size_t i = 0; i < scene.props.size(); ++i) out.push_back(draw(0x08900000u + static_cast<std::uint32_t>(i) * 0x1000u, cam, scene.props[i]));
    for (const std::size_t t : tile_order) out.push_back(draw(0x08A00000u, cam, scene.tiles[t]));
    mark_eligible(out, 0x88000u);
    return out;
}

} // namespace

int main() {
    Scene scene;
    for (int i = 0; i < 12; ++i) scene.props.push_back(at(static_cast<float>(i * 300 - 1800), 0, -600.0f - static_cast<float>(i * 40)));
    for (int i = 0; i < 20; ++i) scene.tiles.push_back(at(static_cast<float>((i % 5) * 400 - 800), -50, static_cast<float>((i / 5) * -400 - 200)));

    // Herd members can share both a mesh and a world matrix: only the skinned vertices place them apart.
    // One member stays visible while another leaves and a distant animal using the same mesh enters.
    {
        const auto herd = [&](float camera_x, float first_x, float second_x) {
            const Matrix cam = camera(0, camera_x, 0);
            auto draws = frame(scene, cam, {});
            for (float x : {first_x, second_x}) {
                auto animal = draw(0x08B00000u, cam, identity());
                animal.skinned = true;
                animal.eligible = true;
                animal.world_points = 3;
                animal.world_sum = {3 * (x - camera_x), 0, -900};
                draws.push_back(animal);
            }
            return draws;
        };
        const auto older = herd(0, 0, 400);
        const auto newer = herd(30, 1000, 5);
        Matcher matcher;
        const auto &m = matcher.match(older, newer, CutThresholds{});
        const auto first = scene.props.size();
        MHF_CHECK(m.camera_found && m.cut == nullptr);
        MHF_CHECK(m.newer_of[first] == static_cast<std::int32_t>(first + 1));
        MHF_CHECK(m.newer_of[first + 1] == Matching::kFollowCamera);
        MHF_CHECK(m.rejected_shared == 1 && std::fabs(m.max_rejected_motion - 600) < 0.01f);

        // Only one distant instance remains. Missing geometry in one frame must fall back to matrix motion.
        auto lone = newer;
        lone.pop_back();
        Matcher shrinking;
        const auto &shrunk = shrinking.match(older, lone, CutThresholds{});
        MHF_CHECK(shrunk.newer_of[first] == Matching::kNoPartner);
        MHF_CHECK(shrunk.newer_of[first + 1] == Matching::kFollowCamera && shrunk.rejected_shared == 1);
        lone.back().world_points = 0;
        Matcher no_geometry;
        const auto &fallback = no_geometry.match(older, lone, CutThresholds{});
        MHF_CHECK(fallback.newer_of[first] == static_cast<std::int32_t>(first) && fallback.rejected == 0);
    }

    // The camera turns 4 degrees and steps forward; the game draws other ground pieces in another order (one piece
    // leaves the view, one comes in): every piece is found again by where it is, not by drawing order.
    {
        Matcher matcher;
        const std::vector<std::size_t> before_order{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
        const std::vector<std::size_t> after_order{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19};
        const auto older = frame(scene, camera(10.0f, 0, 0), before_order);
        const auto newer = frame(scene, camera(14.0f, 0, -30.0f), after_order);
        const Matching &m = matcher.match(older, newer, CutThresholds{});
        MHF_CHECK(m.cut == nullptr);
        MHF_CHECK(m.camera_found && std::fabs(m.camera_angle_degrees - 4.0f) < 0.05f);
        MHF_CHECK(m.repaired > 0);
        // Older piece k (scene tile before_order[k]) pairs with the newer draw of the same tile.
        const std::size_t first = scene.props.size();
        int right = 0;
        for (std::size_t k = 0; k < before_order.size(); ++k) {
            const std::int32_t partner = m.newer_of[first + k];
            if (partner < 0) continue;
            right += after_order[static_cast<std::size_t>(partner) - first] == before_order[k] ? 1 : 0;
        }
        MHF_CHECK(right == 18); // tile 0 left the view: no partner of its own
        MHF_CHECK(m.newer_of[first] < 0);
        for (std::size_t i = 0; i < first; ++i) MHF_CHECK(m.newer_of[i] == static_cast<std::int32_t>(i)); // props: by identity
    }

    // Standing still, drawn in the same order: paired in order, nothing repaired, no motion.
    {
        Matcher matcher;
        std::vector<std::size_t> order;
        for (std::size_t i = 0; i < scene.tiles.size(); ++i) order.push_back(i);
        const auto f = frame(scene, camera(0, 0, 0), order);
        const Matching &m = matcher.match(f, f, CutThresholds{});
        MHF_CHECK(m.cut == nullptr && m.repaired == 0 && m.camera_angle_degrees < 0.01f && m.camera_distance < 0.01f);
        MHF_CHECK(m.matched == f.size());
    }

    // A thing that moved far on its own in one frame is another thing: it only follows the camera.
    {
        Matcher matcher;
        const std::vector<std::size_t> order{0, 1, 2};
        auto older = frame(scene, camera(0, 0, 0), order);
        Scene moved = scene;
        moved.props[3] = at(5000.0f, 0, -600.0f);
        auto newer = frame(moved, camera(0, 0, 0), order);
        const Matching &m = matcher.match(older, newer, CutThresholds{});
        MHF_CHECK(m.newer_of[3] == Matching::kFollowCamera && m.rejected == 1);
    }

    // A cut: the camera turned 50 degrees in one frame from standing still.
    {
        Matcher matcher;
        const std::vector<std::size_t> order{0, 1, 2, 3};
        const auto still = frame(scene, camera(0, 0, 0), order);
        (void)matcher.match(still, still, CutThresholds{});
        const Matching &m = matcher.match(still, frame(scene, camera(50.0f, 0, 0), order), CutThresholds{});
        MHF_CHECK(m.cut != nullptr);
    }

    // A camera kept in the view matrix (the world matrices only place things): its turn is found all the same, from
    // the change of the view matrix if need be.
    {
        Matcher matcher;
        const auto in_view = [&](const Matrix &cam) {
            std::vector<DrawSummary> out;
            for (std::size_t t = 0; t < scene.tiles.size(); ++t) {
                gpu::DrawInfo info;
                info.vertex_address = 0x08A00000u;
                info.vertex_type = 0x11Cu;
                info.count = 36;
                info.primitive = 3;
                info.target = 0x88000u;
                info.world = to_4x3(scene.tiles[t]);
                info.view = to_4x3(cam);
                info.projection = {1.5f, 0, 0, 0, 0, 2.6f, 0, 0, 0, 0, -1.0f, -1.0f, 0, 0, -20.0f, 0};
                out.push_back(summarize(info));
            }
            mark_eligible(out, 0x88000u);
            return out;
        };
        const Matching &m = matcher.match(in_view(camera(0, 0, 0)), in_view(camera(6.0f, 0, -20.0f)), CutThresholds{});
        MHF_CHECK(m.cut == nullptr && m.camera_found && std::fabs(m.camera_angle_degrees - 6.0f) < 0.05f);
        MHF_CHECK(m.camera_votes == m.camera_voters);
    }

    // Draws sharing a transform vote as one object. Repeated singular transforms do not vote.
    {
        Matcher matcher;
        Matrix singular = identity();
        singular[0] = 0.0f;
        const Matrix prop = at(0.0f, 0.0f, -200.0f);
        Scene repeated{{singular, prop}, {}};
        // Cross the in-place lookup limit before revisiting both kinds of transform.
        for (int i = 1; i <= 40; ++i) repeated.props.push_back(at(static_cast<float>(i), 0.0f, -200.0f));
        repeated.props.insert(repeated.props.end(), {singular, prop, prop, prop});
        const auto old_frame = frame(repeated, identity(), {});
        const auto new_frame = frame(repeated, camera(0.0f, 0.0f, -20.0f), {});
        const Matching &m = matcher.match(old_frame, new_frame, CutThresholds{});
        MHF_CHECK(m.camera_found && m.matched == 46u && m.objects == 41u);
        MHF_CHECK(m.camera_voters == 42u && m.camera_votes == 42u);
    }

    // A town drawn as one object of many draws (many meshes under one matrix), and the hunter the camera follows, in
    // three pieces that stay where they are on the screen. Each object voting once, the hunter's pieces would win 3 to
    // 1 and the camera would be no motion at all; counting the pairs of draws, the town's motion wins.
    {
        Matcher matcher;
        const auto town = [&](const Matrix &cam) {
            std::vector<DrawSummary> out;
            for (std::uint32_t mesh = 0; mesh < 200u; ++mesh) out.push_back(draw(0x08B00000u + mesh * 0x100u, cam, identity()));
            for (std::uint32_t piece = 0; piece < 3u; ++piece) {
                out.push_back(draw(0x08C00000u + piece * 0x1000u, identity(), at(static_cast<float>(piece) * 10.0f, -20.0f, -200.0f)));
            }
            mark_eligible(out, 0x88000u);
            return out;
        };
        CutThresholds thresholds;
        thresholds.diagnose = true;
        const Matching &m = matcher.match(town(camera(0, 0, 0)), town(camera(3.0f, 0, -30.0f)), thresholds);
        MHF_CHECK(m.cut == nullptr && m.camera_found);
        MHF_CHECK(std::fabs(m.camera_angle_degrees - 3.0f) < 0.05f && std::fabs(m.camera_distance - 30.0f) < 0.5f);
        MHF_CHECK(m.camera_votes == 14u && m.camera_voters == 17u); // the square root of 200, and 3 more
        MHF_CHECK(m.camera_off_crowd);
        MHF_CHECK(m.crowd_voters == 4u && m.crowd_votes == 3u && m.camera_crowd_votes == 1u);
    }

    // A house: the room drawn as four objects (887, 36, 30 and 12 draws) that move with the camera, and one object of 1144
    // draws turning its own way (an effect stuck to the view). Counting every draw it would win 1144 to 965 and move the
    // room off its path; weighing the square root of each, the room's motion wins.
    {
        Matcher matcher;
        const auto house = [&](const Matrix &cam, const Matrix &spin) {
            std::vector<DrawSummary> out;
            std::uint32_t mesh = 0;
            const std::uint32_t sizes[] = {887u, 36u, 30u, 12u};
            for (std::uint32_t part = 0; part < 4u; ++part) {
                const Matrix place = at(static_cast<float>(part) * 50.0f, 0.0f, -100.0f * static_cast<float>(part + 1));
                for (std::uint32_t k = 0; k < sizes[part]; ++k) out.push_back(draw(0x08B00000u + (mesh++) * 0x100u, cam, place));
            }
            for (std::uint32_t k = 0; k < 1144u; ++k) out.push_back(draw(0x08D00000u + k * 0x100u, spin, identity()));
            mark_eligible(out, 0x88000u);
            return out;
        };
        const Matching &m = matcher.match(house(camera(0, 0, 0), camera(0, 0, 0)), house(camera(0, 0, -22.0f), camera(22.0f, 0, -121.0f)),
                                          CutThresholds{});
        MHF_CHECK(m.cut == nullptr && m.camera_found);
        MHF_CHECK(std::fabs(m.camera_angle_degrees) < 0.05f && std::fabs(m.camera_distance - 22.0f) < 0.5f);
    }

    // Following the camera's turn part of the way: half of a 10-degree turn is a 5-degree turn.
    {
        const RigidMotion motion = rigid_motion(camera(10.0f, 0, 0));
        MHF_CHECK(motion.valid && std::fabs(rotation_angle_degrees(identity(), rigid_at(motion, 0.5f)) - 5.0f) < 0.01f);
    }

    // Scenery that stands still, between two frames where the camera moved and turned (a hunter walking and turning).
    // Blended against the camera the vote found, it lands on the camera's true arc only when the vote was right: with
    // the turn of a hunter's piece of armour in its place (a vote among few objects drawn once), it lands units away
    // from there, and back on the next real frame (the shake players saw). Following its own rigid motion, it lands on
    // the true arc whatever the vote found.
    {
        const Matrix cam_a = camera(0.0f, 0.0f, 0.0f), cam_b = camera(8.0f, 3.0f, -6.0f);
        const Matrix place = at(-400.0f, -50.0f, -900.0f);
        const Matrix older = multiply(cam_a, place), newer = multiply(cam_b, place);
        Matrix a_inverse{};
        MHF_CHECK(affine_inverse(cam_a, a_inverse));
        const RigidMotion truth = rigid_motion(multiply(cam_b, a_inverse));
        // A piece of armour turning 25 degrees about itself, 150 units in front of the eye.
        const Matrix piece = at(20.0f, -30.0f, -150.0f);
        Matrix piece_inverse{};
        MHF_CHECK(affine_inverse(piece, piece_inverse));
        const RigidMotion wrong = rigid_motion(multiply(piece, multiply(camera(25.0f, 0, 0), piece_inverse)));
        const auto origin = [](const Matrix &m) { return std::array<float, 3>{m[12], m[13], m[14]}; };
        const auto apart = [](const std::array<float, 3> &p, const std::array<float, 3> &q) {
            return std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]));
        };
        const auto on_arc = origin(blend_eye(older, newer, truth, 0.5f));
        MHF_CHECK(apart(origin(blend_eye(older, newer, wrong, 0.5f)), on_arc) > 5.0f);
        RigidMotion own{};
        MHF_CHECK(rigid_between(older, newer, own));
        MHF_CHECK(apart(origin(follow_rigid(older, own, 0.5f)), on_arc) < 0.05f);
        MHF_CHECK(apart(origin(follow_rigid(older, own, 1.0f)), origin(newer)) < 0.05f);
        MHF_CHECK(apart(origin(follow_rigid(older, own, 0.0f)), origin(older)) < 0.01f);
        // A draw whose size changed is not moved rigidly.
        Matrix grown = newer;
        for (int k = 0; k < 3; ++k) grown[k] *= 1.2f;
        MHF_CHECK(!rigid_between(older, grown, own));
    }

    // A game that draws in larger units (metres here; Freedom's are ten metres): two people stand 90 cm apart, and the game draws their shadows the other way
    // round in the next frame. In centimetres each is found again where it was; and the draw still lands on the same pixels.
    {
        const auto town = [&](float x_first, float x_second, float scale) {
            std::vector<DrawSummary> draws;
            for (int i = 0; i < 12; ++i) draws.push_back(draw(0x08900000u + static_cast<std::uint32_t>(i) * 0x1000u, camera(0, 0, 0), at(static_cast<float>(i) * 3.0f - 18.0f, 0, -6.0f)));
            for (const float x : {x_first, x_second}) draws.push_back(draw(0x090D0B3Cu, camera(0, 0, 0), at(x, 0, -4.0f)));
            for (DrawSummary &d : draws) rescale(d, scale);
            mark_eligible(draws, 0x88000u);
            return draws;
        };
        Matcher matcher;
        const Matching &m = matcher.match(town(0, 0.9f, 100.0f), town(0.9f, 0, 100.0f), CutThresholds{});
        MHF_CHECK(m.camera_found && m.cut == nullptr);
        MHF_CHECK(m.newer_of[12] == 13 && m.newer_of[13] == 12);

        const DrawSummary metres = town(0, 0.9f, 1.0f)[13], centimetres = town(0, 0.9f, 100.0f)[13];
        const auto pixel = [](const DrawSummary &d, float scale) {
            const Matrix all = multiply(d.projection, multiply(d.view, d.world));
            const float p[3] = {0.3f * scale, 0.5f * scale, -0.2f * scale};
            std::array<float, 4> out{};
            for (std::size_t row = 0; row < 4u; ++row) out[row] = all[row] * p[0] + all[4u + row] * p[1] + all[8u + row] * p[2] + all[12u + row];
            return out;
        };
        const auto one = pixel(metres, 1.0f), other = pixel(centimetres, 100.0f);
        for (std::size_t k = 0; k < 4u; ++k) MHF_CHECK(std::fabs(one[k] - other[k]) < 1e-3f);
    }

    return mhf::test::finish("frame_matching");
}
