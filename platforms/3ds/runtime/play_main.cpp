// mhf_3ds_play: a title's recompiled code in a window, for developers (docs/15-mh4u-plan.md, M3).
//
//   mhf_3ds_play <image> --code <library> [--data <folder>] [--scale <n>] [--render <n>] [--software]
//                [--hidden --frames <n> [--paced] [--press-a <frames>] [--dump <folder> [--every <frames>]] [--wav <file>]]
//
// Both screens one over the other, with a controller or the keyboard (arrows the D-pad, WASD the circle pad, L A, K B,
// I X, J Y, Q and E the shoulders, Enter Start), and the mouse as the touch screen. Runs no faster than the console; a GPU in software
// may make it slower. --scale sizes the window and --render what is drawn, both times the 3DS's size, the window's
// size unless it says otherwise. --software fills triangles on the processor (pica_raster.cpp) instead of the graphics card.
// --hidden runs with no window to see for that many frames, as fast as it can unless --paced says otherwise, to measure
// and to compare pictures and sound: --wav keeps the sound in a file, --cushion sets how many milliseconds of sound wait
// ahead of the device, and --dump
// writes the top screen as PPM, and --press-a holds A for 10 frames every so many.

#include "code_library.hpp"
#include "ctr_image.hpp"
#include "host/sdl_host.hpp"
#include "pica_gl.hpp"
#include "process.hpp"
#include "sampler.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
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

// One line of an input script: from frame `from` to before `to`, these buttons, circle pad, C-stick and touch.
struct ScriptStep {
    std::uint64_t from{};
    std::uint64_t to{};
    std::uint32_t buttons{};
    float circle_x{};
    float circle_y{};
    float c_x{};
    float c_y{};
    bool zl{};
    bool zr{};
    bool touching{};
    int touch_x{};
    int touch_y{};
};

// The script's lines: "<from> <to> <buttons> [c=x,y] [s=x,y] [t=x,y]", buttons a comma list of A B X Y L R ZL ZR START
// SELECT UP DOWN LEFT RIGHT or "-", c the circle pad and s the C-stick from -1 to 1 (y up), t a touch on the bottom
// screen in its pixels. "#" starts a comment; "+<n>" as <from> means n frames after the previous line's end, and as <to>
// n frames after <from>.
std::vector<ScriptStep> read_script(const std::string& path) {
    std::vector<ScriptStep> steps;
    std::ifstream in(path);
    std::string line;
    std::uint64_t last_end = 0;
    while (std::getline(in, line)) {
        if (const auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
        std::istringstream words(line);
        std::string from, to, keys;
        if (!(words >> from >> to >> keys)) continue;
        ScriptStep step;
        step.from = from[0] == '+' ? last_end + std::strtoull(from.c_str() + 1, nullptr, 0) : std::strtoull(from.c_str(), nullptr, 0);
        step.to = to[0] == '+' ? step.from + std::strtoull(to.c_str() + 1, nullptr, 0) : std::strtoull(to.c_str(), nullptr, 0);
        last_end = step.to;
        static const char* names[] = {"A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y"};
        std::istringstream list(keys);
        std::string key;
        while (std::getline(list, key, ',')) {
            for (int bit = 0; bit < 12; ++bit) {
                if (key == names[bit]) step.buttons |= 1u << bit;
            }
            if (key == "ZL") step.zl = true;
            if (key == "ZR") step.zr = true;
        }
        std::string extra;
        while (words >> extra) {
            char* rest = nullptr;
            const float a = extra.size() > 2 ? std::strtof(extra.c_str() + 2, &rest) : 0;
            const float b = rest != nullptr && *rest == ',' ? std::strtof(rest + 1, nullptr) : 0;
            if (extra.size() > 2 && extra[1] == '=' && rest != nullptr && *rest == ',') {
                if (extra[0] == 'c') {
                    step.circle_x = a;
                    step.circle_y = b;
                } else if (extra[0] == 's') {
                    step.c_x = a;
                    step.c_y = b;
                } else if (extra[0] == 't') {
                    step.touching = true;
                    step.touch_x = static_cast<int>(a);
                    step.touch_y = static_cast<int>(b);
                }
            }
        }
        steps.push_back(step);
    }
    return steps;
}

void write_wav(const std::string& path, const std::vector<std::int16_t>& samples) {
    std::ofstream out(path, std::ios::binary);
    const auto word = [&](std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.put(static_cast<char>(v >> (i * 8)));
        }
    };
    const auto size = static_cast<std::uint32_t>(samples.size() * 2);
    out << "RIFF";
    word(36 + size, 4);
    out << "WAVEfmt ";
    word(16, 4);
    word(1, 2);
    word(2, 2);
    word(32728, 4);
    word(32728 * 4, 4);
    word(4, 2);
    word(16, 2);
    out << "data";
    word(size, 4);
    out.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(size));
}

} // namespace

