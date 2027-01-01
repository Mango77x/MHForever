// The 3DS runtime of M1 (docs/15-mh4u-plan.md): guest memory, the recompiled code's tables, the loader and the
// kernel's first svcs. The "recompiled code" here is written by hand, doing what generated code does at an svc.

#include "code_library.hpp"
#include "ctr_image.hpp"
#include "guest_memory.hpp"
#include "interpreter.hpp"
#include "mh3u/time_steps.hpp"
#include "mh3u/base_defense.hpp"
#include "process.hpp"
#include "screen_layout.hpp"
#include "work_thread.hpp"

#include "check.hpp"

#include <cmath>
#include <cstdint>
#include <thread>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

using mhf::ctr::recomp::Context;
using Bytes = std::vector<std::uint8_t>;

void put32(Bytes& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

constexpr std::size_t kNcch = 0x200;
constexpr std::size_t kExeFs = kNcch + 0x600;
constexpr std::uint32_t kText = 0x00100000;
constexpr std::uint32_t kRo = 0x00101000;
constexpr std::uint32_t kData = 0x00102000;
// The last word is an ARM `svc #3` (ExitProcess), which has no recompiled code: the interpreter runs it.
const Bytes kTextBytes = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0x03, 0x00, 0x00, 0xEF};

// A decrypted cartridge whose executable is one page of text (starting with kTextBytes), one page of ro holding
// "srv:", and 16 bytes of data; it asks for 80 MiB and was built for a kernel with the linear heap at 0x30000000.
Bytes build_title() {
    Bytes b(kExeFs + 0x2400, 0);
    std::memcpy(b.data() + 0x100, "NCSD", 4);
    put32(b, 0x120, 1);
    put32(b, 0x124, static_cast<std::uint32_t>((b.size() - kNcch) / 0x200));
    std::memcpy(b.data() + kNcch + 0x100, "NCCH", 4);
    put32(b, kNcch + 0x118, 0x00FF3D00);
    put32(b, kNcch + 0x11C, 0x00040000);
    put32(b, kNcch + 0x180, 0x400);
    b[kNcch + 0x18F] = 0x04;
    put32(b, kNcch + 0x1A0, 3);
    put32(b, kNcch + 0x1A4, 0x12);

    const std::size_t exh = kNcch + 0x200;
    put32(b, exh + 0x10, kText);
    put32(b, exh + 0x14, 1);
    put32(b, exh + 0x18, 0x10);
    put32(b, exh + 0x1C, 0x4000);
    put32(b, exh + 0x20, kRo);
    put32(b, exh + 0x24, 1);
    put32(b, exh + 0x28, 5);
    put32(b, exh + 0x30, kData);
    put32(b, exh + 0x34, 1);
    put32(b, exh + 0x38, 0x10);
    put32(b, exh + 0x3C, 0x20);
    b[exh + 0x20E] = 0x30;          // memory mode 3: 80 MiB
    put32(b, exh + 0x370, 0xFC00022C); // kernel 2.44

    std::memcpy(b.data() + kExeFs, ".code", 5);
    put32(b, kExeFs + 12, 0x2010);
    std::memcpy(b.data() + kExeFs + 0x200, kTextBytes.data(), kTextBytes.size());
    std::memcpy(b.data() + kExeFs + 0x200 + 0x1000, "srv:", 5);
    return b;
}

// Hand-written "recompiled" functions. Each charges the budget, sets r15 after its svc, and returns when the host's
// svc callback leaves the svc to the host's loop, as generated code does.
void boot_commit(Context* c) { // ControlMemory(commit | linear, size 0x1000)
    c->budget -= 6;
    c->r[0] = 0x10003;
    c->r[1] = 0;
    c->r[2] = 0;
    c->r[3] = 0x1000;
    c->r[4] = 3;
    c->r[15] = kText + 4;
    c->host->svc(c, 0x01);
}

void boot_connect(Context* c) { // ConnectToPort("srv:")
    c->budget -= 3;
    c->r[5] = c->r[1];
    c->r[1] = kRo;
    c->r[15] = kText + 8;
    c->host->svc(c, 0x2D);
}

void boot_request(Context* c) { // SendSyncRequest with srv:'s first command, written through the page table
    c->budget -= 4;
    c->r[0] = c->r[1];
    const std::uint32_t buffer = c->tls + 0x80;
    const std::uint32_t header = 0x00010002;
    std::memcpy(c->write_pages[buffer >> 12] + (buffer & 0xFFF), &header, 4);
    c->r[15] = kText + 12;
    c->host->svc(c, 0x32);
}

// An ldrex with another thread in the middle of it: main marks an address and lets the other run.
int monitor_after_other = -1, monitor_after_itself = -1;
void monitor_create(Context* c) { // CreateThread(priority of main, kText + 20)
    c->r[0] = 0x3F;
    c->r[1] = kText + 20;
    c->r[2] = 0;
    c->r[3] = mhf::ctr::layout::kStackTop - 0x1000;
    c->r[4] = 0;
    c->r[15] = kText + 4;
    c->host->svc(c, 0x08);
}
void monitor_sleep(Context* c) { // SleepThread: the other thread's turn
    c->exclusive = 1;
    c->exclusive_address = kData;
    c->r[0] = 1000;
    c->r[1] = 0;
    c->r[15] += 4;
    c->host->svc(c, 0x0A);
}
void monitor_look(Context* c) {
    monitor_after_other = c->exclusive;
    monitor_sleep(c); // the other thread has ended: nobody runs meanwhile
}
void monitor_exit(Context* c) {
    monitor_after_itself = c->exclusive;
    c->r[15] = kText + 16;
    c->host->svc(c, 0x03);
}
void monitor_other(Context* c) { // ExitThread
    c->r[15] = kText + 24;
    c->host->svc(c, 0x09);
}

void needs_interpreter(Context* c) {
    c->budget -= 1;
    c->host->interpret(c, kText, 0xEE000000);
}

void writes_text(Context* c) { // the page table has no write pointer for text, so the write goes to the host
    c->budget -= 1;
    c->host->write32(c, kText, 0);
    c->r[15] = kText + 4;
}

