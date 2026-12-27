// What each area needs of a texture pack (host/texture_use.*), the reads it is learnt from (host/disc_reads.hpp) and
// the loader's two queues (frontend/texture_images.*).

#include "host/disc_reads.hpp"
#include "host/texture_use.hpp"
#include "texture_images.hpp"
#include "texture_pack.hpp"

#include "check.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace mhf::psp::textures;
using mhf::host::TextureUse;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

std::vector<std::string> sorted(std::vector<std::string> v) {
    std::sort(v.begin(), v.end());
    return v;
}

// One visit to an area: its reads, what is drawn, and the time until it is over.
std::vector<std::string> go(TextureUse &use, TextureUse::Time &now, const std::vector<std::uint32_t> &sectors, const std::vector<std::string> &images) {
    std::vector<std::string> told;
    for (const std::uint32_t s : sectors) {
        for (std::string &i : use.reading(s, now)) {
            if (std::find(told.begin(), told.end(), i) == told.end()) told.push_back(std::move(i));
        }
        now += 50ms;
    }
    use.tick(now);
    for (const std::string &i : images) use.drawn(i);
    now += 5s;
    use.tick(now);
    return sorted(told);
}

void learns(const fs::path &folder) {
    const fs::path file = folder / "use" / "a.txt";
    TextureUse::Time now{};
    {
        TextureUse use(file, "pack");
        MHF_CHECK(go(use, now, {10, 20}, {"village", "hunter"}).empty());
        MHF_CHECK(go(use, now, {30}, {"hall", "hunter"}).empty());
        MHF_CHECK(go(use, now, {10, 20}, {"village", "hunter", "cat"}) == sorted({"village", "hunter"}));
        MHF_CHECK(go(use, now, {40}, {}).empty());
    }
    {
        TextureUse use(file, "pack"); // the next time the game is played
        MHF_CHECK(go(use, now, {30}, {"hall", "hunter"}) == sorted({"hall", "hunter"}));
        MHF_CHECK(go(use, now, {10}, {"village", "hunter"}) == sorted({"village", "hunter", "cat"})); // the cat, one time in two
        MHF_CHECK(go(use, now, {10}, {"village", "hunter"}) == sorted({"village", "hunter"}));       // one in three
        MHF_CHECK(go(use, now, {40}, {}).empty());
    }
    {
        // Long after, what an area no longer draws is forgotten, and the file does not grow for ever.
        TextureUse use(file, "pack");
        for (int i = 0; i < 4000; ++i) go(use, now, {30}, {"new hall"});
        MHF_CHECK(go(use, now, {30}, {"new hall"}) == sorted({"new hall"}));
    }
    const auto before = fs::file_size(file);
    {
        TextureUse use(file, "pack");
        MHF_CHECK(go(use, now, {30}, {"new hall"}) == sorted({"new hall"}));
    }
    MHF_CHECK(fs::file_size(file) < before / 2u);
    MHF_CHECK(TextureUse(file, "another pack").reading(30, now).empty());
    { std::ofstream(file, std::ios::binary) << "MHForever texture use 1 pack\ni a\nv 7 x ; 0 99\nv\n?\n"; }
    MHF_CHECK(TextureUse(file, "pack").reading(7, now) == std::vector<std::string>{"a"}); // a damaged line is left out
    TextureUse nowhere({}, "pack");
    go(nowhere, now, {1}, {"x"});
    MHF_CHECK(nowhere.reading(1, now) == std::vector<std::string>{"x"});
}

void reads() {
    mhf::host::DiscReads reads;
    reads.note(2048, 100);
    MHF_CHECK(reads.take().empty()); // nobody listens
    reads.listen(true);
    reads.note(4096, 2048);
    reads.note(6144, 2048); // goes on
    reads.note(20480, 10);
    reads.note(8192, 2048); // the first one again, after the other
    MHF_CHECK((reads.take() == std::vector<std::uint32_t>{2, 10}));
    MHF_CHECK(reads.take().empty());
}

void files() {
    Entry e;
    e.levels = {{0, "areas/a:1.png"}, {1, "b 2.png"}};
    MHF_CHECK((files_of(e.image_id()) == std::vector<std::string>{"areas/a:1.png", "b 2.png"}));
    MHF_CHECK(files_of("").empty());
    MHF_CHECK(files_of("9:short").empty());
    MHF_CHECK(files_of("name").empty());
}

// What is drawn goes before what is only expected, also when it was asked for earlier as expected.
void order(const fs::path &folder) {
    const std::vector<std::uint32_t> pixels(256u * 256u, 0xFF204060u);
    const fs::path png = folder / "i.png";
    MHF_CHECK(write_png(png, 256, 256, pixels.data()));
    Loader loader(1, std::size_t(1) << 30);
    std::shared_ptr<const Image> image;
    constexpr int kImages = 200;
    for (int i = 0; i < kImages; ++i) loader.get("later" + std::to_string(i), {png}, image, false, true);
    const std::string last = "later" + std::to_string(kImages - 1);
    MHF_CHECK(loader.get(last, {png}, image) != Loader::State::Failed);
    while (loader.get(last, {png}, image) == Loader::State::Loading) std::this_thread::sleep_for(100us);
    MHF_CHECK(loader.counters().decoded < kImages / 2);
    for (int i = 0; i < kImages; ++i) {
        while (loader.get("later" + std::to_string(i), {png}, image, false, true) == Loader::State::Loading) std::this_thread::sleep_for(1ms);
    }
    MHF_CHECK(loader.counters().decoded == kImages); // each once
}

} // namespace

int main() {
    const fs::path folder = fs::temp_directory_path() / ("mhf_texture_use_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    learns(folder);
    reads();
    files();
    order(folder);
    std::error_code ec;
    fs::remove_all(folder, ec);
    return mhf::test::finish("texture_use");
}