int main(int argc, char** argv) {
    std::string image_path;
    std::string code_path;
    std::string data_path;
    int scale = 2;
    int render = 0;
    bool software = false;
    bool hidden = false;
    bool paced = true;
    bool paced_asked = false;
    std::uint64_t frames = 0;
    std::uint64_t press_a = 0;
    std::uint64_t every = 60;
    std::string dump;
    std::string wav;
    int cushion_ms = 100;
    std::vector<ScriptStep> script;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--code" && i + 1 < argc) {
            code_path = argv[++i];
        } else if (arg == "--data" && i + 1 < argc) {
            data_path = argv[++i];
        } else if (arg == "--scale" && i + 1 < argc) {
            scale = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--render" && i + 1 < argc) {
            render = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--software") {
            software = true;
        } else if (arg == "--hidden") {
            hidden = true;
        } else if (arg == "--paced") {
            paced_asked = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            frames = std::strtoull(argv[++i], nullptr, 0);
        } else if (arg == "--press-a" && i + 1 < argc) {
            press_a = std::strtoull(argv[++i], nullptr, 0);
        } else if (arg == "--every" && i + 1 < argc) {
            every = std::max<std::uint64_t>(1, std::strtoull(argv[++i], nullptr, 0));
        } else if (arg == "--dump" && i + 1 < argc) {
            dump = argv[++i];
        } else if (arg == "--cushion" && i + 1 < argc) {
            cushion_ms = std::max(0, std::atoi(argv[++i]));
        } else if (arg == "--script" && i + 1 < argc) {
            script = read_script(argv[++i]);
        } else if (arg == "--wav" && i + 1 < argc) {
            wav = argv[++i];
        } else if (image_path.empty() && arg[0] != '-') {
            image_path = arg;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return 2;
        }
    }
    paced = !hidden || paced_asked;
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
        options.hidden = hidden;
        options.opengl = !software;
        options.audio_rate = 32728;
        mhf::host::SdlHost host;
        if (!host.open(options)) {
            return 1;
        }
        host.set_mouse_events(true);

        std::unique_ptr<mhf::ctr::PicaGl> gl;
        if (!software) {
            gl = std::make_unique<mhf::ctr::PicaGl>(host.window_handle(), process.memory(),
                                                    [&process](std::uint32_t physical) { return process.virtual_address(physical); }, render != 0 ? render : scale);
            process.pica().set_backend(gl.get());
        }
        if (!dump.empty()) {
            std::filesystem::create_directories(dump);
        }

        std::vector<std::uint32_t> frame(static_cast<std::size_t>(kWidth) * kHeight, 0xFF000000u);
        bool fresh = false;
        std::vector<std::int16_t> kept_sound;
        std::vector<std::int16_t> waiting_sound;
        const auto cushion = static_cast<std::size_t>(32728 * cushion_ms / 1000);
        bool filling = cushion != 0;
        bool sound_started = false;
        constexpr std::size_t kSoundDry = 256; // about what the device takes at a time
        std::size_t lowest_queue = ~std::size_t{0};
        std::size_t sound_made = 0;
        double longest_gap = 0;
        float sound_trim = 0;
        auto last_sound = std::chrono::steady_clock::now();
        auto last_trim = last_sound;
        auto next_report = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        float sound_speed = 1;
        mhf::ctr::PicaGl::Screen screens[2];
        std::vector<std::uint8_t> rgb[2];
        std::uint64_t frame_number = 0;
        std::vector<std::uint8_t> dump_picture;
        int dump_scale = 1;
        unsigned underruns = 0;
        auto clock = std::chrono::steady_clock::now();
        process.on_frame = [&](std::uint64_t number) {
            frame_number = number;
            if (hidden && number % 120 == 0) {
                const auto now = std::chrono::steady_clock::now();
                std::printf("frame %llu: %.1f fps, sound queued %zu, speed %.3f, ran dry %u times\n", static_cast<unsigned long long>(number),
                            120.0 / std::chrono::duration<double>(now - clock).count(), host.queued_audio_frames(), static_cast<double>(sound_speed), underruns);
                if (gl != nullptr && std::getenv("MHF_GL_STATS") != nullptr) {
                    std::printf("  gl over 120 frames: %s\n", gl->take_stats().c_str());
                }
                std::fflush(stdout);
                clock = now;
            }
            for (int screen = 0; screen < 2; ++screen) {
                int width = 0;
                int height = 0;
                screens[screen] = {};
                screens[screen].physical = process.screen_address(screen);
                const bool kept = gl != nullptr && gl->shows(screens[screen].physical);
                rgb[screen] = kept ? std::vector<std::uint8_t>{} : process.screen_rgb(screen, width, height);
                if (!rgb[screen].empty()) {
                    screens[screen].rgb = rgb[screen].data();
                    screens[screen].width = width;
                    screens[screen].height = height;
                    blit(frame, rgb[screen], width, height, screen == 0 ? 0 : kBottomLeft, screen == 0 ? 0 : 240);
                }
                if (!dump.empty() && number % every == 0) { // both screens, one over the other as in the window
                    std::vector<std::uint8_t> picture = kept ? gl->read_screen(screens[screen].physical, width, height) : rgb[screen];
                    if (screen == 0) {
                        dump_scale = std::max(1, width / 400);
                        dump_picture.assign(static_cast<std::size_t>(kWidth) * kHeight * 3 * dump_scale * dump_scale, 0);
                    }
                    const int canvas = kWidth * dump_scale;
                    const int left = screen == 0 ? 0 : kBottomLeft * dump_scale;
                    const int top = screen == 0 ? 0 : 240 * dump_scale;
                    for (int y = 0; y < height && top + y < kHeight * dump_scale && !picture.empty(); ++y) {
                        for (int x = 0; x < width && left + x < canvas; ++x) {
                            for (int c = 0; c < 3; ++c) {
                                dump_picture[(static_cast<std::size_t>(top + y) * canvas + left + x) * 3 + c] =
                                    picture[(static_cast<std::size_t>(y) * width + x) * 3 + c];
                            }
                        }
                    }
                    if (screen == 1) {
                        char name[64];
                        std::snprintf(name, sizeof name, "frame%06llu.ppm", static_cast<unsigned long long>(number));
                        std::ofstream out(std::filesystem::path(dump) / name, std::ios::binary);
                        out << "P6\n" << canvas << ' ' << kHeight * dump_scale << "\n255\n";
                        out.write(reinterpret_cast<const char*>(dump_picture.data()), static_cast<std::streamsize>(dump_picture.size()));
                    }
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

        if (mhf::ctr::Sampler* sampler = mhf::ctr::global_sampler()) sampler->add_this_thread("main");
        auto start = std::chrono::steady_clock::now();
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
            if (press_a != 0) {
                process.input.buttons = frame_number % press_a < 10 ? 1 : 0;
            }
            if (!script.empty()) {
                process.input = {};
                for (const ScriptStep& step : script) {
                    if (frame_number < step.from || frame_number >= step.to) continue;
                    process.input.buttons |= step.buttons;
                    if (step.circle_x != 0 || step.circle_y != 0) {
                        process.input.circle_x = step.circle_x;
                        process.input.circle_y = step.circle_y;
                    }
                    if (step.c_x != 0 || step.c_y != 0) {
                        process.input.c_stick_x = step.c_x;
                        process.input.c_stick_y = step.c_y;
                    }
                    process.input.zl = process.input.zl || step.zl;
                    process.input.zr = process.input.zr || step.zr;
                    if (step.touching) {
                        process.input.touching = true;
                        process.input.touch_x = static_cast<std::uint16_t>(step.touch_x);
                        process.input.touch_y = static_cast<std::uint16_t>(step.touch_y);
                    }
                }
            }
            if (frames != 0 && frame_number >= frames) {
                break;
            }

            // No faster than the console, and a slow moment is not made up for by rushing afterwards.
            const double guest = static_cast<double>(process.ticks()) / static_cast<double>(mhf::ctr::kTicksPerSecond);
            const double real = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (real - guest > 0.1) {
                start += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(real - guest));
            }
            const bool ahead = paced && guest > real;

            if (!stopped && !ahead) {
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
            const std::vector<std::int16_t> sound = process.take_audio();
            if (paced) {
                // The device plays on whatever happens here, so it gets a cushion to live on through a late frame, filled
                // again if it ever runs dry, and plays a little slower or faster to keep the cushion its size.
                waiting_sound.insert(waiting_sound.end(), sound.begin(), sound.end());
                sound_made += sound.size() / 2;
                if (!sound.empty()) {
                    const auto now = std::chrono::steady_clock::now();
                    longest_gap = std::max(longest_gap, std::chrono::duration<double>(now - last_sound).count());
                    last_sound = now;
                }
                const std::size_t queued = host.queued_audio_frames();
                lowest_queue = std::min(lowest_queue, queued);
                if (std::chrono::steady_clock::now() >= next_report) { // what the device went through, for the log
                    std::printf("sound: lowest queue %zu of %zu frames, speed %.3f, ran dry %u times, made %.1f%% of real time, longest wait %.0f ms\n", lowest_queue, cushion,
                                static_cast<double>(sound_speed), underruns, static_cast<double>(sound_made) * 100.0 / (32728.0 * 10.0), longest_gap * 1000.0);
                    std::fflush(stdout);
                    lowest_queue = ~std::size_t{0};
                    sound_made = 0;
                    longest_gap = 0;
                    next_report = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                }
                // Not 0: SDL's resampler holds a few frames back, so a stream with nothing left to play never reads empty, and
                // feeding one that has run out frame by frame leaves a hole whenever the device asks between two frames.
                if (queued < kSoundDry && sound_started && !filling) {
                    ++underruns;
                    filling = true;
                }
                // Filling again is silence heard, so it waits for half a cushion, and the speed brings the other half.
                if (!filling || waiting_sound.size() / 2 >= (sound_started ? cushion / 2 : cushion)) {
                    if (!waiting_sound.empty()) {
                        host.queue_audio(waiting_sound.data(), waiting_sound.size() / 2);
                        waiting_sound.clear();
                        sound_started = true;
                    }
                    filling = false;
                }
                if (cushion != 0) {
                    const float off = (static_cast<float>(queued) - static_cast<float>(cushion)) / static_cast<float>(cushion);
                    // Sound is made on the game's clock, so a game running slow makes less of it than the device plays. The trim
                    // learns how far under the game runs, so the whole cushion stays there for a late frame instead of being
                    // what pays for the slowness, and slow motion sounds like slow motion rather than like a hole at every frame.
                    const auto now = std::chrono::steady_clock::now();
                    const float elapsed = std::min(std::chrono::duration<float>(now - last_trim).count(), 0.1f);
                    last_trim = now;
                    if (sound_started && !filling) {
                        sound_trim = std::clamp(sound_trim + off * 0.2f * elapsed, -0.2f, 0.04f);
                    }
                    sound_speed += (std::clamp(1.0f + sound_trim + off * 0.2f, 0.8f, 1.06f) - sound_speed) * 0.02f;
                    host.set_audio_speed(sound_speed);
                }
            }
            if (!wav.empty()) {
                kept_sound.insert(kept_sound.end(), sound.begin(), sound.end());
            }
            if (fresh) {
                if (gl != nullptr) {
                    gl->present(screens[0], screens[1]);
                } else {
                    host.present(frame.data(), kWidth, kHeight, kWidth);
                }
                fresh = false;
            }
            if (stopped || ahead) {
                std::this_thread::sleep_for(std::chrono::milliseconds(stopped ? 16 : 1));
            }
        }
        if (!wav.empty()) {
            write_wav(wav, kept_sound);
        }
        if (mhf::ctr::Sampler* sampler = mhf::ctr::global_sampler()) sampler->report(40);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
