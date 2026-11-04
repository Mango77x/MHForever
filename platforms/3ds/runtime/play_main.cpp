// mhf_3ds_play: a title's recompiled code in a window, for developers (docs/15-mh4u-plan.md, M3).
//
//   mhf_3ds_play <image> --code <library> [--data <folder>] [--scale <n>]
//
// Both screens one over the other, with a controller or the keyboard (arrows the D-pad, WASD the circle pad, L A, K B,
// I X, J Y, Q and E the shoulders, Enter Start), and the mouse as the touch screen. Runs no faster than the console; a GPU in software
// may make it slower.

#include "code_library.hpp"
#include "ctr_image.hpp"
#include "host/sdl_host.hpp"
#include "process.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kWidth = 400;
constexpr int kHeight = 480;
constexpr int kBottomLeft = 40; // the bottom screen is 320 wide, centred under the 400 of the top one

// The 3DS's buttons: A 0, B 1, Select 2, Start 3, right 4, left 5, up 6, down 7, R 8, L 9, X 10, Y 11.
std::uint32_t buttons(const mhf::host::GamepadState& p) {
    const auto bit = [](bool on, int n) { return on ? 1u << n : 0u; };
    // By position, as on a Nintendo pad: east is A, south B, north X, west Y.
    return bit(p.east, 0) | bit(p.south, 1) | bit(p.select, 2) | bit(p.start, 3) | bit(p.right, 4) | bit(p.left, 5) | bit(p.up, 6) |
           bit(p.down, 7) | bit(p.right_shoulder, 8) | bit(p.left_shoulder, 9) | bit(p.north, 10) | bit(p.west, 11);
}

void blit(std::vector<std::uint32_t>& frame, const std::vector<std::uint8_t>& rgb, int width, int height, int left, int top) {
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* p = rgb.data() + static_cast<std::size_t>(y) * width * 3;
        std::uint32_t* out = frame.data() + static_cast<std::size_t>(top + y) * kWidth + left;
        for (int x = 0; x < width; ++x, p += 3) {
            out[x] = 0xFF000000u | static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[1]) << 8 | p[0];
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    std::string image_path;
    std::string code_path;
    std::string data_path;
    int scale = 2;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--code" && i + 1 < argc) {
            code_path = argv[++i];
        } else if (arg == "--data" && i + 1 < argc) {
            data_path = argv[++i];
        } else if (arg == "--scale" && i + 1 < argc) {
            scale = std::max(1, std::atoi(argv[++i]));
        } else if (image_path.empty() && arg[0] != '-') {
            image_path = arg;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return 2;
        }
    }
    if (image_path.empty() || code_path.empty()) {
        std::fprintf(stderr, "usage: mhf_3ds_play <image> --code <library> [--data <folder>] [--scale <n>]\n");
        return 2;
    }
    try {
        mhf::ctr::CtrImage image{image_path};
        auto code = mhf::ctr::CodeLibrary::open(code_path);
        mhf::ctr::Process process{image, code, data_path};
        std::printf("%u of %u functions differ from the executable\n", code.check(process.memory()), code.function_count());

        mhf::host::HostOptions options;
        options.title = "MHForever - 3DS runtime";
        options.width = kWidth;
        options.height = kHeight;
        options.scale = scale;
        mhf::host::SdlHost host;
        if (!host.open(options)) {
            return 1;
        }
        host.set_mouse_events(true);

        std::vector<std::uint32_t> frame(static_cast<std::size_t>(kWidth) * kHeight, 0xFF000000u);
        bool fresh = false;
        process.on_frame = [&](std::uint64_t) {
            for (int screen = 0; screen < 2; ++screen) {
                int width = 0;
                int height = 0;
                const auto rgb = process.screen_rgb(screen, width, height);
                if (!rgb.empty()) {
                    blit(frame, rgb, width, height, screen == 0 ? 0 : kBottomLeft, screen == 0 ? 0 : 240);
                }
            }
            fresh = true;
        };

        // What the title did last, for when it stops.
        std::deque<std::string> recent;
        process.on_trace = [&](const std::string& line) {
            recent.push_back(line);
            if (recent.size() > 60) {
                recent.pop_front();
            }
        };

        const auto start = std::chrono::steady_clock::now();
        bool stopped = false;
        bool touching = false;
        while (host.poll()) {
            const auto pad = host.input();
            process.input.buttons = buttons(pad);
            process.input.circle_x = pad.left_x;
            process.input.circle_y = -pad.left_y;
            process.input.c_stick_x = pad.right_x;
            process.input.c_stick_y = -pad.right_y;
            for (const auto& e : host.take_mouse_events()) {
                const int x = static_cast<int>(e.x * kWidth) - kBottomLeft;
                const int y = static_cast<int>(e.y * kHeight) - 240;
                const bool over = x >= 0 && x < 320 && y >= 0 && y < 240;
                if (e.kind == mhf::host::MouseEvent::Kind::Down && over) touching = true;
                if (e.kind == mhf::host::MouseEvent::Kind::Up) touching = false;
                if (over) {
                    process.input.touch_x = static_cast<std::uint16_t>(x);
                    process.input.touch_y = static_cast<std::uint16_t>(y);
                }
            }
            process.input.touching = touching;

            if (!stopped) {
                const mhf::ctr::Stop stop = process.run(50'000'000, true);
                if (stop.kind != mhf::ctr::Stop::Kind::Budget) {
                    for (const std::string& line : recent) {
                        std::printf("  %s\n", line.c_str());
                    }
                    std::printf("stopped: %s\n", stop.message.c_str());
                    std::fflush(stdout);
                    stopped = true;
                }
            }
            if (fresh) {
                host.present(frame.data(), kWidth, kHeight, kWidth);
                fresh = false;
            }
            // No faster than the console.
            const double guest = static_cast<double>(process.ticks()) / static_cast<double>(mhf::ctr::kTicksPerSecond);
            const double real = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (stopped || guest > real) {
                std::this_thread::sleep_for(std::chrono::milliseconds(stopped ? 16 : 1));
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
