// Synthetic textures, tables and initialiser code. No game data.
#include "../wiki/icons.hpp"
#include "../wiki/wiki.hpp"
#include "check.hpp"

#include <algorithm>
#include <stdexcept>

using namespace mhf::mh3u::wiki;

namespace {

void put(Bytes &v, std::size_t at, std::uint32_t n, unsigned width = 4) {
    for (unsigned i = 0; i < width; ++i) v.at(at + i) = static_cast<std::uint8_t>(n >> (8 * i));
}

// A 512 x 512 texture, 16 bits a pixel (RGBA4), all of one value.
Bytes texture(std::uint32_t value) {
    Bytes t(20 + 512 * 512 * 2);
    put(t, 0, 0x584554);
    put(t, 8, 1 | 512 << 6 | 512u << 19);
    t[12] = 1, t[13] = 1;
    for (std::size_t i = 20; i < t.size(); i += 2) put(t, i, value, 2);
    return t;
}

Bytes archive(std::string_view name, const Bytes &data) {
    Bytes file{'A', 'R', 'C', 0, 16, 0, 1, 0};
    file.resize(92);
    std::copy(name.begin(), name.end(), file.begin() + 12);
    put(file, 76, kTypeTexture);
    put(file, 80, static_cast<unsigned>(data.size()));
    put(file, 84, static_cast<unsigned>(data.size()));
    put(file, 88, 92);
    file.insert(file.end(), data.begin(), data.end());
    return file;
}

// mov r0, #colour; mov r1, #table (in two halves); str r0, [r1, #4 * i]... padded with mov r0, r0.
void initialiser(Bytes &code, std::uint32_t begin, std::uint32_t end, std::uint32_t table, unsigned count) {
    for (auto pc = begin; pc < end; pc += 4) put(code, pc - kCodeBase, 0xE1A00000);
    auto at = begin - kCodeBase;
    const auto emit = [&](std::uint32_t word) { put(code, at, word), at += 4; };
    emit(0xE3A000FF);                                // mov r0, #0xFF: red
    emit(0xE3A01000 | (table & 0xFF));               // mov r1, #low byte
    emit(0xE3811C00 | (table >> 8 & 0xFF));          // orr r1, r1, #second byte << 8
    emit(0xE3811800 | (table >> 16 & 0xFF));         // orr r1, r1, #third byte << 16
    for (unsigned i = 0; i < count; ++i) emit(0xE5810000 | 4 * i); // str r0, [r1, #4 * i]
}

} // namespace

int main() {
    Bytes code(0xB07000);
    initialiser(code, 0xA5197C, 0xA51C54, 0xCB9964, 14);
    initialiser(code, 0xA501A4, 0xA503B0, 0xCB986C, 10);
    Input input;
    input.code = code;
    input.file = [](const std::string &path) { return path == "/arc/ID/ID_lb_eng.arc" ? archive("icons", texture(0xFFFF)) : Bytes{}; };
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> pixels;
    {
        Source source(input);
        MHF_CHECK(!icon_texture(source, "/arc/ID/ID_lb_eng.arc", "icons")); // no encoder: no icons
    }
    input.encode_png = [&](std::uint32_t w, std::uint32_t h, std::span<const std::uint32_t> p) {
        width = w, height = h, pixels.assign(p.begin(), p.end());
        return Bytes{1, 2, 3};
    };
    Source source(input);
    const auto image = icon_texture(source, "/arc/ID/ID_lb_eng.arc", "icons");
    MHF_CHECK(image && image->width == 512 && image->height == 512);
    MHF_CHECK(!icon_texture(source, "/arc/ID/ID_lb_eng.arc", "others"));

    const auto items = item_colours(source), rarities = rarity_colours(source);
    MHF_CHECK(items.size() == 14 && rarities.size() == 10);
    MHF_CHECK((items[13] == Colour{255, 0, 0}) && (rarities[0] == Colour{255, 0, 0}));

    // Icon 33 in red, three to a sheet of two columns.
    const auto square = icon(*image, 33, items[1]);
    MHF_CHECK(square && square->width == kIconSize && square->rgba.at(0) == 0xFF0000FF);
    MHF_CHECK(!icon(*image, 240, items[1])); // below the texture
    const Sheet sheet{kIconSize, 2, {*square, *square, *square}};
    MHF_CHECK(sheet.url(source) == "data:image/png;base64,AQID");
    MHF_CHECK(width == 44 && height == 44 && pixels[0] == 0xFF0000FF && pixels[22 * 44 + 21] == 0xFF0000FF && pixels[22 * 44 + 22] == 0);

    // A class's icon is read by its index in the game (long sword: 7), and goes to the row of its number (1).
    auto drawn = texture(0);
    const std::uint32_t x = 73 % 10 * kIconSize, y = 73 / 10 * kIconSize; // only the first pixel of icon 73
    std::uint32_t z = 0;
    for (unsigned b = 0; b < 3; ++b) z |= (x >> b & 1) << (2 * b) | (y >> b & 1) << (2 * b + 1);
    put(drawn, 20 + 2 * ((y / 8 * 64 + x / 8) * 64 + z), 0xFFFF, 2);
    code[0xB91555 - kCodeBase + 7] = 73;
    input.code = code;
    input.file = [&](const std::string &path) {
        return path == "/arc/ID/ID_lb_eng.arc" ? archive("GUI\\Texture\\common\\td_icon_ID", drawn) : Bytes{};
    };
    {
        Source weapons(input);
        Json json;
        json.begin_object();
        write_equipment(json, weapons);
        MHF_CHECK(width == 220 && height == 308);
        MHF_CHECK(pixels[22 * 220] == 0xFF0000FF && std::count(pixels.begin(), pixels.end(), 0xFF0000FFu) == 10);
    }

    // Other code where the initialiser should be is refused.
    put(code, 0xA5197C - kCodeBase, 0xEB000000);
    input.code = code;
    Source other(input);
    try {
        (void)item_colours(other);
        MHF_CHECK(false);
    } catch (const std::runtime_error &) {
    }
    return mhf::test::finish("mh3u wiki icons");
}
