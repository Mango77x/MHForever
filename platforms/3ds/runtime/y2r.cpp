// y2r:u (docs/15-mh4u-plan.md, M3): the hardware that turns YUV video frames into RGB pictures, which titles play their
// movies through. A conversion runs as soon as it starts and signals its end at once; the arithmetic is the hardware's
// as Citra worked it out.

#include "process.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace mhf::ctr {

namespace {

constexpr std::array<std::array<std::int32_t, 8>, 4> kStandard = {{
    {0x100, 0x166, 0xB6, 0x58, 0x1C5, -0x166F, 0x10EE, -0x1C5B},
    {0x100, 0x193, 0x77, 0x2F, 0x1DB, -0x1933, 0xA7C, -0x1D51},
    {0x12A, 0x198, 0xD0, 0x64, 0x204, -0x1BDE, 0x10F2, -0x229B},
    {0x12A, 0x1CA, 0x88, 0x36, 0x21C, -0x1F04, 0x99C, -0x2421},
}};

constexpr std::uint32_t header(std::uint16_t id, std::uint32_t normal, std::uint32_t translate) {
    return static_cast<std::uint32_t>(id) << 16 | normal << 6 | translate;
}

std::uint32_t morton(std::uint32_t x, std::uint32_t y) {
    static constexpr std::uint32_t xs[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
    static constexpr std::uint32_t ys[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
    return xs[x & 7] + ys[y & 7];
}

} // namespace

// Reads `count` samples from a buffer sent in transfers with gaps between them, `width` bytes a sample (the low one kept).
void Process::y2r_gather(const Y2r::Buffer& from, std::size_t count, std::uint32_t width, std::vector<std::uint8_t>& out) {
    const std::uint32_t transfer = std::max<std::uint32_t>(from.transfer, width);
    std::vector<std::uint8_t> piece(transfer);
    std::uint32_t address = from.address;
    out.clear();
    while (out.size() < count) {
        memory_.read(address, piece.data(), piece.size());
        for (std::uint32_t i = 0; i < transfer && out.size() < count; i += width) {
            out.push_back(piece[i]);
        }
        address += transfer + from.gap;
    }
}

void Process::y2r_convert() {
    const std::uint32_t width = y2r_.line_width;
    const std::uint32_t lines = y2r_.lines;
    if (width == 0 || lines == 0 || width % 8 != 0) {
        return;
    }
    const std::size_t pixels = static_cast<std::size_t>(width) * lines;
    const std::uint32_t format = y2r_.input_format;
    const std::uint32_t sample = format == 2 || format == 3 ? 2 : 1;
    std::vector<std::uint8_t> luma, chroma_u, chroma_v;
    if (format == 0 || format == 2) { // 4:2:2
        y2r_gather(y2r_.y, pixels, sample, luma);
        y2r_gather(y2r_.u, pixels / 2, sample, chroma_u);
        y2r_gather(y2r_.v, pixels / 2, sample, chroma_v);
    } else if (format == 1 || format == 3) { // 4:2:0
        y2r_gather(y2r_.y, pixels, sample, luma);
        y2r_gather(y2r_.u, pixels / 4, sample, chroma_u);
        y2r_gather(y2r_.v, pixels / 4, sample, chroma_v);
    } else { // YUYV
        y2r_gather(y2r_.yuyv, pixels * 2, 1, luma);
    }
    const std::uint32_t bytes = y2r_.output_format == 0 ? 4 : y2r_.output_format == 1 ? 3 : 2;
    std::vector<std::uint8_t> out(pixels * bytes);
    const auto& c = y2r_.coefficients;
    for (std::uint32_t y = 0; y < lines; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            std::int32_t Y = 0, U = 0, V = 0;
            if (format == 0 || format == 2) {
                const std::size_t i = static_cast<std::size_t>(y) * width + x;
                Y = luma[i];
                U = chroma_u[i / 2];
                V = chroma_v[i / 2];
            } else if (format == 1 || format == 3) {
                const std::size_t i = static_cast<std::size_t>(y / 2) * (width / 2) + x / 2;
                Y = luma[static_cast<std::size_t>(y) * width + x];
                U = chroma_u[i];
                V = chroma_v[i];
            } else {
                const std::size_t pair = (static_cast<std::size_t>(y) * width + x / 2 * 2) * 2;
                Y = luma[(static_cast<std::size_t>(y) * width + x) * 2];
                U = luma[pair + 1];
                V = luma[pair + 3];
            }
            const std::int32_t l = c[0] * Y;
            const auto channel = [](std::int32_t v) { return static_cast<std::uint32_t>(std::clamp(v >> 5, 0, 255)); };
            const std::uint32_t r = channel(((l + c[1] * V) >> 3) + c[5] + 0x18);
            const std::uint32_t g = channel(((l - c[2] * V - c[3] * U) >> 3) + c[6] + 0x18);
            const std::uint32_t b = channel(((l + c[4] * U) >> 3) + c[7] + 0x18);
            std::size_t at = static_cast<std::size_t>(y) * width + x;
            if (y2r_.tiled) { // strips of eight lines, each a row of 8 x 8 tiles
                at = (static_cast<std::size_t>(y / 8) * (width / 8) + x / 8) * 64 + morton(x, y);
            }
            std::uint8_t* p = out.data() + at * bytes;
            std::uint32_t v = 0;
            switch (y2r_.output_format) {
            case 0: v = (y2r_.alpha & 0xFF) | b << 8 | g << 16 | r << 24; break;
            case 1: v = b | g << 8 | r << 16; break;
            case 2: v = (r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | ((y2r_.alpha & 0xFF) >= 0x80 ? 1u : 0u); break;
            default: v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3; break;
            }
            for (std::uint32_t i = 0; i < bytes; ++i) {
                p[i] = static_cast<std::uint8_t>(v >> (i * 8));
            }
        }
    }
    const std::uint32_t transfer = std::max<std::uint32_t>(y2r_.output.transfer, 1);
    std::uint32_t address = y2r_.output.address;
    for (std::size_t done = 0; done < out.size(); done += transfer) {
        memory_.write(address, out.data() + done, std::min<std::size_t>(transfer, out.size() - done));
        address += transfer + y2r_.output.gap;
    }
}

bool Process::handle_y2r(std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    auto& y = y2r_;
    const auto pack = [](const std::array<std::int32_t, 8>& k, std::size_t i) {
        return (static_cast<std::uint32_t>(k[i]) & 0xFFFF) | static_cast<std::uint32_t>(k[i + 1]) << 16;
    };
    switch (id) {
    case 0x0001: y.input_format = command(1) & 0xFF; reply(id, {}); return true;
    case 0x0002: reply(id, {y.input_format}); return true;
    case 0x0003: y.output_format = command(1) & 0xFF; reply(id, {}); return true;
    case 0x0004: reply(id, {y.output_format}); return true;
    case 0x0005: y.rotation = command(1) & 0xFF; reply(id, {}); return true;
    case 0x0006: reply(id, {y.rotation}); return true;
    case 0x0007: y.tiled = (command(1) & 0xFF) != 0; reply(id, {}); return true;
    case 0x0008: reply(id, {y.tiled ? 1u : 0u}); return true;
    case 0x0009: case 0x000B: case 0x000D: case 0x0024: case 0x0027: reply(id, {}); return true; // dithering, end interrupt, stop
    case 0x000A: case 0x000C: case 0x000E: case 0x0028: case 0x002A: reply(id, {0}); return true;
    case 0x000F: { // GetTransferEndEvent
        if (y.event == 0) {
            y.event = new_handle(Object::Type::Event, "y2r end");
        }
        memory_.write32(buffer, header(id, 1, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, 0);
        memory_.write32(buffer + 12, y.event);
        return true;
    }
    case 0x0010: case 0x0011: case 0x0012: case 0x0013: case 0x0018: { // SetSending Y, U, V, YUYV; SetReceiving
        const Y2r::Buffer target{command(1), static_cast<std::uint16_t>(command(3)), static_cast<std::uint16_t>(command(4))};
        (id == 0x0010 ? y.y : id == 0x0011 ? y.u : id == 0x0012 ? y.v : id == 0x0013 ? y.yuyv : y.output) = target;
        reply(id, {});
        return true;
    }
    case 0x0014: case 0x0015: case 0x0016: case 0x0017: case 0x0019: reply(id, {1}); return true; // finished at once
    case 0x001A: y.line_width = command(1) & 0xFFFF; reply(id, {}); return true;
    case 0x001B: reply(id, {y.line_width}); return true;
    case 0x001C: y.lines = command(1) & 0xFFFF; reply(id, {}); return true;
    case 0x001D: reply(id, {y.lines}); return true;
    case 0x001E: // SetCoefficient: eight halfwords
        for (std::uint32_t i = 0; i < 8; ++i) {
            y.coefficients[i] = static_cast<std::int16_t>(command(1 + i / 2) >> (16 * (i % 2)));
        }
        reply(id, {});
        return true;
    case 0x001F: reply(id, {pack(y.coefficients, 0), pack(y.coefficients, 2), pack(y.coefficients, 4), pack(y.coefficients, 6)}); return true;
    case 0x0020: y.standard = command(1) & 0xFF; y.coefficients = kStandard[y.standard % 4]; reply(id, {}); return true;
    case 0x0021: {
        const auto& k = kStandard[command(1) & 3];
        reply(id, {pack(k, 0), pack(k, 2), pack(k, 4), pack(k, 6)});
        return true;
    }
    case 0x0022: y.alpha = command(1) & 0xFFFF; reply(id, {}); return true;
    case 0x0023: reply(id, {y.alpha}); return true;
    case 0x0025: reply(id, {0, 0, 0, 0, 0, 0, 0, 0}); return true;
    case 0x0026: // StartConversion
        y2r_convert();
        if (Object* event = object(y.event)) {
            event->value = 1;
        }
        wake();
        reply(id, {});
        return true;
    case 0x0029: { // SetPackageParameter(formats, rotation and alignment, line width and lines, coefficient and alpha)
        const std::uint32_t first = command(1), second = command(2), third = command(3);
        y.input_format = first & 0xFF;
        y.output_format = first >> 8 & 0xFF;
        y.rotation = first >> 16 & 0xFF;
        y.tiled = (first >> 24 & 0xFF) != 0;
        y.line_width = second & 0xFFFF;
        y.lines = second >> 16;
        y.standard = third & 0xFF;
        y.coefficients = kStandard[third & 3];
        y.alpha = third >> 16;
        reply(id, {});
        return true;
    }
    case 0x002B: case 0x002C: { // DriverInitialize, DriverFinalize
        const std::uint32_t event = y.event;
        y = Y2r{};
        y.event = event;
        y.coefficients = kStandard[0];
        reply(id, {});
        return true;
    }
    case 0x002D:
        reply(id, {y.input_format | y.output_format << 8 | y.rotation << 16 | (y.tiled ? 1u : 0u) << 24, y.line_width | y.lines << 16,
                   y.standard | y.alpha << 16});
        return true;
    default:
        return false;
    }
}

} // namespace mhf::ctr
