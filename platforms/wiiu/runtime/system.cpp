// The rest of coreinit and the small libraries: heaps, text output, settings, and what a game asks at its start.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "guest.hpp"

namespace mhf::wiiu {
uint32_t main_memory_start = 0, main_memory_end = 0;
namespace {
// Heaps -----------------------------------------------------------------------------------------------------------------
struct Heap {
    uint32_t start = 0, end = 0;
    bool frame = false, zero = false;
    std::map<uint32_t, uint32_t> free, used;  // by address: size
    uint32_t head = 0, tail = 0;              // a frame heap's
};
std::map<uint32_t, Heap> heaps;

uint32_t make_heap(uint32_t base, uint32_t size, uint32_t flags, bool frame) {
    base = (base + 3) & ~3u;
    Heap& h = heaps[base];
    h = {};
    h.start = base + 0x80, h.end = (base + size) & ~3u, h.frame = frame, h.zero = flags & 1;
    h.free[h.start] = h.end - h.start, h.head = h.start, h.tail = h.end;
    s32(base, frame ? 0x46524d48 : 0x45585048);
    return base;
}

uint32_t allocate(uint32_t handle, uint32_t size, int32_t alignment) {
    const auto found = heaps.find(handle);
    if (found == heaps.end()) return 0;
    Heap& h = found->second;
    size = std::max((size + 3) & ~3u, 4u);
    const uint32_t a = std::max(std::abs(alignment), 4);
    uint32_t at = 0;
    if (h.frame) {
        if (alignment >= 0) {
            at = (h.head + a - 1) & ~(a - 1);
            if (at + size > h.tail || at + size < at) return 0;
            h.head = at + size;
        } else {
            at = (h.tail - size) & ~(a - 1);
            if (size > h.tail || at < h.head) return 0;
            h.tail = at;
        }
    } else {
        const auto take = [&](std::map<uint32_t, uint32_t>::iterator block, uint32_t from) {
            const auto [start, length] = *block;
            h.free.erase(block);
            if (from > start) h.free[start] = from - start;
            if (start + length > from + size) h.free[from + size] = start + length - from - size;
            h.used[from] = size;
            return from;
        };
        if (alignment >= 0) {
            for (auto b = h.free.begin(); b != h.free.end() && !at; ++b) {
                const uint32_t from = (b->first + a - 1) & ~(a - 1);
                if (from - b->first <= b->second && b->second - (from - b->first) >= size) at = take(b, from);
                if (at) break;
            }
        } else {
            for (auto b = h.free.end(); b != h.free.begin();) {
                --b;
                if (b->second < size) continue;
                const uint32_t from = (b->first + b->second - size) & ~(a - 1);
                if (from >= b->first) {
                    at = take(b, from);
                    break;
                }
            }
        }
        if (!at) return 0;
    }
    if (h.zero) std::memset(P(at), 0, size);
    return at;
}

void release(uint32_t handle, uint32_t at) {
    const auto found = heaps.find(handle);
    if (found == heaps.end() || !at) return;
    Heap& h = found->second;
    const auto block = h.used.find(at);
    if (block == h.used.end()) return;
    uint32_t start = at, size = block->second;
    h.used.erase(block);
    auto next = h.free.lower_bound(start);
    if (next != h.free.end() && start + size == next->first) size += next->second, next = h.free.erase(next);
    if (next != h.free.begin()) {
        const auto before = std::prev(next);
        if (before->first + before->second == start) start = before->first, size += before->second, h.free.erase(before);
    }
    h.free[start] = size;
}

uint32_t largest(uint32_t handle, int32_t alignment) {
    const auto found = heaps.find(handle);
    if (found == heaps.end()) return 0;
    const Heap& h = found->second;
    const uint32_t a = std::max(std::abs(alignment), 4);
    if (h.frame) return h.tail - std::min(h.tail, (h.head + a - 1) & ~(a - 1));
    uint32_t best = 0;
    for (const auto [start, size] : h.free) {
        const uint32_t lost = ((start + a - 1) & ~(a - 1)) - start;
        if (size > lost) best = std::max(best, size - lost);
    }
    return best;
}

constexpr uint32_t kMem1 = 0xf4000000, kMem1Size = 0x02000000, kForeground = 0xe0000000, kForegroundSize = 0x02800000;
uint32_t base_heap(uint32_t arena) {
    static uint32_t handles[9]{};
    if (arena > 8) return 0;
    if (!handles[arena]) {
        if (arena == 0) handles[0] = make_heap(kMem1, kMem1Size, 0, true);
        else if (arena == 8) handles[8] = make_heap(kForeground, kForegroundSize, 0, true);
        else if (arena == 1) {
            handles[1] = make_heap(main_memory_start, main_memory_end - main_memory_start, 0, false);
        }
    }
    return handles[arena];
}
}  // namespace

WIIU_FUNCTION(MEMGetBaseHeapHandle) { c->r[3] = base_heap(c->r[3]); }
WIIU_FUNCTION(MEMCreateExpHeapEx) { c->r[3] = make_heap(c->r[3], c->r[4], c->r[5], false); }
WIIU_FUNCTION(MEMDestroyExpHeap) { heaps.erase(c->r[3]); }
WIIU_FUNCTION(MEMAllocFromExpHeapEx) { c->r[3] = allocate(c->r[3], c->r[4], static_cast<int32_t>(c->r[5])); }
WIIU_FUNCTION(MEMAllocFromFrmHeapEx) { c->r[3] = allocate(c->r[3], c->r[4], static_cast<int32_t>(c->r[5])); }
WIIU_FUNCTION(MEMFreeToExpHeap) { release(c->r[3], c->r[4]); }
WIIU_FUNCTION(MEMFreeToFrmHeap) {
    const auto h = heaps.find(c->r[3]);
    if (h == heaps.end()) return;
    if (c->r[4] & 1) h->second.head = h->second.start;
    if (c->r[4] & 2) h->second.tail = h->second.end;
}
WIIU_FUNCTION(MEMGetAllocatableSizeForExpHeapEx) { c->r[3] = largest(c->r[3], static_cast<int32_t>(c->r[4])); }
WIIU_FUNCTION(MEMGetAllocatableSizeForFrmHeapEx) { c->r[3] = largest(c->r[3], static_cast<int32_t>(c->r[4])); }
WIIU_FUNCTION(MEMGetTotalFreeSizeForExpHeap) {
    uint32_t total = 0;
    if (const auto h = heaps.find(c->r[3]); h != heaps.end())
        for (const auto [at, size] : h->second.free) total += size;
    c->r[3] = total;
}
WIIU_FUNCTION(MEMGetSizeForMBlockExpHeap) {
    const uint32_t at = c->r[3];
    c->r[3] = 0;
    for (const auto& [handle, h] : heaps)
        if (const auto b = h.used.find(at); b != h.used.end()) c->r[3] = b->second;
}
WIIU_FUNCTION(MEMAllocFromDefaultHeap) { c->r[3] = allocate(base_heap(1), c->r[3], 64); }
WIIU_FUNCTION(MEMAllocFromDefaultHeapEx) { c->r[3] = allocate(base_heap(1), c->r[3], static_cast<int32_t>(c->r[4])); }
WIIU_FUNCTION(MEMFreeToDefaultHeap) { release(base_heap(1), c->r[3]); }
WIIU_FUNCTION(MEMInitAllocatorForExpHeap) { s32(c->r[3], 0), s32(c->r[3] + 4, c->r[4]), s32(c->r[3] + 8, c->r[5]); }
WIIU_FUNCTION(MEMAllocFromAllocator) {
    const uint32_t a = c->r[3], functions = l32(a);
    c->r[3] = functions ? call_guest(c, l32(functions), {a, c->r[4]}) : allocate(l32(a + 4), c->r[4], static_cast<int32_t>(l32(a + 8)));
}
WIIU_FUNCTION(MEMFreeToAllocator) {
    const uint32_t a = c->r[3], functions = l32(a);
    if (functions) call_guest(c, l32(functions + 4), {a, c->r[4]});
    else release(l32(a + 4), c->r[4]);
}

WIIU_FUNCTION(OSGetMemBound) {
    const bool first = c->r[3] == 1;
    if (c->r[4]) s32(c->r[4], first ? kMem1 : main_memory_start);
    if (c->r[5]) s32(c->r[5], first ? kMem1Size : main_memory_end - main_memory_start);
    c->r[3] = 0;
}
WIIU_FUNCTION(OSGetForegroundBucketFreeArea) {
    if (c->r[3]) s32(c->r[3], kForeground);
    if (c->r[4]) s32(c->r[4], kForegroundSize);
    c->r[3] = 1;
}
WIIU_FUNCTION(memcpy) { std::memmove(P(c->r[3]), P(c->r[4]), c->r[5]); }
WIIU_FUNCTION(memmove) { std::memmove(P(c->r[3]), P(c->r[4]), c->r[5]); }
WIIU_FUNCTION(memset) { std::memset(P(c->r[3]), static_cast<int>(c->r[4]), c->r[5]); }
WIIU_FUNCTION(DMAECopyMem) {  // words, with the swap it is asked for
    const uint32_t out = c->r[3], in = c->r[4], words = c->r[5], swap = c->r[6];
    std::memmove(P(out), P(in), words * 4);
    for (uint32_t i = 0; swap && i < words; ++i) {
        uint32_t v = l32(out + 4 * i);
        s32(out + 4 * i, swap == 2 ? __builtin_bswap32(v) : (v & 0x00ff00ff) << 8 | (v >> 8 & 0x00ff00ff));
    }
    static uint64_t copies = 0;  // done already, so any number will do; the clock is slow for thousands of these in a picture
    set_pair(c, ++copies);
}
WIIU_RETURNS(DMAEWaitDone, 1)

// Text ------------------------------------------------------------------------------------------------------------------
namespace {
std::string format(MhfPpc* c, uint32_t text, int general) {
    std::string out;
    int floats = 1;
    uint32_t more = c->r[1] + 8;
    const auto word = [&] {
        if (general <= 10) return c->r[general++];
        const uint32_t v = l32(more);
        return more += 4, v;
    };
    for (const char* p = reinterpret_cast<const char*>(P(text)); *p; ++p) {
        if (*p != '%') {
            out += *p;
            continue;
        }
        std::string spec = "%";
        bool wide = false;
        for (++p; *p && !std::strchr("diouxXcsfFgGeEp%", *p); ++p) {
            if (*p == '*') spec += std::to_string(static_cast<int32_t>(word()));
            else if (*p == 'l') wide = p[1] == 'l' || wide;
            else if (*p != 'h' && *p != 'z') spec += *p;
        }
        if (!*p) break;
        char buffer[512];
        if (*p == '%') out += '%';
        else if (*p == 's') std::snprintf(buffer, sizeof buffer, (spec + 's').c_str(), text_at(word()).c_str()), out += buffer;
        else if (std::strchr("fFgGeE", *p)) std::snprintf(buffer, sizeof buffer, (spec + *p).c_str(), c->f[floats++]), out += buffer;
        else if (wide) {
            if (!(general & 1)) ++general;
            const uint64_t high = word(), v = high << 32 | word();
            std::snprintf(buffer, sizeof buffer, (spec + "ll" + *p).c_str(), v), out += buffer;
        } else std::snprintf(buffer, sizeof buffer, (spec + (*p == 'p' ? 'x' : *p)).c_str(), word()), out += buffer;
    }
    return out;
}
}  // namespace
WIIU_FUNCTION(OSReport) {
    const std::string s = format(c, c->r[3], 4);
    std::printf("[game] %s%s", s.c_str(), s.ends_with('\n') ? "" : "\n");
}
WIIU_FUNCTION(OSConsoleWrite) { std::printf("[game] %.*s\n", static_cast<int>(c->r[4]), P(c->r[3])); }
WIIU_FUNCTION(OSPanic) {
    std::printf("the game stopped itself: %s:%u: %s\n", text_at(c->r[3]).c_str(), c->r[4], format(c, c->r[5], 6).c_str());
    print_threads();
    stop(3);
}
WIIU_FUNCTION(exit) { std::printf("the game ended (%d)\n", static_cast<int>(c->r[3])), stop(0); }
WIIU_FUNCTION(_Exit) { std::printf("the game ended (%d)\n", static_cast<int>(c->r[3])), stop(0); }

// The console -----------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(OSGetSystemInfo) {
    static const uint32_t at = [] {
        const uint32_t p = guest_allocate(0x20);
        s32(p, 248625000), s32(p + 4, 1243125000), s32(p + 0x10, 512 << 10), s32(p + 0x14, 2 << 20), s32(p + 0x18, 512 << 10), s32(p + 0x1c, 0x40500000);
        return p;
    }();
    c->r[3] = at;
}
WIIU_RETURNS(bspGetHardwareVersion, 0x25100028)
WIIU_FUNCTION(MCP_Open) { c->r[3] = 0x10; }
WIIU_RETURNS(MCP_Close, 0)
// The console comes from where the game was sold: 1 Japan, 2 America, 4 Europe. A disc's regions are in its meta.xml.
static uint32_t console_region() {
    static const uint32_t region = [] {
        const std::vector<uint8_t> file = read_archive_file("/meta/meta.xml");
        const std::string text(file.begin(), file.end());
        const size_t at = text.find("<region "), value = at == std::string::npos ? at : text.find('>', at);
        const unsigned long sold = value == std::string::npos ? 0 : std::strtoul(text.c_str() + value + 1, nullptr, 16);
        return sold & 4 ? 4u : sold & 2 ? 2u : sold & 1 ? 1u : 4u;
    }();
    return region;
}
WIIU_FUNCTION(MCP_GetSysProdSettings) {
    std::memset(P(c->r[4]), 0, 0x46);
    s8(c->r[4], console_region()), s8(c->r[4] + 4, console_region());
    c->r[3] = 0;
}
WIIU_RETURNS(UCOpen, 0x20)
WIIU_RETURNS(UCClose, 0)
WIIU_FUNCTION(UCReadSysConfig) {
    for (uint32_t i = 0; i < c->r[4]; ++i) {
        const uint32_t e = c->r[5] + 0x54 * i, type = l32(e + 0x44), data = l32(e + 0x50);
        const std::string name = text_at(e);
        const uint32_t country = console_region() == 4 ? 110 : console_region() == 2 ? 49 : 1;  // the United Kingdom, the United States, Japan
        const uint32_t value = name == "cafe.language" ? 1 : name == "cafe.cntry_reg" ? country : 0;
        s32(e + 0x48, 0);
        if (data && type == 1) s8(data, value);
        else if (data && type == 2) s16(data, value);
        else if (data && type == 3) s32(data, value);
        else if (data) std::memset(P(data), 0, l32(e + 0x4c));
        std::printf("setting asked: %s\n", name.c_str());
    }
    c->r[3] = 0;
}
WIIU_RETURNS(UCWriteSysConfig, 0)
WIIU_RETURNS(UCDeleteSysConfig, 0)
WIIU_FUNCTION(OSDynLoad_Acquire) {
    static std::map<std::string, uint32_t> modules;
    uint32_t& handle = modules[text_at(c->r[3])];
    if (!handle) handle = 0x1000 + static_cast<uint32_t>(modules.size());
    s32(c->r[4], handle), c->r[3] = 0;
}
static const char* guest_name(const std::string& name) { return reinterpret_cast<const char*>(P(guest_text(name))); }
WIIU_FUNCTION(OSDynLoad_FindExport) {
    const std::string name = text_at(c->r[5]);
    uint32_t at = c->r[4] ? 0 : function_address(name);
    if (!at && !c->r[4]) {  // the system's own windows (errors, the keyboard): there, and doing nothing
        Registration(guest_name(name), [](MhfPpc* r) { r->r[3] = 0; });
        at = function_address(name);
        std::printf("does nothing yet: %s\n", name.c_str());
    }
    s32(c->r[6], at), c->r[3] = at ? 0 : 0xbad10001;
}
WIIU_FUNCTION(__gh_set_errno) {}
WIIU_FUNCTION(OSReadRegister16) { c->r[3] = 0; }

// The one process of a game is always in front.
WIIU_RETURNS(ProcUIProcessMessages, 0)

WIIU_RETURNS(GetNumOfAccounts__Q2_2nn3actFv, 1)
WIIU_RETURNS(GetSlotNo__Q2_2nn3actFv, 1)
WIIU_FUNCTION(IsSlotOccupied__Q2_2nn3actFUc) { c->r[3] = (c->r[3] & 255) == 1; }
WIIU_RETURNS(GetPersistentId__Q2_2nn3actFv, 0x80000001)
WIIU_FUNCTION(GetTransferableId__Q2_2nn3actFUi) { set_pair(c, 0x1234567800000001ull); }
WIIU_FUNCTION(GetMii__Q2_2nn3actFP12FFLStoreData) { std::memset(P(c->r[3]), 0, 96), c->r[3] = 0; }
WIIU_FUNCTION(IsApplicationConnected__Q2_2nn2acFPb) { s8(c->r[3], 0), c->r[3] = 0; }
}  // namespace mhf::wiiu
