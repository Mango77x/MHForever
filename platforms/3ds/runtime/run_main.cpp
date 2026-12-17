// mhf_3ds_run: runs a title's recompiled code on our 3DS runtime, for developers (docs/15-mh4u-plan.md, M1).
//
//   mhf_3ds_run <image> --code <library> [--update <file>] [--data <folder>] [--max <instructions>] [--quiet]
//               [--dump <folder> [--every <frames>]] [--press-a <frames>]
//
// --dump writes what both screens show, every 60 frames unless --every says otherwise, as PPM pictures. --press-a
// holds the A button for 10 frames every so many frames, to answer what a title asks with nobody there.
//
// <library> is what 3dsrecomp built from the same image, or from the game's update given with --update (its
// .cia). The run stops where the runtime does not go yet, and says where and why.

#include "code_library.hpp"
#include "ctr_image.hpp"
#include "process.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>

int main(int argc, char** argv) {
    std::string image_path;
    std::string code_path;
    std::string update_path; // --update: the game's update
    std::string data_path; // save data, extra data and the SD card: the system's temporary folder by default
    std::uint64_t max = 2'000'000'000ull;
    std::string dump;
    std::uint64_t every = 60;
    std::uint64_t press_a = 0;
    bool quiet = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--code" && i + 1 < argc) {
            code_path = argv[++i];
        } else if (arg == "--update" && i + 1 < argc) {
            update_path = argv[++i];
        } else if (arg == "--max" && i + 1 < argc) {
            max = std::strtoull(argv[++i], nullptr, 0);
        } else if (arg == "--dump" && i + 1 < argc) {
            dump = argv[++i];
        } else if (arg == "--every" && i + 1 < argc) {
            every = std::max<std::uint64_t>(1, std::strtoull(argv[++i], nullptr, 0));
        } else if (arg == "--press-a" && i + 1 < argc) {
            press_a = std::strtoull(argv[++i], nullptr, 0);
        } else if (arg == "--data" && i + 1 < argc) {
            data_path = argv[++i];
        } else if (arg == "--quiet") {
            quiet = true;
        } else if (image_path.empty() && arg[0] != '-') {
            image_path = arg;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return 2;
        }
    }
    if (image_path.empty() || code_path.empty()) {
        std::fprintf(stderr, "usage: mhf_3ds_run <image> --code <library> [--max <instructions>] [--quiet]\n");
        return 2;
    }
    try {
        mhf::ctr::CtrImage image{image_path};
        std::optional<mhf::ctr::CtrImage> update;
        if (!update_path.empty()) update.emplace(update_path);
        std::printf("title %016llX %s, version %u\n", static_cast<unsigned long long>(image.program_id()),
                    image.product_code().c_str(), image.exheader().remaster_version);

        const auto loading = std::chrono::steady_clock::now();
        auto code = mhf::ctr::CodeLibrary::open(code_path);
        std::printf("recompiled code: interface %u, generation %u, %u entries, %u functions, loaded in %.1f s\n",
                    code.tables().abi, code.tables().generation, code.tables().entry_count, code.function_count(),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - loading).count());

        mhf::ctr::Process process{image, code, data_path, update ? &*update : nullptr};
        std::printf("memory: %u MiB for the application, linear heap at 0x%08X\n", process.app_memory() >> 20,
                    process.linear_heap());
        const std::uint32_t stale = code.check(process.memory());
        std::printf("code check: %u of %u functions differ from the executable in memory\n", stale, code.function_count());
        if (!quiet) {
            process.on_trace = [](const std::string& line) { std::printf("  %s\n", line.c_str()); };
        }

        if (!dump.empty()) {
            std::filesystem::create_directories(dump);
        }
        if (!dump.empty() || press_a != 0) {
            process.on_frame = [&](std::uint64_t frame) {
                if (press_a != 0) {
                    process.input.buttons = frame % press_a < 10 ? 1 : 0;
                }
                if (dump.empty() || frame % every != 0) {
                    return;
                }
                for (int screen = 0; screen < 2; ++screen) {
                    int width = 0;
                    int height = 0;
                    const auto rgb = process.screen_rgb(screen, width, height);
                    if (rgb.empty()) {
                        continue;
                    }
                    char name[64];
                    std::snprintf(name, sizeof name, "frame%06llu_%s.ppm", static_cast<unsigned long long>(frame),
                                  screen == 0 ? "top" : "bottom");
                    std::ofstream out(std::filesystem::path(dump) / name, std::ios::binary);
                    out << "P6\n" << width << ' ' << height << "\n255\n";
                    out.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
                }
            };
        }

        const auto start = std::chrono::steady_clock::now();
        const mhf::ctr::Stop stop = process.run(max);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto& c = process.counters();
        const auto& ctx = process.context();
        std::printf("stopped: %s\n", stop.message.c_str());
        std::printf("ran %llu instructions (%llu interpreted), %llu svcs, in %.3f s\n",
                    static_cast<unsigned long long>(c.instructions), static_cast<unsigned long long>(c.interpreted),
                    static_cast<unsigned long long>(c.svcs), seconds);
        std::printf("%llu frames, %llu 3D command lists, %zu threads; top screen at 0x%08X\n",
                    static_cast<unsigned long long>(process.frames()), static_cast<unsigned long long>(process.command_lists()),
                    process.thread_count(), process.framebuffer(0).address);
        const auto& g = process.gpu();
        std::printf("GPU: %llu draws, %llu triangles, %llu pixels, %llu draws skipped\n", static_cast<unsigned long long>(g.draws),
                    static_cast<unsigned long long>(g.triangles), static_cast<unsigned long long>(g.pixels),
                    static_cast<unsigned long long>(g.skipped));
        if (!process.interpreted_entries().empty()) {
            std::printf("interpreted from %zu places with no recompiled code (hints for 3dsrecomp):", process.interpreted_entries().size());
            for (const std::uint32_t a : process.interpreted_entries()) {
                std::printf(" %08X", a);
            }
            std::printf("\n");
        }
        std::printf("pc 0x%08X%s lr 0x%08X sp 0x%08X r0 0x%08X r1 0x%08X r2 0x%08X r3 0x%08X\n", ctx.r[15],
                    ctx.thumb ? " (thumb)" : "", ctx.r[14], ctx.r[13], ctx.r[0], ctx.r[1], ctx.r[2], ctx.r[3]);
        return stop.kind == mhf::ctr::Stop::Kind::Fault ? 1 : 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
