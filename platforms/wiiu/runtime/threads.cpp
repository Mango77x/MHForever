// Threads, their locks and the clock (coreinit).
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <list>
#include <thread>

#include "guest.hpp"
#include "play_host.hpp"
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <ucontext.h>
#endif

namespace mhf::wiiu {
uint32_t small_data = 0, small_data2 = 0;

namespace {
constexpr int kSlice = 20000;
enum class State { Ready, Waiting, Done };
struct Thread {
    MhfPpc registers{};
    uint32_t guest = 0, entry = 0, argument0 = 0, argument1 = 0, object = 0, result = 0;
    int priority = 16, affinity = 7, suspended = 1;
    State state = State::Ready;
    uint64_t deadline = 0, last = 0;
    bool timed_out = false, detached = false, reported = false;
    std::string name;
    std::function<void(MhfPpc*)> body;
#if defined(_WIN32)
    void* fiber = nullptr;
#else
    ucontext_t fiber{};
    std::vector<char> stack;
#endif
};
std::list<Thread> threads;
Thread* current = nullptr;
Thread main_loop;
bool stopping = false, interrupts = true;
int exit_code = 0, next_core = 0;
uint64_t order = 0;
uint16_t next_id = 1;

void jump(Thread* from, Thread* to) {
#if defined(_WIN32)
    (void)from;
    SwitchToFiber(to->fiber);
#else
    swapcontext(&from->fiber, &to->fiber);
#endif
}

uint64_t host_ticks() {
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    const uint64_t ns = duration_cast<nanoseconds>(steady_clock::now() - start).count();
    return ns / 1000000000 * kTicksPerSecond + ns % 1000000000 * kTicksPerSecond / 1000000000;
}

void set_state(Thread& t, State s) {
    t.state = s;
    if (t.guest) s8(t.guest + 0x324, s == State::Ready ? (&t == current ? 2 : 1) : s == State::Waiting ? 4 : 0);
}

uint64_t picture_at = ~0ull / 2;

Thread* pick() {
    const uint64_t now = system_ticks();
    if (now > picture_at + 5 * kTicksPerSecond) {  // no picture for five seconds: say what everything waits for
        picture_at = ~0ull / 2;
        std::printf("no picture for five seconds\n"), print_threads(), std::fflush(stdout);
    }
    for (Thread& t : threads)
        if (t.state == State::Waiting && t.deadline && now >= t.deadline) t.timed_out = true, set_state(t, State::Ready);
    // Each core runs its most urgent thread; the host gives the three of them turns.
    for (int k = 0; k < 3; ++k) {
        const int core = (next_core + k) % 3;
        Thread* best = nullptr;
        for (Thread& t : threads)
            if (t.state == State::Ready && t.suspended <= 0 && t.affinity >> core & 1 &&
                (!best || t.priority < best->priority || (t.priority == best->priority && t.last < best->last)))
                best = &t;
        if (best) return next_core = (core + 1) % 3, best;
    }
    return nullptr;
}

void switch_thread() {
    Thread* from = current;
    for (;;) {
        if (stopping) {
            current = nullptr;
            return jump(from, &main_loop);
        }
        if (Thread* to = pick()) {
            to->last = ++order;
            to->registers.slice = kSlice;
            current = to;
            if (to != from) jump(from, to);
            return;
        }
        const Timed timed(Spent::Idle);
        uint64_t next = system_ticks() + kTicksPerSecond / 100;
        for (Thread& t : threads)
            if (t.state == State::Waiting && t.deadline) next = std::min(next, t.deadline);
        const uint64_t now = system_ticks();
        if (next > now + kTicksPerSecond / 1000) std::this_thread::sleep_for(std::chrono::microseconds(500));
        else std::this_thread::yield();
    }
}

void finish(uint32_t result) {
    Thread& t = *current;
    t.result = result;
    if (t.guest) s32(t.guest + 0x334, result);
    set_state(t, State::Done);
    wake(t.guest + 0x368);
    switch_thread();
}

void run_thread() {
    Thread& t = *current;
    if (t.body) t.body(&t.registers);
    else {
        t.registers.r[3] = t.argument0, t.registers.r[4] = t.argument1;
        mhf_host.find(t.entry)(&t.registers);
    }
    finish(t.registers.r[3]);
}
#if defined(_WIN32)
void CALLBACK fiber_main(void*) { run_thread(); }
#else
void fiber_main() { run_thread(); }
#endif

Thread& create(uint32_t stack_top) {
    threads.emplace_back();
    Thread& t = threads.back();
    t.registers.r[1] = (stack_top & ~15u) - 32;
    s32(t.registers.r[1], 0);
    t.registers.r[2] = small_data2, t.registers.r[13] = small_data;
    t.registers.slice = kSlice;
#if defined(_WIN32)
    t.fiber = CreateFiberEx(64 << 10, 4 << 20, FIBER_FLAG_FLOAT_SWITCH, fiber_main, nullptr);
#else
    t.stack.resize(4 << 20);
    getcontext(&t.fiber);
    t.fiber.uc_stack.ss_sp = t.stack.data(), t.fiber.uc_stack.ss_size = t.stack.size();
    makecontext(&t.fiber, fiber_main, 0);
#endif
    return t;
}

Thread* by_guest(uint32_t guest) {
    if (!guest) return current;
    for (auto t = threads.rbegin(); t != threads.rend(); ++t)
        if (t->guest == guest) return &*t;
    return nullptr;
}

void write_header(Thread& t) {
    std::memset(P(t.guest), 0, 0x6a0);
    s32(t.guest + 0x320, 0x74487244);
    s16(t.guest + 0x326, next_id++);
    s32(t.guest + 0x328, t.suspended), s32(t.guest + 0x32c, t.priority), s32(t.guest + 0x330, t.priority);
    set_state(t, State::Ready);
}
}  // namespace

static std::atomic<uint64_t> held_at = 0, lost = 0;  // the presenter asks for the time from its thread
uint64_t system_ticks() {
    if (const uint64_t held = held_at) return held;
    return host_ticks() + kTicksPerSecond - lost;
}
void hold_time(bool on) {
    if (on) return void(held_at = system_ticks());
    lost = host_ticks() + kTicksPerSecond - held_at;
    held_at = 0;
}
uint64_t calendar_ticks() {
    static const uint64_t base = [] {
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        return static_cast<uint64_t>(now - 946684800) * kTicksPerSecond;
    }();
    return base + system_ticks();
}
MhfPpc* current_registers() { return current ? &current->registers : nullptr; }

bool wait_on(uint32_t object, uint64_t deadline) {
    Thread& t = *current;
    t.object = object, t.deadline = deadline, t.timed_out = false;
    set_state(t, State::Waiting);
    switch_thread();
    t.object = 0, t.deadline = 0;
    return !t.timed_out;
}
void wake(uint32_t object) {
    for (Thread& t : threads)
        if (t.state == State::Waiting && t.object == object && object) set_state(t, State::Ready);
}
void sleep_until(uint64_t ticks) { wait_on(0, std::max<uint64_t>(ticks, 1)); }
void picture_done() { picture_at = system_ticks(); }
void yield_turn() { switch_thread(); }
void stop(int code) { stopping = true, exit_code = code, switch_thread(); }

void start_threads(uint32_t entry, uint32_t stack_size) {
#if defined(_WIN32)
    main_loop.fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
#endif
    const uint32_t stack = guest_allocate(stack_size, 4096);
    Thread& t = create(stack + stack_size);
    t.guest = guest_allocate(0x6a0), t.entry = entry, t.suspended = 0, t.name = "main", t.affinity = 2;
    write_header(t);
    s32(t.guest + 0x390, stack + stack_size), s32(t.guest + 0x394, stack);
    current = &t;
    jump(&main_loop, &t);
    host_close();
    std::fflush(stdout);
    std::_Exit(exit_code);
}

void start_native_thread(const char* name, int priority, std::function<void(MhfPpc*)> body) {
    Thread& t = create(guest_allocate(65536, 4096) + 65536);
    t.guest = guest_allocate(0x6a0), t.priority = priority, t.suspended = 0, t.name = name, t.body = std::move(body);
    write_header(t);
}

void print_threads() {
    for (Thread& t : threads) {
        if (t.state == State::Done) continue;
        std::printf("thread %08x %-24s priority %d cores %d suspended %d %s object %08x lr %08x", t.guest, t.name.c_str(), t.priority, t.affinity, t.suspended,
                    &t == current ? "running" : t.state == State::Ready ? "ready" : "waiting", t.object, t.registers.lr);
        uint32_t frame = t.registers.r[1];
        for (int i = 0; i < 10 && frame >= 0x10000000 && (frame < 0x50000000 || frame >= 0xc1000000); ++i) {
            frame = l32(frame);
            if (frame) std::printf(" %08x", l32(frame + 4));
        }
        std::printf("\n");
    }
}

void host_turn(MhfPpc* c) {
    c->slice = kSlice;
    if (interrupts) switch_thread();
}

// The clock ----------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(OSGetTime) { set_pair(c, calendar_ticks()); }
WIIU_FUNCTION(OSGetSystemTime) { set_pair(c, system_ticks()); }
WIIU_FUNCTION(OSSleepTicks) { sleep_until(system_ticks() + pair(c, 3)); }
namespace {
int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
void write_calendar(uint32_t at, uint64_t ticks) {
    const uint64_t seconds = ticks / kTicksPerSecond, micro = ticks % kTicksPerSecond * 1000000 / kTicksPerSecond;
    const int64_t days = seconds / 86400 + 10957, z = days + 719468, era = z / 146097, doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const int day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1), month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    const int64_t year = yoe + era * 400 + (month <= 2), rest = seconds % 86400;
    const uint32_t out[] = {static_cast<uint32_t>(rest % 60), static_cast<uint32_t>(rest / 60 % 60), static_cast<uint32_t>(rest / 3600), static_cast<uint32_t>(day),
                            static_cast<uint32_t>(month - 1), static_cast<uint32_t>(year), static_cast<uint32_t>((days + 4) % 7),
                            static_cast<uint32_t>(days - days_from_civil(year, 1, 1)), static_cast<uint32_t>(micro / 1000), static_cast<uint32_t>(micro % 1000)};
    for (int i = 0; i < 10; ++i) s32(at + 4 * i, out[i]);
}
}  // namespace
WIIU_FUNCTION(OSTicksToCalendarTime) { write_calendar(c->r[5], pair(c, 3)); }
WIIU_FUNCTION(FSTimeToCalendarTime) { write_calendar(c->r[5], pair(c, 3) / 1000000 * kTicksPerSecond); }
WIIU_FUNCTION(OSCalendarTimeToTicks) {
    const uint32_t at = c->r[3];
    const int64_t days = days_from_civil(l32(at + 20), static_cast<int>(l32(at + 16)) + 1, static_cast<int>(l32(at + 12))) - 10957;
    const uint64_t micro = l32(at + 32) * 1000ull + l32(at + 36);
    set_pair(c, (days * 86400 + l32(at + 8) * 3600 + l32(at + 4) * 60 + l32(at)) * kTicksPerSecond + micro * kTicksPerSecond / 1000000);
}