// A handle duplicated, then the first one closed: the copy still names the event, which the first one signalled
// (as a title does with a service's event it asks for again, closing the handle it had before).
void call(Context* c, std::uint32_t next, std::uint32_t svc) {
    c->budget -= 2;
    c->r[15] = next;
    c->host->svc(c, svc);
}
void dup_create(Context* c) { c->r[1] = 0; call(c, kText + 4, 0x17); }                  // CreateEvent(one shot)
void dup_duplicate(Context* c) { c->r[5] = c->r[1]; call(c, kText + 8, 0x27); }         // DuplicateHandle
void dup_signal(Context* c) { c->r[6] = c->r[1]; c->r[0] = c->r[5]; call(c, kText + 12, 0x18); } // SignalEvent(first)
void dup_close(Context* c) { c->r[0] = c->r[5]; call(c, kText + 16, 0x23); }            // CloseHandle(first)
void dup_clear(Context* c) { c->r[7] = c->r[0]; c->r[0] = c->r[5]; call(c, kText + 20, 0x19); } // ClearEvent(first)
void dup_wait(Context* c) { // WaitSynchronization1(copy, timeout 0)
    c->r[8] = c->r[0];
    c->r[0] = c->r[6];
    c->r[2] = 0;
    c->r[3] = 0;
    call(c, kText + 24, 0x24);
}
void dup_exit(Context* c) { c->r[9] = c->r[0]; call(c, kText + 28, 0x03); }             // ExitProcess

std::uint64_t fnv1a(const Bytes& bytes) {
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (const std::uint8_t b : bytes) {
        hash = (hash ^ b) * 0x100000001B3ull;
    }
    return hash;
}

void test_memory() {
    mhf::ctr::GuestMemory m;
    m.map(0x10000, 0x2000, true, "rw");
    m.map(0x20000, 0x1000, false, "ro");
    MHF_CHECK(m.read_pages()[0x10] != nullptr && m.write_pages()[0x10] != nullptr);
    MHF_CHECK(m.read_pages()[0x20] != nullptr && m.write_pages()[0x20] == nullptr);
    MHF_CHECK(m.read_pages()[0x30] == nullptr);
    m.write32(0x10FFE, 0xA1B2C3D4); // across two pages
    MHF_CHECK(m.read32(0x10FFE) == 0xA1B2C3D4 && m.read8(0x11000) == 0xB2);
    m.write32(0x20000, 7); // the host may fill a read-only page
    MHF_CHECK(m.read32(0x20000) == 7);
    bool faulted = false;
    try {
        const std::uint32_t v = 1;
        m.guest_write(0x20000, &v, 4);
    } catch (const mhf::ctr::GuestFault& e) {
        faulted = e.address() == 0x20000;
    }
    MHF_CHECK(faulted);
    faulted = false;
    try {
        (void)m.read32(0x30000);
    } catch (const mhf::ctr::GuestFault&) {
        faulted = true;
    }
    MHF_CHECK(faulted);
    bool overlap = false;
    try {
        m.map(0x11000, 0x1000, true, "again");
    } catch (const std::invalid_argument&) {
        overlap = true;
    }
    MHF_CHECK(overlap);
    m.protect(0x20000, true);
    MHF_CHECK(m.write_pages()[0x20] != nullptr);
    m.unmap(0x10000);
    MHF_CHECK(m.read_pages()[0x10] == nullptr && !m.region_at(0x10000).has_value());
    MHF_CHECK(m.region_at(0x20800).has_value() && m.region_at(0x20800)->name == "ro");
}

// The screens' layouts keep both screens' proportions in any window, and the touch screen is where the mouse finds it.
void test_layouts() {
    using namespace mhf::ctr;
    const auto aspect = [](const ScreenRect& r, int w, int h) { return (r.x1 - r.x0) * static_cast<float>(w) / ((r.y1 - r.y0) * static_cast<float>(h)); };
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    for (const auto [w, h] : {std::pair{800, 960}, std::pair{1920, 1080}, std::pair{1280, 1024}, std::pair{640, 1200}}) {
        for (int l = 0; l < kScreenLayouts; ++l) {
            const auto layout = static_cast<ScreenLayout>(l);
            const ScreenPlacement p = place_screens(layout, w, h);
            if (p.top.shown) {
                MHF_CHECK(near(aspect(p.top, w, h), 400.0f / 240.0f));
                MHF_CHECK(p.top.x0 >= -0.001f && p.top.x1 <= 1.001f && p.top.y0 >= -0.001f && p.top.y1 <= 1.001f);
            }
            if (p.bottom.shown) {
                MHF_CHECK(near(aspect(p.bottom, w, h), 320.0f / 240.0f));
                MHF_CHECK(p.bottom.x0 >= -0.001f && p.bottom.x1 <= 1.001f && p.bottom.y0 >= -0.001f && p.bottom.y1 <= 1.001f);
            }
            MHF_CHECK(p.top.shown);
            MHF_CHECK(p.bottom.shown == (layout != ScreenLayout::TopOnly && layout != ScreenLayout::Hidden));
            ScreenLayout back{};
            MHF_CHECK(parse_layout(layout_name(layout), back) && back == layout);
        }
    }
    // On a wide window the top screen fills the height, and the touch screen sits in the corner asked for.
    const ScreenPlacement wide = place_screens(ScreenLayout::TopCorner, 1920, 1080, ScreenCorner::BottomRight);
    MHF_CHECK(near(wide.top.y0, 0) && near(wide.top.y1, 1));
    MHF_CHECK(near(wide.bottom.x1, wide.top.x1) && near(wide.bottom.y1, 1));
    MHF_CHECK(wide.bottom.contains((wide.bottom.x0 + wide.bottom.x1) / 2, (wide.bottom.y0 + wide.bottom.y1) / 2));
    const ScreenPlacement left = place_screens(ScreenLayout::TopCorner, 1920, 1080, ScreenCorner::TopLeft);
    MHF_CHECK(near(left.bottom.x0, left.top.x0) && near(left.bottom.y0, 0));
    // Stacked as on the console: the touch screen under the top one, 320 of its 400 pixels wide.
    const ScreenPlacement stacked = place_screens(ScreenLayout::Stacked, 400, 480);
    MHF_CHECK(near(stacked.top.y1, 0.5f) && near(stacked.bottom.y0, 0.5f) && near(stacked.bottom.x0, 0.1f) && near(stacked.bottom.x1, 0.9f));
}

