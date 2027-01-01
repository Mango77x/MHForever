#include <algorithm>
#include <atomic>
#include <iterator>
#include <utility>

#include "graphics.hpp"
#include "guest.hpp"
namespace mhf::wiiu {
std::atomic<Layout> layout = Layout::Corner;
std::atomic<int> corner_size = 100;
namespace {
// Of the small screen: bottom left, top left, top right, bottom right.
#if defined(__ANDROID__)
std::atomic<int> corner = 2;  // the thumbs and their buttons have the lower ones
#else
std::atomic<int> corner = 0;
#endif
constexpr std::pair<Layout, const char*> kNames[] = {
    {Layout::Corner, "top-corner"}, {Layout::Stacked, "stacked"}, {Layout::Side, "side"}, {Layout::PadFirst, "bottom-corner"}, {Layout::Hidden, "hidden"}};

// The largest 16:9 picture in a part of the window, in its middle.
Place fit(int x, int y, int w, int h) {
    const int across = std::min(w, h * 16 / 9), down = std::min(h, w * 9 / 16);
    return {x + (w - across) / 2, y + (h - down) / 2, across, down};
}
}  // namespace
const char* layout_name(Layout l) { return std::find_if(std::begin(kNames), std::end(kNames), [l](const auto& n) { return n.first == l; })->second; }
bool parse_layout(const std::string& name, Layout& out) {
    if (name == "top") return out = Layout::Hidden, true;  // the 3DS games' other way to have one screen
    for (const auto& [each, text] : kNames)
        if (name == text) return out = each, true;
    return false;
}
int screen_places(int w, int h, Place places[2]) {
    const Layout how = layout;
    const int large = how == Layout::PadFirst;
    if (how == Layout::Stacked) places[0] = fit(0, 0, w, h / 2), places[1] = fit(0, h / 2, w, h - h / 2);
    else if (how == Layout::Side) places[0] = fit(0, 0, w * 2 / 3, h), places[1] = fit(w * 2 / 3, 0, w - w * 2 / 3, h);
    else {
        const Place p = places[large] = fit(0, 0, w, h);
        const int across = p.w * 28 * corner_size / 10000, down = across * 9 / 16;
        places[1 - large] = {corner < 2 ? p.x : p.x + p.w - across, corner == 1 || corner == 2 ? p.y : p.y + p.h - down, across, down};
        if (how == Layout::Hidden) places[1] = {};
    }
    return large;
}
void next_layout() {
    if (layout != Layout::Hidden) layout = static_cast<Layout>((static_cast<int>(layout.load()) + 1) % static_cast<int>(Layout::Hidden));
}
void next_corner() {
    if (layout != Layout::Hidden) corner = (corner + 1) % 4;
}

void open_window() { gl_start(); }
static void tell_slow_pictures() {
    static uint64_t before = 0, spent[static_cast<int>(Spent::Count)]{};
    static int number = 0, told = 0;
    const uint64_t now = system_ticks();
    const auto ms = [](uint64_t ticks) { return static_cast<double>(ticks) * 1000 / kTicksPerSecond; };
    if (++number > 1 && ms(now - before) > (own_rate ? 25 : 42) && told < 2000) {
        double of[static_cast<int>(Spent::Count)];
        for (int i = 0; i < static_cast<int>(Spent::Count); ++i) of[i] = ms(Timed::total[i] - spent[i]);
        ++told, std::printf("slow picture %d: %.0f ms (shaders %.0f, textures %.0f, files %.0f; idle %.0f)\n", number, ms(now - before), of[0], of[1], of[2], of[3]);
    }
    before = now, std::copy(std::begin(Timed::total), std::end(Timed::total), spent);
}
void after_frame() {
    tell_slow_pictures();
    controls_frame();
    picture_done();
    std::fflush(stdout);
    static int frames = 0;
    if (++frames == 1) std::printf("the first picture\n");
    if (options.frames && frames >= options.frames) print_threads(), stop(0);
}
}  // namespace mhf::wiiu