// Threads ------------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(OSCreateThread) {
    Thread& t = create(c->r[7]);
    t.guest = c->r[3], t.entry = c->r[4], t.argument0 = c->r[5], t.argument1 = c->r[6];
    t.priority = static_cast<int>(c->r[9]);
    t.affinity = c->r[10] & 7 ? static_cast<int>(c->r[10] & 7) : current->affinity;
    t.detached = c->r[10] & 8;
    write_header(t);
    s32(t.guest + 0x390, c->r[7]), s32(t.guest + 0x394, c->r[7] - c->r[8]), s32(t.guest + 0x398, t.entry);
    if (options.trace) std::printf("thread %08x entry %08x priority %d cores %d\n", t.guest, t.entry, t.priority, t.affinity);
    c->r[3] = 1;
}
WIIU_FUNCTION(OSResumeThread) {
    Thread* t = by_guest(c->r[3]);
    c->r[3] = t ? static_cast<uint32_t>(t->suspended) : 0;
    if (t && t->suspended > 0) {
        s32(t->guest + 0x328, --t->suspended);
        if (!t->suspended && t->priority < current->priority) yield_turn();
    }
}
WIIU_FUNCTION(OSJoinThread) {
    Thread* t = by_guest(c->r[3]);
    const uint32_t out = c->r[4];
    if (!t) return void(c->r[3] = 0);
    while (t->state != State::Done) wait_on(t->guest + 0x368);
    if (out) s32(out, t->result);
    c->r[3] = 1;
}
WIIU_FUNCTION(OSExitThread) { finish(c->r[3]); }
WIIU_FUNCTION(OSCancelThread) {
    if (Thread* t = by_guest(c->r[3])) {
        if (t == current) finish(~0u);
        t->result = ~0u, set_state(*t, State::Done), wake(t->guest + 0x368);
    }
}
WIIU_FUNCTION(OSGetCurrentThread) { c->r[3] = current->guest; }
WIIU_FUNCTION(OSSetThreadPriority) {
    if (Thread* t = by_guest(c->r[3])) t->priority = static_cast<int>(c->r[4]), s32(t->guest + 0x32c, c->r[4]), s32(t->guest + 0x330, c->r[4]);
    c->r[3] = 1;
}
WIIU_FUNCTION(OSSetThreadAffinity) {
    if (Thread* t = by_guest(c->r[3])) t->affinity = c->r[4] & 7 ? static_cast<int>(c->r[4] & 7) : 7;
    c->r[3] = 1;
}
WIIU_FUNCTION(OSGetThreadAffinity) {
    const Thread* t = by_guest(c->r[3]);
    c->r[3] = t ? static_cast<uint32_t>(t->affinity) : 0;
}
WIIU_RETURNS(OSGetMainCoreId, 1)
WIIU_FUNCTION(OSDisableInterrupts) { c->r[3] = interrupts, interrupts = false; }
WIIU_FUNCTION(OSRestoreInterrupts) {
    const bool before = interrupts;
    interrupts = c->r[3] != 0, c->r[3] = before;
}