// Whole-number scaling: every screen is a whole multiple of its console size, on whole pixels of the window, as large as
// fits; the scale to draw at is the larger screen's multiple.
void test_whole_layouts() {
    using namespace mhf::ctr;
    const auto px = [](float f, int size) { return f * static_cast<float>(size); };
    const auto whole_px = [&](float f, int size) { return std::fabs(px(f, size) - std::round(px(f, size))) < 0.01f; };
    const auto size_is = [&](const ScreenRect& r, int w, int h, float rw, float rh) {
        return std::fabs(px(r.x1 - r.x0, w) - rw) < 0.01f && std::fabs(px(r.y1 - r.y0, h) - rh) < 0.01f;
    };
    // 1080p: the top screen 4 times 400 x 240, centred; the touch screen in the corner at its own size.
    const ScreenPlacement corner = place_screens(ScreenLayout::TopCorner, 1920, 1080, ScreenCorner::BottomRight, kTopAspect, kCornerShare, true);
    MHF_CHECK(size_is(corner.top, 1920, 1080, 1600, 960));
    MHF_CHECK(std::fabs(px(corner.top.x0, 1920) - 160) < 0.01f && std::fabs(px(corner.top.y0, 1080) - 60) < 0.01f);
    MHF_CHECK(size_is(corner.bottom, 1920, 1080, 320, 240));
    MHF_CHECK(std::fabs(corner.bottom.x1 - corner.top.x1) < 0.001f && std::fabs(corner.bottom.y1 - corner.top.y1) < 0.001f);
    MHF_CHECK(shown_scale(corner, 1080) == 4);
    // The small screen takes the nearest multiple: at 4K, 0.21 of 3600 is 756 (twice 320), and 150% of it 1134 (4 times).
    const ScreenPlacement four_k = place_screens(ScreenLayout::TopCorner, 3840, 2160, ScreenCorner::BottomRight, kTopAspect, kCornerShare, true);
    MHF_CHECK(size_is(four_k.top, 3840, 2160, 3600, 2160) && size_is(four_k.bottom, 3840, 2160, 640, 480));
    const ScreenPlacement big = place_screens(ScreenLayout::TopCorner, 3840, 2160, ScreenCorner::BottomRight, kTopAspect, kCornerShare * 1.5f, true);
    MHF_CHECK(size_is(big.bottom, 3840, 2160, 1280, 960));
    // Smaller than its own size, it keeps the size asked for, on whole pixels: 0.21 of 3 times 400 is 252.
    const ScreenPlacement small = place_screens(ScreenLayout::TopCorner, 1366, 768, ScreenCorner::BottomRight, kTopAspect, kCornerShare * 0.5f, true);
    MHF_CHECK(size_is(small.top, 1366, 768, 1200, 720) && size_is(small.bottom, 1366, 768, 126, 95));
    MHF_CHECK(shown_scale(big, 2160) == 9);
    for (const auto [w, h] : {std::pair{1920, 1080}, std::pair{1280, 800}, std::pair{2560, 1440}, std::pair{1366, 768}, std::pair{801, 961}}) {
        for (int l = 0; l < kScreenLayouts; ++l) {
            const ScreenPlacement p = place_screens(static_cast<ScreenLayout>(l), w, h, ScreenCorner::BottomRight, kTopAspect, kCornerShare, true);
            for (const ScreenRect* r : {&p.top, &p.bottom}) {
                if (!r->shown) continue;
                MHF_CHECK(whole_px(r->x0, w) && whole_px(r->x1, w) && whole_px(r->y0, h) && whole_px(r->y1, h));
                MHF_CHECK(r->x0 >= -0.001f && r->x1 <= 1.001f && r->y0 >= -0.001f && r->y1 <= 1.001f);
                const float console_w = r == &p.top ? 400.0f : 320.0f;
                const float times = px(r->x1 - r->x0, w) / console_w;
                if (times < 1) continue; // a small screen asked smaller than its own size
                MHF_CHECK(std::fabs(times - std::round(times)) < 0.001f && times >= 1);
                MHF_CHECK(std::fabs(px(r->y1 - r->y0, h) - 240.0f * times) < 0.01f);
            }
        }
    }
    // Stacked on the console's own size times 2, and side by side, the screens touching.
    const ScreenPlacement stacked = place_screens(ScreenLayout::Stacked, 900, 1000, ScreenCorner::BottomRight, kTopAspect, kCornerShare, true);
    MHF_CHECK(size_is(stacked.top, 900, 1000, 800, 480) && size_is(stacked.bottom, 900, 1000, 640, 480));
    MHF_CHECK(std::fabs(stacked.top.y1 - stacked.bottom.y0) < 0.001f && std::fabs(px(stacked.bottom.x0 - stacked.top.x0, 900) - 80) < 0.01f);
    const ScreenPlacement side = place_screens(ScreenLayout::SideBySide, 1920, 1080, ScreenCorner::BottomRight, kTopAspect, kCornerShare, true);
    MHF_CHECK(size_is(side.top, 1920, 1080, 800, 480) && size_is(side.bottom, 1920, 1080, 640, 480) && std::fabs(side.top.x1 - side.bottom.x0) < 0.001f);
    // A window smaller than the console's size keeps the screens' shape as without it.
    const ScreenPlacement tiny = place_screens(ScreenLayout::TopOnly, 300, 200, ScreenCorner::BottomRight, kTopAspect, kCornerShare, true);
    const ScreenPlacement plain = place_screens(ScreenLayout::TopOnly, 300, 200);
    MHF_CHECK(std::fabs(tiny.top.x1 - plain.top.x1) < 0.001f && std::fabs(tiny.top.y1 - plain.top.y1) < 0.001f);
    MHF_CHECK(shown_scale(tiny, 200) == 1);
}

