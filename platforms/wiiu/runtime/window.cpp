#include "graphics.hpp"
#include "guest.hpp"
namespace mhf::wiiu {
void open_window() { gl_start(options.hidden); }
void after_frame() {
    static int frames = 0;
    if (++frames == 1) std::printf("the first picture\n");
    if (options.frames && frames >= options.frames) print_threads(), stop(0);
}
}  // namespace mhf::wiiu