// Locks --------------------------------------------------------------------------------------------------------------
namespace {
bool try_lock(uint32_t m) {
    const uint32_t owner = l32(m + 0x1c);
    if (owner && owner != current->guest) return false;
    s32(m + 0x1c, current->guest), s32(m + 0x20, l32(m + 0x20) + 1);
    return true;
}
void lock(uint32_t m) {
    while (!try_lock(m)) wait_on(m);
}
void unlock(uint32_t m) {
    if (l32(m + 0x1c) != current->guest) return;
    const uint32_t count = l32(m + 0x20) - 1;
    s32(m + 0x20, count);
    if (!count) s32(m + 0x1c, 0), wake(m);
}
uint32_t library_lock() {
    static const uint32_t at = guest_allocate(0x2c);
    return at;
}
}  // namespace
WIIU_FUNCTION(OSInitMutex) { std::memset(P(c->r[3]), 0, 0x2c), s32(c->r[3], 0x6d557458); }
WIIU_FUNCTION(OSLockMutex) { lock(c->r[3]); }
WIIU_FUNCTION(OSTryLockMutex) { c->r[3] = try_lock(c->r[3]); }
WIIU_FUNCTION(OSUnlockMutex) { unlock(c->r[3]); }
WIIU_FUNCTION(__ghsLock) { lock(library_lock()); }
WIIU_FUNCTION(__ghsUnlock) { unlock(library_lock()); }