// The work thread runs what was recorded in order, with the data copied as it was then, whether it fits a batch or not.
void test_work_thread() {
    using mhf::ctr::WorkThread;
    std::vector<std::uint32_t> seen;
    std::thread::id worker;
    {
        WorkThread work("test");
        auto* out = &seen;
        for (std::uint32_t i = 0; i < 200000; ++i) { // many batches' worth
            work.post([out, i] { out->push_back(i); });
            work.submit_some();
        }
        std::uint32_t values[4] = {7, 8, 9, 10};
        const std::uint32_t* copied = work.copy(values, 4);
        values[0] = 99; // changed after recording: the work sees the copy
        work.post([out, copied] { out->push_back(copied[0] + copied[3]); });
        // Data larger than a batch goes in a batch of its own.
        const std::size_t big = WorkThread::kBatchSize * 2;
        auto* room = static_cast<std::uint8_t*>(work.room(big));
        for (std::size_t k = 0; k < big; ++k) room[k] = static_cast<std::uint8_t>(k);
        work.post([out, room, big] {
            std::uint32_t sum = 0;
            for (std::size_t k = 0; k < big; k += 4096) sum += room[k] + room[k + 4095];
            out->push_back(sum);
        });
        std::thread::id* where = &worker;
        work.run_now([where] { *where = std::this_thread::get_id(); });
        MHF_CHECK(worker != std::this_thread::get_id());
        MHF_CHECK(seen.size() == 200002);
        work.post([out] { out->push_back(1); }); // left for the destructor to run
    }
    for (std::uint32_t i = 0; i < 200000; ++i) {
        if (seen[i] != i) {
            MHF_CHECK(seen[i] == i);
            break;
        }
    }
    MHF_CHECK(seen[200000] == 17);
    std::uint32_t expected = 0;
    for (std::size_t k = 0; k < WorkThread::kBatchSize * 2; k += 4096) expected += static_cast<std::uint8_t>(k) + static_cast<std::uint8_t>(k + 4095);
    MHF_CHECK(seen[200001] == expected);
    MHF_CHECK(seen.size() == 200003 && seen.back() == 1);
}

// The interpreter's two ways of running the same instructions, over random ones: step(), which works each out, and run(),
// which keeps what it worked out. The registers, the flags and the memory must be the same after every one.
void check_interpreter() {
    using mhf::ctr::Interpreter;
    using mhf::ctr::recomp::Context;
    constexpr std::uint32_t kCode = 0x00100000, kWork = 0x00200000, kSize = 0x4000;
    struct Machine {
        mhf::ctr::GuestMemory memory;
        Interpreter interpreter{memory};
        std::uint32_t vfp[32] = {};
        std::uint32_t fpscr = 0;
        Context c{};
        Machine() {
            memory.map(kCode, 0x1000, true, "code");
            memory.map(kWork, kSize, true, "work");
            c.vfp = vfp;
            c.fpscr = &fpscr;
        }
    };
    const auto first = std::make_unique<Machine>(), second = std::make_unique<Machine>(); // large for the stack
    Machine& one = *first;
    Machine& many = *second;
    mhf::ctr::CodeLibrary none{{5, 0, 0, nullptr, 0, nullptr, nullptr}};
    std::mt19937 random(20261227);
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    for (std::uint32_t a = 0; a < kSize; a += 4) {
        const std::uint32_t v = random();
        one.memory.write32(kWork + a, v);
        many.memory.write32(kWork + a, v);
    }
    int different = 0, ran_well = 0;
    for (int i = 0; i < 300000; ++i) {
        // Any instruction with a condition, most of them always run; the kinds a compiler writes, more often.
        std::uint32_t op = random() & 0x0FFFFFFF;
        const std::uint32_t kind = below(10);
        if (kind < 3) op = (op & 0x01FFFFFF) | 0x02000000;                          // data processing, an immediate
        else if (kind < 5) op = (op & 0x01FFFF6F);                                  // registers, some shifted
        else if (kind < 7) op = (op & 0x01FFF07F) | 0x04000000 | below(2) << 24;    // LDR, STR
        else if (kind == 7) op = (op & 0x01FFFF0F) | 0x00000090 | below(4) << 5;    // halfwords and multiplies
        else if (kind == 8) op = (op & 0x00FFFFFF) | (0x0A + below(2)) << 24;       // branches
        if ((op & 0x0F000000) == 0x0F000000) continue;                              // an svc
        op |= (below(4) == 0 ? below(15) : 14u) << 28;
        const std::uint32_t at = kCode + below(64) * 4; // the same few places, with other code each time
        Context start{};
        for (int r = 0; r < 15; ++r) start.r[r] = below(3) == 0 ? static_cast<std::uint32_t>(random()) : below(3) == 0 ? below(64) : kWork + 0x1000 + below(0x2000);
        start.r[15] = at;
        start.n = below(2) != 0, start.z = below(2) != 0, start.c = below(2) != 0, start.v = below(2) != 0;
        for (Machine* m : {&one, &many}) {
            start.vfp = m->vfp, start.fpscr = &m->fpscr;
            m->c = start;
            m->memory.write32(at, op);
        }
        const auto run = [&](Machine& m, bool all) {
            try {
                std::uint32_t ran = 0;
                const auto result = all ? m.interpreter.run(m.c, none, 1, ran) : m.interpreter.step(m.c);
                if (result == Interpreter::Result::Undefined) m.c.r[15] = at; // run() leaves it there by itself
                return static_cast<int>(result);
            } catch (const mhf::ctr::GuestFault&) {
                m.c.r[15] = at;
                return -1;
            }
        };
        const int a = run(one, false), b = run(many, true);
        ran_well += a == 0 ? 1 : 0;
        const bool same = a == b && std::memcmp(one.c.r, many.c.r, sizeof one.c.r) == 0 && std::memcmp(&one.c.n, &many.c.n, 7) == 0 &&
                          std::memcmp(one.vfp, many.vfp, sizeof one.vfp) == 0;
        if (!same && ++different < 5) std::fprintf(stderr, "instruction %08X does not do the same (%d, %d)\n", op, a, b);
    }
    MHF_CHECK(different == 0 && ran_well > 100000);
    bool memory = true;
    for (std::uint32_t a = 0; a < kSize; a += 4) memory = memory && one.memory.read32(kWork + a) == many.memory.read32(kWork + a);
    MHF_CHECK(memory);

    // Several at once: a loop that ends where recompiled code starts, and one that is written over while it runs.
    const auto put = [&](std::uint32_t at, std::initializer_list<std::uint32_t> code) {
        for (const std::uint32_t op : code) many.memory.write32(at, op), at += 4;
    };
    const auto begin = [&](std::uint32_t at) {
        many.c = Context{};
        many.c.vfp = many.vfp, many.c.fpscr = &many.fpscr, many.c.r[15] = at;
    };
    const mhf::ctr::recomp::Entry entry[] = {{kCode + 0x100, [](Context*) {}}};
    mhf::ctr::CodeLibrary code{{5, 0, 1, entry, 0, nullptr, nullptr}};
    put(kCode, {0xE3A00005, 0xE2811002, 0xE2500001, 0x1AFFFFFC, 0xEA00003A}); // mov r0,#5; add r1,r1,#2; subs r0,r0,#1; bne; b
    begin(kCode);
    std::uint32_t ran = 0;
    MHF_CHECK(many.interpreter.run(many.c, code, 1000, ran) == Interpreter::Result::Ok);
    MHF_CHECK(ran == 17 && many.c.r[1] == 10 && many.c.r[15] == kCode + 0x100);
    begin(kCode);
    MHF_CHECK(many.interpreter.run(many.c, code, 7, ran) == Interpreter::Result::Ok && ran == 7);
    many.memory.write32(kCode + 4, 0xE2811004); // add r1,r1,#4 from here on
    MHF_CHECK(many.interpreter.run(many.c, code, 1000, ran) == Interpreter::Result::Ok && ran == 10);
    MHF_CHECK(many.c.r[1] == 2 * 2 + 4 * 3 && many.c.r[15] == kCode + 0x100);
}

