// The pictures between two of a title's (platforms/3ds/gpu/between.hpp), and the work that is held for them
// (work_thread.hpp).
#include "between.hpp"
#include "work_thread.hpp"

#include "check.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <random>
#include <string>
#include <thread>

using namespace mhf::ctr::between;
using mhf::ctr::WorkThread;

namespace {

// A picture of some things standing about, and one that moves, as a camera that turned by `angle` sees them.
struct Scene {
    std::vector<std::vector<Vertex>> shapes;
    std::vector<Drawn> draws;
    float angle = 0, forward = 0;

    explicit Scene(float turned, float ahead = 0) : angle(turned), forward(ahead) { shapes.reserve(64); }

    Vertex seen(float x, float y, float z) const {
        const float c = std::cos(angle), s = std::sin(angle), px = x, pz = z + forward;
        Vertex v;
        const float vx = c * px - s * pz, vz = s * px + c * pz;
        v.clip = {1.2f * vx, 2.0f * y, 0.01f - 0.999f * vz, vz}; // z is a line of w
        v.color = {1, 1, 1, 1};
        v.quaternion = {0, 0, 0, 1};
        return v;
    }
    // Some points about a place.
    void add(std::uint64_t key, float x, float y, float z, std::uint64_t place = 1, std::size_t count = 24) {
        std::mt19937 dice(static_cast<unsigned>(key));
        std::uniform_real_distribution<float> off(-80, 80);
        std::vector<Vertex>& shape = shapes.emplace_back();
        for (std::size_t i = 0; i < count; ++i) {
            const float a = off(dice), b = off(dice), c = off(dice);
            shape.push_back(seen(x + a, y + b, z + c));
        }
        draws.push_back({key, place, shape.data(), shape.size(), true});
    }
    void stage() {
        for (std::uint64_t k = 0; k < 12; ++k) add(100 + k, static_cast<float>(k % 4) * 500 - 750, static_cast<float>(k % 3) * 200 - 200, 900 + static_cast<float>(k) * 150);
    }
    Scene(const Scene&) = delete;
    Scene(Scene&&) = default;
};

bool near(float a, float b, float by) { return std::fabs(a - b) < by; }
// Where a vertex shows, x and y.
std::array<float, 2> at(const Vertex& v) { return {v.clip[0] / v.clip[3], v.clip[1] / v.clip[3]}; }

void check_pairs() {
    std::vector<Vertex> out;
    { // Halfway the camera has turned half, what stands still stands, what moves is halfway.
        Scene a(0), b(0.06f), half(0.03f);
        for (Scene* s : {&a, &b, &half}) s->stage();
        a.add(7, 0, 0, 1000), b.add(7, 60, 0, 1000), half.add(7, 30, 0, 1000);
        Pairs pairs;
        MHF_CHECK(!pairs.match(a.draws)); // nothing before it
        pairs.keep(a.draws);
        MHF_CHECK(pairs.match(b.draws));
        for (std::size_t i = 0; i < b.draws.size(); ++i) {
            MHF_CHECK(pairs.partner(i) == static_cast<int>(i) && pairs.blend(b.draws, i, 0.5f, out) && out.size() == b.draws[i].count);
            bool there = true;
            for (std::size_t v = 0; v < out.size(); ++v) {
                const auto p = at(out[v]), q = at(half.draws[i].vertices[v]);
                there = there && near(p[0], q[0], 0.002f) && near(p[1], q[1], 0.002f);
            }
            MHF_CHECK(there);
        }
    }
    { // Of two alike each goes from where it was, whatever their order; what has come goes with the camera.
        Scene a(0), b(0.04f);
        a.stage(), b.stage();
        a.add(7, -300, 0, 1000), a.add(7, 300, 0, 1000);
        b.add(7, 310, 0, 1000), b.add(7, -290, 0, 1000), b.add(9, 0, 0, 1000);
        Pairs pairs;
        pairs.keep(a.draws);
        MHF_CHECK(pairs.match(b.draws) && pairs.partner(12) == 13 && pairs.partner(13) == 12 && pairs.partner(14) == -1);
        MHF_CHECK(pairs.blend(b.draws, 14, 0.5f, out));
        Scene half(0.02f);
        half.add(9, 0, 0, 1000);
        bool there = true;
        for (std::size_t v = 0; v < out.size(); ++v) there = there && near(at(out[v])[0], at(half.shapes[0][v])[0], 0.002f) && near(out[v].clip[2], half.shapes[0][v].clip[2], 2);
        MHF_CHECK(there);
    }
    { // Something that came out somewhere else does not fly there, and one place to another shows nothing between.
        Scene a(0), b(0), other(1.2f), elsewhere(0, 3000);
        for (Scene* s : {&a, &b, &other, &elsewhere}) s->stage();
        a.add(7, 0, 0, 1000), b.add(7, 900, 0, 1000);
        Pairs pairs;
        pairs.keep(a.draws);
        MHF_CHECK(pairs.match(b.draws) && pairs.partner(12) == -1);
        MHF_CHECK(!pairs.match(other.draws) && !pairs.match(elsewhere.draws));
        pairs.forget();
        MHF_CHECK(!pairs.match(b.draws));
    }
    { // A picture that flows over a shape does so between; one of a film does not. The HUD is never touched.
        Scene a(0), b(0);
        a.stage(), b.stage();
        for (Scene* s : {&a, &b}) s->add(7, 0, 0, 1000), s->add(8, 0, 0, 1000), s->add(9, 0, 0, 1000);
        for (Vertex& v : b.shapes[12]) v.uv[0][0] += 0.05f;
        for (Vertex& v : b.shapes[13]) v.uv[0][0] += 0.25f;
        b.draws[14].world = a.draws[14].world = false;
        Pairs pairs;
        pairs.keep(a.draws);
        MHF_CHECK(pairs.match(b.draws));
        MHF_CHECK(pairs.blend(b.draws, 12, 0.5f, out) && near(out[0].uv[0][0], 0.025f, 1e-4f));
        MHF_CHECK(pairs.blend(b.draws, 13, 0.5f, out) && near(out[0].uv[0][0], 0.25f, 1e-4f));
        MHF_CHECK(!pairs.blend(b.draws, 14, 0.5f, out));
    }
    { // A name's letters go with it, each from where it was; one that has come stays where it is.
        Scene a(0), b(0);
        a.stage(), b.stage();
        const auto letter_at = [](Scene& s, float x, float glyph) {
            std::vector<Vertex>& shape = s.shapes.emplace_back(6);
            for (Vertex& v : shape) v.clip = {x, 0, -0.95f, 1}, v.uv[0] = {glyph, 0}, v.color = {1, 1, 1, 1};
            Drawn d{5, 1, shape.data(), 6};
            d.label = is_label(d), d.key = letter(d);
            s.draws.push_back(d);
            return d.label;
        };
        MHF_CHECK(letter_at(a, 0.0f, 0.1f) && letter_at(a, 0.1f, 0.1f) && letter_at(a, 0.2f, 0.3f));
        letter_at(b, 0.1f, 0.1f), letter_at(b, 0.2f, 0.1f), letter_at(b, 0.3f, 0.3f), letter_at(b, 0.3f, 0.7f);
        Pairs pairs;
        pairs.keep(a.draws);
        MHF_CHECK(pairs.match(b.draws));
        for (std::size_t i = 0; i < 3; ++i) MHF_CHECK(pairs.blend(b.draws, 12 + i, 0.5f, out) && near(out[0].clip[0], 0.05f + 0.1f * static_cast<float>(i), 1e-4f) && out[0].clip[2] == -0.95f);
        MHF_CHECK(!pairs.blend(b.draws, 15, 0.5f, out));
        Drawn flat = b.draws[12];
        b.shapes[12][0].clip[2] = -0.9059f; // the HUD's own letters
        MHF_CHECK(!is_label(flat));
    }
}

// Held work runs when its stretch ends, as often as asked; what cannot wait has it all run at once, in order.
void check_held_work() {
    std::string seen;
    std::string* const out = &seen;
    WorkThread work("test");
    WorkThread* const w = &work;
    const auto record = [&](char every) {
        work.post([out, every] { out->push_back(every); });
        work.post([out] { out->push_back('f'); }, WorkThread::When::First);
        work.post([out] { out->push_back('l'); }, WorkThread::When::Last);
    };
    const auto end = [&] {
        work.end_stretch([out, w] {
            if (!w->whole()) return out->push_back('!');
            out->push_back('<');
            w->play(true, false), w->play(false, true);
            out->push_back('>');
        });
    };
    work.hold(true);
    record('a'), work.submit(), record('b'), end();
    work.run_now([] {}, true); // between two stretches: the next one is whole
    MHF_CHECK(seen == "<afbfalbl>");
    seen.clear();
    record('a'), work.submit(), work.run_now([out] { out->push_back('n'); });
    MHF_CHECK(seen == "afln");
    record('b'), end(), record('c'), end(), work.run_now([] {}, true);
    MHF_CHECK(seen == "aflnbfl!<cfcl>");
    seen.clear();
    record('a'), work.submit();
    work.run_aside([out] { out->push_back('x'); }); // what waits goes on waiting
    MHF_CHECK(seen == "x");
    end(), work.run_now([] {}, true);
    MHF_CHECK(seen == "x<afal>");
    seen.clear();
    // More than there is room for: it runs as it comes, and nothing stands still.
    std::size_t n = 0;
    std::size_t* const count = &n;
    for (std::size_t i = 0; i < WorkThread::kBatchSize / 8; ++i) {
        static_cast<void>(work.room(1024));
        work.post([count] { ++*count; });
        work.submit_some();
    }
    end(), work.run_now([] {}, true);
    MHF_CHECK(n == WorkThread::kBatchSize / 8 && seen == "!");
    work.hold(false);
    // What is due comes at its time though no work does.
    std::atomic<int> called = 0;
    auto* const calls = &called;
    work.set_idle([calls]() -> std::optional<WorkThread::Clock::time_point> {
        if (calls->fetch_add(1) >= 3) return std::nullopt;
        return WorkThread::Clock::now() + std::chrono::milliseconds(2);
    });
    for (int i = 0; i < 500 && called < 4; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    MHF_CHECK(called == 4);
    work.poke();
    for (int i = 0; i < 500 && called < 5; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    MHF_CHECK(called == 5);
    work.set_idle({});
}

} // namespace

int main() {
    check_pairs();
    check_held_work();
    return mhf::test::finish("ctr_between");
}