WIIU_FUNCTION(OSInitSemaphore) { std::memset(P(c->r[3]), 0, 0x20), s32(c->r[3], 0x73506852), s32(c->r[3] + 0xc, c->r[4]); }
WIIU_FUNCTION(OSWaitSemaphore) {
    const uint32_t s = c->r[3];
    while (static_cast<int32_t>(l32(s + 0xc)) <= 0) wait_on(s);
    const uint32_t before = l32(s + 0xc);
    s32(s + 0xc, before - 1), c->r[3] = before;
}
WIIU_FUNCTION(OSSignalSemaphore) {
    const uint32_t s = c->r[3], before = l32(s + 0xc);
    s32(s + 0xc, before + 1), wake(s), c->r[3] = before;
}

WIIU_FUNCTION(OSInitEvent) { std::memset(P(c->r[3]), 0, 0x24), s32(c->r[3], 0x65566e54), s32(c->r[3] + 0xc, c->r[4]), s32(c->r[3] + 0x20, c->r[5]); }
WIIU_FUNCTION(OSSignalEvent) { s32(c->r[3] + 0xc, 1), wake(c->r[3]); }
WIIU_FUNCTION(OSResetEvent) { s32(c->r[3] + 0xc, 0); }
namespace {
bool wait_event(uint32_t e, uint64_t deadline) {
    while (!l32(e + 0xc))
        if (!wait_on(e, deadline)) return false;
    if (l32(e + 0x20)) s32(e + 0xc, 0);
    return true;
}
}  // namespace
WIIU_FUNCTION(OSWaitEvent) { wait_event(c->r[3], 0); }
WIIU_FUNCTION(OSWaitEventWithTimeout) {  // nanoseconds
    const uint64_t ns = pair(c, 5);
    c->r[3] = wait_event(c->r[3], system_ticks() + ns / 1000000000 * kTicksPerSecond + ns % 1000000000 * kTicksPerSecond / 1000000000);
}