// 3 Ultimate's steps by time (games/mh3u/time_steps.hpp): what is written into its executable, run.
void check_time_steps() {
    using Steps = mhf::mh3u::TimeSteps;
    constexpr std::uint32_t kStart = 0x00100000, kSize = 0x00a00000, kHeap = 0x08000000, kMain = kHeap + 0x100, kStep = kHeap + 0x400,
                            kStack = kHeap + 0xf00, kReturn = 0xe12fff1e;
    const auto link = [](std::uint32_t from, std::uint32_t to) { return 0xeb000000u | (((to - from - 8) >> 2) & 0xffffffu); };
    Bytes code(kSize, 0);
    const auto word = [&](std::uint32_t address, std::uint32_t value) { put32(code, address - kStart, value); };
    MHF_CHECK(!Steps::apply(code)); // another executable
    for (const auto& move : Steps::kMoves) word(move.at, link(move.at, move.to)), word(move.to, kReturn);
    for (const std::uint32_t at : Steps::kStamina) word(at, Steps::kMoveR1One);
    for (const auto& turn : Steps::kMonsterTurns) word(turn.at, turn.to);
    word(Steps::kSpin, Steps::kSpinStep);
    word(Steps::kCamera, Steps::kCameraTurn ^ 1u);
    const Bytes before = code;
    MHF_CHECK(!Steps::apply(code) && code == before); // one place changed by a mod: all stay
    word(Steps::kCamera, Steps::kCameraTurn);
    word(Steps::kSpin, Steps::kSpinStep ^ 1u);
    const Bytes other_spin = code;
    MHF_CHECK(!Steps::apply(code) && code == other_spin);
    word(Steps::kSpin, Steps::kSpinStep);
    MHF_CHECK(Steps::apply(code));
    // The executable edits coexist: changing defense preserves every TimeSteps hook and its spare code.
    for (const auto at : mhf::mh3u::BaseDefense::kSites) word(at, mhf::mh3u::BaseDefense::kOriginal);
    Bytes combined = code;
    for (const auto at : mhf::mh3u::BaseDefense::kSites) put32(combined, at - kStart, mhf::mh3u::BaseDefense::kReplacement);
    MHF_CHECK(mhf::mh3u::BaseDefense::apply(code, mhf::mh3u::kEurope, mhf::mh3u::kCartridge.text_size, true));
    MHF_CHECK(code == combined);

    mhf::ctr::GuestMemory memory;
    memory.map(kStart, kSize, true, "code");
    memory.map(mhf::mh3u::kCartridge.main & ~0xfffu, 0x1000, true, "data");
    memory.map(kHeap, 0x1000, true, "heap");
    for (std::uint32_t at = 0; at < kSize; at += 4) {
        std::uint32_t value = 0;
        std::memcpy(&value, &code[at], 4);
        if (value != 0) memory.write32(kStart + at, value);
    }
    const auto number = [&](std::uint32_t address, float value) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, 4);
        memory.write32(address, bits);
    };
    const auto number_at = [&](std::uint32_t address) {
        const std::uint32_t bits = memory.read32(address);
        float value = 0;
        std::memcpy(&value, &bits, 4);
        return value;
    };
    memory.write32(mhf::mh3u::kCartridge.main, kMain);
    mhf::ctr::Interpreter interpreter{memory};
    std::uint32_t vfp[32] = {}, fpscr = 0;
    Context c{};
    const auto call = [&](std::uint32_t at) { // from a call to what follows it
        c.vfp = vfp, c.fpscr = &fpscr;
        c.r[4] = 44, c.r[13] = kStack, c.r[15] = at, c.z = 1;
        for (int i = 0; i < 100 && c.r[15] != at + 4; ++i) {
            if (interpreter.step(c) != mhf::ctr::Interpreter::Result::Ok) return false; // not of the console's processor
        }
        return c.r[15] == at + 4 && c.r[4] == 44 && c.r[13] == kStack && c.z == 1;
    };
    const auto put_float = [&](int reg, float value) { std::memcpy(&vfp[reg], &value, 4); };
    for (const float time : {2.0f, 1.0f, 0.5f}) { // 30, 60 and 120 pictures a second
        number(kMain + 0x5c, time);
        for (const auto& move : Steps::kMoves) {
            for (std::uint32_t axis = 0; axis < 3; ++axis) number(kStep + 4 * axis, 8.0f * static_cast<float>(axis + 1));
            c.r[0] = kStep;
            MHF_CHECK(call(move.at));
            MHF_CHECK(number_at(kStep) == 4 * time && number_at(kStep + 4) == 8 * time && number_at(kStep + 8) == 12 * time);
        }
        for (const auto& turn : Steps::kMonsterTurns) { // through 0 and back, either way
            for (const auto& [from, by] : {std::pair{0x1000u, 0x5f8}, std::pair{0xff00u, 0x600}, std::pair{0x0100u, -0x600}}) {
                memory.write32(kStep + Steps::kAngle, from);
                c.r[0] = kStep, c.r[1] = from + static_cast<std::uint32_t>(by), c.r[2] = 22;
                MHF_CHECK(call(turn.at));
                const std::uint32_t now = (from + static_cast<std::uint32_t>(static_cast<int>(static_cast<float>(by) * time / 2))) & 0xffffu;
                MHF_CHECK(c.r[0] == kStep && c.r[1] == now && c.r[2] == 22 && memory.read32(kStep + Steps::kAngle) == now);
            }
        }
        put_float(1, 0.5f), put_float(3, 512.0f);
        c.r[0] = 7;
        MHF_CHECK(call(Steps::kCamera));
        float turn = 0;
        std::memcpy(&turn, &vfp[0], 4);
        MHF_CHECK(turn == 128 * time && c.r[0] == 7);
        number(kStep, time / 2); // what the game would add for a turn of the hammer's spin
        put_float(1, 0.0f);
        c.r[0] = 7, c.r[1] = kStep, c.r[14] = 55;
        MHF_CHECK(call(Steps::kSpin));
        float turns = 0;
        std::memcpy(&turns, &vfp[1], 4);
        MHF_CHECK(turns == 1.0f && c.r[0] == 7 && c.r[1] == kStep && c.r[14] == 55);
    }
    for (const std::uint32_t at : Steps::kStamina) MHF_CHECK(memory.read32(at) == Steps::kMoveR1Zero);
}

// Synthetic instructions only: run the UI's two additions and the effective-defense recomputation.
void check_base_defense() {
    constexpr std::uint32_t base = 0x00100000, text_size = 0x009ff5d0;
    constexpr std::uint32_t sites[] = {0x008ec7b8, 0x008ecb30, 0x008f2fc0};
    Bytes original(0x00a00000, 0);
    for (const auto at : sites) put32(original, at - base, 0xe2800032); // add r0, r0, #50
    Bytes enabled = original;
    (void)mhf::mh3u::BaseDefense::apply(enabled, mhf::mh3u::kEurope, text_size, true);
    Bytes expected = original;
    for (const auto at : sites) put32(expected, at - base, 0xe2800001);
    MHF_CHECK(enabled == expected); // nothing else, including mods at unrelated sites, changes
    Bytes disabled = original;
    MHF_CHECK(!mhf::mh3u::BaseDefense::apply(disabled, mhf::mh3u::kEurope, text_size, false));
    MHF_CHECK(disabled == original);

    mhf::ctr::GuestMemory memory;
    mhf::ctr::Interpreter interpreter{memory};
    for (const Bytes* executable : {&enabled, &disabled}) {
        const std::uint32_t expected_base = executable == &enabled ? 1u : 50u;
        for (const auto at : sites) {
            if (!memory.region_at(at).has_value()) memory.map(at & ~0xfffu, 0x1000, true, "defense probe");
            std::uint32_t word = 0;
            std::memcpy(&word, &(*executable)[at - base], 4);
            memory.write32(at, word);
            for (const std::uint32_t equipment : {0u, 20u}) {
                Context c{};
                c.r[0] = equipment;
                c.r[1] = 123;
                c.r[15] = at;
                c.n = c.z = c.c = c.v = true;
                MHF_CHECK(interpreter.step(c) == mhf::ctr::Interpreter::Result::Ok);
                MHF_CHECK(c.r[0] == equipment + expected_base);
                MHF_CHECK(c.r[1] == 123 && c.r[15] == at + 4 && c.n && c.z && c.c && c.v);
            }
        }
        // Original recompiled functions become stale at all three sites, so runtime uses the edited instructions.
        using namespace mhf::ctr::recomp;
        const Bytes add50{0x32, 0x00, 0x80, 0xe2};
        const Entry entries[] = {{sites[0], boot_commit}, {sites[1], boot_commit}, {sites[2], boot_commit}};
        const Piece pieces[] = {{sites[0], sites[0] + 4, fnv1a(add50)}, {sites[1], sites[1] + 4, fnv1a(add50)},
                                {sites[2], sites[2] + 4, fnv1a(add50)}};
        const Origin functions[] = {{0, 1, sites[0]}, {1, 1, sites[1]}, {2, 1, sites[2]}};
        const Run runs[] = {{0, 1}, {1, 2}, {2, 3}};
        const std::uint32_t owners[] = {0, 1, 2};
        std::uint8_t stale[3] = {};
        std::uint32_t starts[3] = {};
        const Origins origins{3, 3, pieces, functions, runs, owners, stale, starts};
        mhf::ctr::CodeLibrary library{{5, 0, 3, entries, 0, nullptr, &origins}};
        MHF_CHECK(library.has_origins());
        // ABI-compatible libraries can omit origins even at the current generation. They still run unchanged
        // titles, but check() cannot invalidate the compiled +50 functions when the opt-in edits their bytes.
        mhf::ctr::CodeLibrary legacy{{5, 5, 3, entries, 0, nullptr, nullptr}};
        MHF_CHECK(!legacy.has_origins());
        MHF_CHECK(legacy.check(memory) == 0);
        for (const auto at : sites) MHF_CHECK(legacy.lookup(at) == boot_commit);
        const bool changed = executable == &enabled;
        MHF_CHECK(library.check(memory) == (changed ? 3u : 0u));
        for (const auto at : sites) MHF_CHECK((library.lookup(at) == nullptr) == changed);
    }
}