WIIU_FUNCTION(OSInitMessageQueue) {
    std::memset(P(c->r[3]), 0, 0x3c), s32(c->r[3], 0x6d536751), s32(c->r[3] + 0x2c, c->r[4]), s32(c->r[3] + 0x30, c->r[5]);
}
WIIU_FUNCTION(OSSendMessage) {
    const uint32_t q = c->r[3], message = c->r[4], flags = c->r[5], size = l32(q + 0x30);
    while (l32(q + 0x38) >= size) {
        if (!(flags & 1)) return void(c->r[3] = 0);
        wait_on(q + 0xc);
    }
    uint32_t first = l32(q + 0x34);
    const uint32_t used = l32(q + 0x38);
    if (flags & 2) first = (first + size - 1) % size, s32(q + 0x34, first);
    std::memcpy(P(l32(q + 0x2c) + 16 * (flags & 2 ? first : (first + used) % size)), P(message), 16);
    s32(q + 0x38, used + 1), wake(q + 0x1c), c->r[3] = 1;
}
WIIU_FUNCTION(OSReceiveMessage) {
    const uint32_t q = c->r[3], message = c->r[4], flags = c->r[5];
    while (!l32(q + 0x38)) {
        if (!(flags & 1)) return void(c->r[3] = 0);
        wait_on(q + 0x1c);
    }
    const uint32_t first = l32(q + 0x34);
    std::memcpy(P(message), P(l32(q + 0x2c) + 16 * first), 16);
    s32(q + 0x34, (first + 1) % l32(q + 0x30)), s32(q + 0x38, l32(q + 0x38) - 1), wake(q + 0xc), c->r[3] = 1;
}
}  // namespace mhf::wiiu