void check_base_defense_guards() {
    using Defense = mhf::mh3u::BaseDefense;
    constexpr std::uint32_t base = 0x00100000, text_size = 0x009ff5d0;
    constexpr std::uint32_t sites[] = {0x008ec7b8, 0x008ecb30, 0x008f2fc0};
    Bytes original(0x00a00000, 0);
    for (const auto at : sites) put32(original, at - base, 0xe2800032);
    original[0x1234] = 77; // an unrelated code mod survives
    const auto rejected = [&](Bytes code, std::uint64_t id, std::uint32_t size) {
        const Bytes before = code;
        bool diagnosed = false;
        try {
            (void)Defense::apply(code, id, size, true);
        } catch (const std::runtime_error& e) {
            diagnosed = std::string(e.what()).find("--mh3u-no-defense-bonus") != std::string::npos;
        }
        MHF_CHECK(diagnosed);
        MHF_CHECK(code == before);
        return diagnosed && code == before;
    };
    // Stop on a missing guard so a RED implementation cannot write past a short synthetic image.
    if (!rejected(original, 0, text_size)) return;
    MHF_CHECK(rejected(original, mhf::mh3u::kNorthAmerica, text_size + 4));
    MHF_CHECK(rejected(original, mhf::mh3u::kEurope | 0x0000000e00000000ull, text_size)); // update id, not proven
    MHF_CHECK(rejected(original, mhf::mh3u::kEurope, text_size + 4));
    for (const auto at : sites) {
        Bytes mismatched = original;
        put32(mismatched, at - base, 0xe2800002);
        MHF_CHECK(rejected(mismatched, mhf::mh3u::kEurope, text_size));
        mismatched = original;
        put32(mismatched, at - base, 0xe2800001); // already changed is not silently accepted
        MHF_CHECK(rejected(mismatched, mhf::mh3u::kEurope, text_size));
    }
    for (const std::size_t length : {std::size_t{0}, std::size_t{text_size - 1}, std::size_t{sites[2] - base + 3}}) {
        Bytes short_code(original.begin(), original.begin() + length);
        MHF_CHECK(rejected(short_code, mhf::mh3u::kEurope, text_size));
        MHF_CHECK(!Defense::apply(short_code, 0, 0, false)); // off never validates or touches even unsupported images
    }
    Bytes enabled = original;
    MHF_CHECK(Defense::apply(enabled, mhf::mh3u::kEurope, text_size, true));
    Bytes american = original;
    MHF_CHECK(Defense::apply(american, mhf::mh3u::kNorthAmerica, text_size, true));
    for (const auto at : sites) put32(original, at - base, 0xe2800001);
    MHF_CHECK(enabled == original && american == original);
}

} // namespace

int main() {
    check_base_defense_guards();
    check_base_defense();
    check_interpreter();
    check_time_steps();
    test_memory();
    test_layouts();
    test_whole_layouts();
    test_work_thread();

    const auto path = std::filesystem::temp_directory_path() / "mhf_test_ctr_runtime.cci";
    {
        const Bytes title = build_title();
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(title.data()),
                                                     static_cast<std::streamsize>(title.size()));
    }
    {
        mhf::ctr::CtrImage image{path};
        MHF_CHECK(image.exheader().system_mode == 3 && image.exheader().kernel_version == 0x022C);

        // Boot: three svcs, then the first service request stops the run.
        using namespace mhf::ctr::recomp;
        const Entry entries[] = {{kText, boot_commit}, {kText + 4, boot_connect}, {kText + 8, boot_request}};
        const Piece pieces[] = {{kText, kText + 16, fnv1a(kTextBytes)}};
        const Origin functions[] = {{0, 1, kText}};
        const Run runs[] = {{0, 1}};
        const std::uint32_t owners[] = {0, 0, 0};
        std::uint8_t stale[1] = {};
        std::uint32_t starts[1] = {};
        const Origins origins{1, 1, pieces, functions, runs, owners, stale, starts};
        mhf::ctr::CodeLibrary code{{5, 5, 3, entries, 0, nullptr, &origins}};
        MHF_CHECK(code.lookup(kText + 4) == boot_connect && code.lookup(kText + 2) == nullptr);

        mhf::ctr::Process process{image, code};
        MHF_CHECK(process.app_memory() == 80u << 20);
        MHF_CHECK(process.linear_heap() == mhf::ctr::layout::kLinearHeapNew);
        MHF_CHECK(process.memory().read32(kText) == 0x44332211);
        MHF_CHECK(process.memory().read_string(kRo, 8) == "srv:");
        MHF_CHECK(process.memory().region_at(kData + 0x2F)->writable); // bss follows data
        MHF_CHECK(process.memory().read32(mhf::ctr::layout::kConfigMemory + 0x40) == 80u << 20);
        MHF_CHECK(process.context().r[13] == mhf::ctr::layout::kStackTop && process.context().r[15] == kText);
        MHF_CHECK(code.check(process.memory()) == 0 && starts[0] == kText);

        std::vector<std::string> trace;
        process.on_trace = [&](const std::string& line) { trace.push_back(line); };
        // srv: answers RegisterClient in the command buffer; past the hand-written code, the interpreter runs the
        // svc that ends the title.
        const mhf::ctr::Stop stop = process.run(1'000'000);
        MHF_CHECK(stop.kind == mhf::ctr::Stop::Kind::Exit);
        const std::uint32_t buffer = mhf::ctr::layout::kTlsArea + mhf::ctr::layout::kIpcBuffer;
        MHF_CHECK(process.memory().read32(buffer) == 0x00010040 && process.memory().read32(buffer + 4) == 0);
        MHF_CHECK(process.context().r[0] == 0 && process.context().r[15] == kText + 16);
        MHF_CHECK(process.context().r[5] == mhf::ctr::layout::kLinearHeapNew); // what ControlMemory returned
        MHF_CHECK(process.memory().region_at(mhf::ctr::layout::kLinearHeapNew)->name == "linear heap");
        MHF_CHECK(process.counters().svcs == 4 && process.counters().instructions == 14);
        MHF_CHECK(process.counters().interpreted == 1 && process.interpreted_entries().count(kText + 12) == 1);
        MHF_CHECK(trace.size() == 3); // ControlMemory, ConnectToPort and srv:RegisterClient

        // Code whose bytes changed in memory never runs.
        process.memory().write8(kText + 3, 0);
        MHF_CHECK(code.check(process.memory()) == 1 && stale[0] == 1 && starts[0] == kNoStart);
        MHF_CHECK(code.lookup(kText) == nullptr);

        // Nor does the generator's own code for a routine there, whose entry names no function.
        const std::uint32_t none[] = {kNoOrigin, 0, 0};
        const Origins own{1, 1, pieces, functions, runs, none, stale, starts};
        mhf::ctr::CodeLibrary routine{{5, 5, 3, entries, 0, nullptr, &own}};
        MHF_CHECK(routine.check(process.memory()) == 1 && routine.lookup(kText) == nullptr && !routine.may_start(kText));
        process.memory().write8(kText + 3, 0x44);
        MHF_CHECK(routine.check(process.memory()) == 0 && routine.lookup(kText) == boot_commit && routine.may_start(kText));
    }
    {
        // An instruction left to the interpreter, and a write to text, each stop the run and say why.
        mhf::ctr::CtrImage image{path};
        using namespace mhf::ctr::recomp;
        const Entry interpret[] = {{kText, needs_interpreter}};
        mhf::ctr::CodeLibrary code{{5, 0, 1, interpret, 0, nullptr, nullptr}};
        mhf::ctr::Process process{image, code};
        const mhf::ctr::Stop stop = process.run(1000);
        MHF_CHECK(stop.kind == mhf::ctr::Stop::Kind::NotImplemented && process.counters().interpreted == 1);
        MHF_CHECK(stop.message.find("0xEE000000") != std::string::npos);

        const Entry write[] = {{kText, writes_text}};
        mhf::ctr::CodeLibrary code2{{5, 0, 1, write, 0, nullptr, nullptr}};
        mhf::ctr::Process process2{image, code2};
        MHF_CHECK(process2.run(1000).kind == mhf::ctr::Stop::Kind::Fault);
        MHF_CHECK(process2.memory().read32(kText) == 0x44332211);
        MHF_CHECK(process2.run(1000).kind == mhf::ctr::Stop::Kind::Fault); // a stopped process stays stopped
    }
    {
        // A strex only goes through when no other thread ran since its ldrex.
        mhf::ctr::CtrImage image{path};
        using namespace mhf::ctr::recomp;
        const Entry steps[] = {{kText, monitor_create}, {kText + 4, monitor_sleep}, {kText + 8, monitor_look},
                               {kText + 12, monitor_exit}, {kText + 20, monitor_other}};
        mhf::ctr::CodeLibrary code{{5, 0, 5, steps, 0, nullptr, nullptr}};
        mhf::ctr::Process process{image, code};
        MHF_CHECK(process.run(1'000'000).kind == mhf::ctr::Stop::Kind::Exit);
        MHF_CHECK(monitor_after_other == 0 && monitor_after_itself == 1);
    }
    {
        mhf::ctr::CtrImage image{path};
        using namespace mhf::ctr::recomp;
        const Entry steps[] = {{kText, dup_create}, {kText + 4, dup_duplicate}, {kText + 8, dup_signal}, {kText + 12, dup_close},
                               {kText + 16, dup_clear}, {kText + 20, dup_wait}, {kText + 24, dup_exit}};
        mhf::ctr::CodeLibrary code{{5, 0, 7, steps, 0, nullptr, nullptr}};
        mhf::ctr::Process process{image, code};
        MHF_CHECK(process.run(1000).kind == mhf::ctr::Stop::Kind::Exit);
        const auto& r = process.context().r;
        MHF_CHECK(r[5] != r[6]);
        MHF_CHECK(r[7] == 0);          // closed
        MHF_CHECK(r[8] == 0xD8E007F7); // the first handle is gone
        MHF_CHECK(r[9] == 0);          // the copy's event was signalled through the first handle
    }
    {
        // A game with its update runs the update's executable, as the game's own title; an update of another game, or a
        // game in its place, is refused.
        const auto update_path = std::filesystem::temp_directory_path() / "mhf_test_ctr_update.cci";
        const auto write_update = [&](std::uint64_t title_id) {
            Bytes b = build_title();
            for (int i = 0; i < 8; ++i) b[static_cast<std::size_t>(kNcch + 0x118 + i)] = static_cast<std::uint8_t>(title_id >> (8 * i));
            b[kExeFs + 0x200] = 0x55; // the executable's first byte
            std::ofstream(update_path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
        };
        mhf::ctr::CtrImage image{path};
        using namespace mhf::ctr::recomp;
        const Entry entry[] = {{kText, needs_interpreter}};
        mhf::ctr::CodeLibrary code{{5, 0, 1, entry, 0, nullptr, nullptr}};
        write_update(image.program_id() | mhf::ctr::CtrImage::kUpdateBits);
        {
            mhf::ctr::CtrImage update{update_path};
            mhf::ctr::Process process{image, code, {}, &update};
            MHF_CHECK(process.memory().read32(kText) == 0x44332255);
        }
        const auto refused = [&] {
            mhf::ctr::CtrImage update{update_path};
            try {
                mhf::ctr::Process process{image, code, {}, &update};
            } catch (const std::runtime_error&) {
                return true;
            }
            return false;
        };
        write_update((image.program_id() + 0x100) | mhf::ctr::CtrImage::kUpdateBits);
        MHF_CHECK(refused());
        write_update(image.program_id());
        MHF_CHECK(refused());
        std::filesystem::remove(update_path);
    }
    {
        // Code for another version of the interface is refused.
        bool refused = false;
        try {
            mhf::ctr::CodeLibrary code{{6, 0, 0, nullptr, 0, nullptr, nullptr}};
        } catch (const std::runtime_error&) {
            refused = true;
        }
        MHF_CHECK(refused);
    }
    std::filesystem::remove(path);
    return mhf::test::finish("ctr_runtime");
}
