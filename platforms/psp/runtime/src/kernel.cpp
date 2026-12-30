#include "kernel.hpp"
#include "hle.hpp"

#include "psprecomp/common.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>
#endif

#include <algorithm>
#include <chrono>
#include <exception>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#include <vector>

namespace mhf::psp {

namespace {

// Sleeps for `us` microseconds with sub-millisecond accuracy: it sleeps for most of the wait and yields for the rest.
// The scheduler sleeps whenever every guest thread waits, which is many times a frame (the sound threads wake every
// few milliseconds), so the yielding part is kept short: spent yielding, it is CPU the drawing thread could use, which
// slowed busy scenes down on machines with few cores. Plain sleeps on Windows round up to the 15.6 ms system tick:
// a high-resolution waitable timer (Windows 10 1803 and later) wakes within about half a millisecond; without one, the
// timer resolution is raised to 1 ms and the last 1.5 ms are yielded, as before.
void precise_sleep(std::uint64_t us) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
#if defined(_WIN32)
    static const bool raised = [] { return timeBeginPeriod(1) == 0; }();
    (void)raised;
    thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const std::uint64_t spin_us = timer != nullptr ? 300 : 1500;
    if (us > spin_us) {
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>((us - spin_us) * 10u); // relative, in 100 ns units
        if (timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
        } else {
            std::this_thread::sleep_for(std::chrono::microseconds(us - spin_us));
        }
    }
#else
#if defined(__ANDROID__)
    constexpr std::uint64_t spin_us = 0; // a phone's battery is worth more than the tens of microseconds it wakes late
#else
    constexpr std::uint64_t spin_us = 300; // nanosleep wakes within tens of microseconds
#endif
    if (us > spin_us) std::this_thread::sleep_for(std::chrono::microseconds(us - spin_us));
#endif
    while (std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
}

} // namespace


namespace {
constexpr std::uint32_t kThreadTopReserve = 0x100u; // per-thread area the kernel keeps at the top of each stack
constexpr std::uint32_t kAttrPriorityOrder = 0x100u;
constexpr std::uint64_t kMaxHostSleepUs = 20'000u;   // keep host_poll responsive while idle

std::uint32_t align16(std::uint32_t v) { return (v + 15u) & ~15u; }
} // namespace

Kernel::Kernel(Runtime &runtime)
    : runtime_(runtime), sysmem_(SysMem::kKernelPartitionStart + runtime.options().ram_size),
      boot_(std::chrono::steady_clock::now()) {
    sysmem_.set_next_uid(&next_uid_);
    // The 4 MB a game borrows with sceKernelVolatileMemLock: theirs from the start, so that nothing of ours
    // (Runtime::allocate_kernel_block) is ever there.
    (void)sysmem_.reserve(1, "volatile", kVolatileStart, kVolatileSize);
}

Kernel::~Kernel() = default;

std::uint64_t Kernel::host_us() const {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - boot_).count());
}

std::uint64_t Kernel::now_us() const {
    const std::uint64_t held_at = held_at_.load(std::memory_order_acquire);
    return held_at != kNotHeld ? held_at : host_us() - held_us_.load(std::memory_order_relaxed);
}

void Kernel::hold_time(bool hold) {
    const std::uint64_t held_at = held_at_.load(std::memory_order_relaxed);
    if (hold == (held_at != kNotHeld)) return;
    if (hold) {
        held_at_.store(now_us(), std::memory_order_release);
    } else {
        held_us_.store(host_us() - held_at, std::memory_order_relaxed);
        held_at_.store(kNotHeld, std::memory_order_release);
    }
}

Kernel::Thread *Kernel::thread(int uid) {
    if (uid == 0 && current_ != nullptr) {
        return current_;
    }
    const auto it = threads_.find(uid);
    return it != threads_.end() ? it->second.get() : nullptr;
}

std::int32_t Kernel::create_thread(const std::string &name, std::uint32_t entry, int priority,
                                   std::uint32_t stack_size, std::uint32_t attr) {
    if (priority < 0x08 || priority > 0x77) {
        return static_cast<std::int32_t>(error::kIllegalPriority);
    }
    if (stack_size < 0x200u) {
        return static_cast<std::int32_t>(error::kIllegalArgument);
    }
    const auto block = sysmem_.allocate(2, "stack:" + name, SysMem::Placement::High, stack_size);
    if (!block) {
        return static_cast<std::int32_t>(error::kNoMemory);
    }
    auto t = std::make_unique<Thread>();
    t->uid = next_uid();
    t->name = name;
    t->entry = entry;
    t->priority = t->initial_priority = priority;
    t->attr = attr;
    t->stack_base = block->address;
    t->stack_size = block->size;
    t->stack_block = block->uid;
    t->gp = module_gp_;
    t->state = ThreadState::Dormant;
    // The PSP fills new stacks with 0xFF.
    runtime_.memory().zero(t->stack_base, t->stack_size);
    if (auto *p = runtime_.memory().raw_pointer(t->stack_base, t->stack_size)) {
        std::fill(p, p + t->stack_size, std::uint8_t{0xFF});
    }
    const int uid = t->uid;
    threads_.emplace(uid, std::move(t));
    return uid;
}

std::int32_t Kernel::start_thread(int uid, std::uint32_t arg_size, std::uint32_t arg_pointer) {
    Thread *t = thread(uid);
    if (t == nullptr) {
        return static_cast<std::int32_t>(error::kUnknownThreadId);
    }
    if (t->state != ThreadState::Dormant) {
        return static_cast<std::int32_t>(error::kNotDormant);
    }
    t->ctx = Context{};
    std::uint32_t sp = t->stack_base + t->stack_size - kThreadTopReserve;
    if (arg_size != 0 && arg_pointer != 0) {
        sp -= align16(arg_size);
        std::vector<std::uint8_t> args(arg_size);
        runtime_.memory().copy_out(arg_pointer, args);
        runtime_.memory().copy_in(sp, args);
        t->ctx.gpr[5] = sp;
    }
    t->ctx.gpr[4] = arg_size;
    sp -= 64u;
    t->ctx.gpr[29] = sp;
    t->ctx.gpr[28] = t->gp;
    // $k0: the thread info area at the top of the stack, which the kernel clears when the thread starts. The C library
    // finds the thread's own data through it ($k0 + 4, zero for "use the shared one"), so stale bytes from a thread that
    // used this stack before became a pointer: the sound driver thread crashed printing a message in some quests.
    // The fields set below follow PPSSPP: the thread id, the initial stack, and two words of all ones.
    const std::uint32_t info = t->stack_base + t->stack_size - kThreadTopReserve;
    runtime_.memory().zero(info, kThreadTopReserve);
    runtime_.memory().store32(info + 0xC0u, static_cast<std::uint32_t>(t->uid));
    runtime_.memory().store32(info + 0xC8u, t->stack_base);
    runtime_.memory().store32(info + 0xF8u, 0xFFFFFFFFu);
    runtime_.memory().store32(info + 0xFCu, 0xFFFFFFFFu);
    t->ctx.gpr[26] = info;
    t->ctx.gpr[31] = 0u;
    t->ctx.fcr31 = 0x00000E00u;
    // VFPU control registers at reset: identity source prefixes, no destination prefix, condition bits set.
    // The PRNG/constant words (7..15) follow PPSSPP's reset values [VERIFY on hardware].
    static constexpr std::uint32_t kVfpuCtrlReset[16] = {0xE4u, 0xE4u, 0u, 0x3Fu, 0u, 0u, 0u, 0x7772CEABu,
                                                         0x3F800001u, 0x3F800002u, 0x3F800004u, 0x3F800008u,
                                                         0x3F800000u, 0x3F800000u, 0x3F800000u, 0x3F800000u};
    std::copy(std::begin(kVfpuCtrlReset), std::end(kVfpuCtrlReset), t->ctx.vfpu_ctrl.begin());
    t->priority = t->initial_priority;
    t->wakeup_count = 0;
    t->exit_status = error::kDormant;
    t->fiber = std::make_unique<Fiber>(runtime_.options().fiber_stack_size, &Kernel::thread_main, t);
    t->fiber_finished = false;
    t->state = ThreadState::Ready;
    t->ready_order = back_counter_++;
    if (current_ != nullptr) {
        preempt_if_needed();
    }
    return 0;
}

void Kernel::thread_main(void *argument) {
    auto *t = static_cast<Thread *>(argument);
    Runtime &rt = *Runtime::active();
    const char top{};
    t->native_stack_top = reinterpret_cast<std::uintptr_t>(&top);
    t->native_stack_logged = 0;
    std::string error;
    try {
        rt.call(t->ctx, t->entry);
    } catch (const std::exception &e) {
        // Typically a guest memory access outside RAM. $ra is the last call site, a hint of where it happened.
        error = std::string(e.what()) + " ($ra=" + psprecomp::hex32(t->ctx.gpr[31]) + ", $sp=" +
                psprecomp::hex32(t->ctx.gpr[29]) + ")";
    }
    if (!error.empty()) rt.fatal(error);
    rt.kernel().exit_current_thread(t->ctx.gpr[2], false);
}

void Kernel::exit_current_thread(std::uint32_t status, bool delete_after) {
    Thread *t = current_;
    t->exit_status = status;
    t->state = delete_after ? ThreadState::Dead : ThreadState::Dormant;
    t->fiber_finished = true;
    // Wake threads waiting for this one to end.
    for (auto &[uid, other] : threads_) {
        if (other->state == ThreadState::Waiting && other->wait_type == WaitType::ThreadEnd &&
            other->wait_object == t->uid) {
            wake(*other, 0);
        }
    }
    switch_to_scheduler();
    std::abort(); // a finished thread is never resumed
}

std::int32_t Kernel::terminate_thread(int uid) {
    Thread *t = thread(uid);
    if (t == nullptr) {
        return static_cast<std::int32_t>(error::kUnknownThreadId);
    }
    if (t == current_) {
        return static_cast<std::int32_t>(error::kIllegalThreadId);
    }
    if (t->state == ThreadState::Dormant || t->state == ThreadState::Dead) {
        return static_cast<std::int32_t>(error::kDormant);
    }
    remove_from_wait_queue(*t);
    t->state = ThreadState::Dormant;
    t->exit_status = 0x800201ACu; // SCE_KERNEL_ERROR_THREAD_TERMINATED
    t->fiber.reset();              // not running: safe to drop its stack
    for (auto &[other_uid, other] : threads_) {
        if (other->state == ThreadState::Waiting && other->wait_type == WaitType::ThreadEnd &&
            other->wait_object == uid) {
            wake(*other, 0);
        }
    }
    return 0;
}

std::int32_t Kernel::delete_thread(int uid) {
    Thread *t = thread(uid);
    if (t == nullptr) {
        return static_cast<std::int32_t>(error::kUnknownThreadId);
    }
    if (t->state != ThreadState::Dormant && t->state != ThreadState::Dead) {
        return static_cast<std::int32_t>(error::kNotDormant);
    }
    if (t == current_) {
        return static_cast<std::int32_t>(error::kIllegalThreadId);
    }
    sysmem_.free(t->stack_block);
    threads_.erase(uid);
    return 0;
}

std::uint64_t Kernel::deadline_from_timeout(std::uint32_t timeout_address) const {
    if (timeout_address == 0) {
        return kNoDeadline;
    }
    return now_us() + runtime_.memory().load32(timeout_address);
}

std::uint32_t Kernel::wait(WaitType type, int object, std::uint64_t deadline, std::uint32_t timeout_address) {
    Thread *t = current_;
    if (t == nullptr) {
        return 0x80020064u; // SCE_KERNEL_ERROR_ILLEGAL_CONTEXT: no waiting in interrupt handlers
    }
    t->state = ThreadState::Waiting;
    t->wait_type = type;
    t->wait_object = object;
    t->wait_deadline = deadline;
    t->wait_timeout_address = timeout_address;
    t->wait_result = 0;
    switch_to_scheduler();
    // Resumed: report the remaining time when the guest gave a timeout.
    if (timeout_address != 0 && deadline != kNoDeadline) {
        const std::uint64_t now = now_us();
        runtime_.memory().store32(timeout_address,
                                  now >= deadline ? 0u : static_cast<std::uint32_t>(deadline - now));
    }
    return t->wait_result;
}

void Kernel::wake(Thread &t, std::uint32_t result) {
    if (t.state != ThreadState::Waiting) {
        return;
    }
    t.wait_result = result;
    t.wait_type = WaitType::None;
    t.wait_deadline = kNoDeadline;
    t.state = ThreadState::Ready;
    t.ready_order = back_counter_++;
}

void Kernel::dump_threads(std::FILE *out) const {
    static const char *const states[] = {"ready", "running", "waiting", "suspended", "dormant", "dead"};
    static const char *const waits[] = {"-", "delay", "sleep", "sema", "eventflag", "lwmutex", "threadend", "vblank",
                                        "generic"};
    for (const auto &[uid, t] : threads_) {
        std::fprintf(out, "[threads] %5d %-24s prio %3d %-9s wait %-9s obj %6d ra %08X sp %08X entry %08X\n", uid,
                     t->name.c_str(), t->priority, states[static_cast<int>(t->state)],
                     waits[static_cast<int>(t->wait_type)], t->wait_object, t->ctx.gpr[31], t->ctx.gpr[29],
                     t->entry);
    }
}

void Kernel::notify_callback(Callback &callback, std::uint32_t argument) {
    ++callback.notify_count;
    callback.notify_arg = argument;
    Thread *t = thread(callback.thread);
    if (t != nullptr && t->state == ThreadState::Waiting && t->callback_wait) {
        remove_from_wait_queue(*t);
        wake(*t, kCallbackInterrupt);
    }
}

void Kernel::preempt_if_needed() {
    Thread *t = current_;
    if (t == nullptr) {
        return;
    }
    for (const auto &[uid, other] : threads_) {
        if (other->state == ThreadState::Ready && other->priority < t->priority) {
            t->state = ThreadState::Ready;
            t->ready_order = --front_counter_; // a preempted thread resumes first among its priority
            switch_to_scheduler();
            return;
        }
    }
}

void Kernel::yield() {
    Thread *t = current_;
    if (t == nullptr) {
        return;
    }
    t->state = ThreadState::Ready;
    t->ready_order = back_counter_++;
    switch_to_scheduler();
}

// A PSP thread's native stack stays small: it only follows the game's own calls. One that keeps growing is a loop that the
// recompiled code turned into calls that never return (a switch it did not recognise), and the game stops when it is used
// up, minutes or hours later. The log names the thread long before that.
void Kernel::watch_native_stack(Thread &t) {
    static const std::size_t step = [] {
        const char *kb = std::getenv("MHF_STACK_LOG");
        const long value = kb != nullptr ? std::strtol(kb, nullptr, 10) : 0;
        return value > 0 ? static_cast<std::size_t>(value) * 1024u : std::size_t{1024u * 1024u};
    }();
    const char here{};
    const auto at = reinterpret_cast<std::uintptr_t>(&here);
    const std::size_t used = t.native_stack_top > at ? t.native_stack_top - at : 0;
    if (used < t.native_stack_logged + step) return;
    t.native_stack_logged = used;
    std::fprintf(stderr, "[kernel] thread '%s' uses %zu KB of native stack ($ra=%s, $sp=%s)\n", t.name.c_str(), used / 1024u,
                 psprecomp::hex32(t.ctx.gpr[31]).c_str(), psprecomp::hex32(t.ctx.gpr[29]).c_str());
}

void Kernel::switch_to_scheduler() {
    Thread *t = current_;
    watch_native_stack(*t);
    Fiber::switch_to(*t->fiber, *scheduler_fiber_);
}

void Kernel::remove_from_wait_queue(Thread &t) {
    auto erase = [&](std::deque<int> &q) { q.erase(std::remove(q.begin(), q.end(), t.uid), q.end()); };
    switch (t.wait_type) {
    case WaitType::Semaphore:
        if (auto it = semaphores.find(t.wait_object); it != semaphores.end()) erase(it->second.waiters);
        break;
    case WaitType::EventFlag:
        if (auto it = event_flags.find(t.wait_object); it != event_flags.end()) erase(it->second.waiters);
        break;
    case WaitType::Mutex:
        if (auto it = mutexes.find(t.wait_object); it != mutexes.end()) erase(it->second.waiters);
        break;
    case WaitType::LwMutex:
        if (auto it = lw_mutexes.find(t.wait_object); it != lw_mutexes.end()) erase(it->second.waiters);
        break;
    default:
        break;
    }
}

namespace {
// Orders a wait queue by priority when the object asks for it (attr 0x100); FIFO otherwise.
template <typename Lookup>
std::vector<int> wake_order(const std::deque<int> &waiters, std::uint32_t attr, Lookup &&lookup) {
    std::vector<int> order(waiters.begin(), waiters.end());
    if ((attr & kAttrPriorityOrder) != 0) {
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return lookup(a)->priority < lookup(b)->priority;
        });
    }
    return order;
}
} // namespace

void Kernel::signal_semaphore_waiters(Semaphore &sema) {
    for (const int uid : wake_order(sema.waiters, sema.attr, [&](int u) { return thread(u); })) {
        Thread *t = thread(uid);
        if (t == nullptr) {
            continue;
        }
        const int need = static_cast<int>(t->wait_value[0]);
        if (need <= sema.count) {
            sema.count -= need;
            sema.waiters.erase(std::find(sema.waiters.begin(), sema.waiters.end(), uid));
            wake(*t, 0);
        }
    }
}

namespace {
bool event_matches(std::uint32_t bits, std::uint32_t pattern, std::uint32_t mode) {
    return (mode & 1u) != 0 ? (bits & pattern) != 0 : (bits & pattern) == pattern; // 1 = OR, 0 = AND
}
} // namespace

void Kernel::signal_event_flag_waiters(EventFlag &flag) {
    for (const int uid : wake_order(flag.waiters, flag.attr, [&](int u) { return thread(u); })) {
        Thread *t = thread(uid);
        if (t == nullptr) {
            continue;
        }
        const std::uint32_t pattern = t->wait_value[0];
        const std::uint32_t mode = t->wait_value[1];
        if (event_matches(flag.bits, pattern, mode)) {
            if (t->wait_value[2] != 0) {
                runtime_.memory().store32(t->wait_value[2], flag.bits);
            }
            if ((mode & 0x20u) != 0) flag.bits = 0;          // CLEARALL
            else if ((mode & 0x10u) != 0) flag.bits &= ~pattern; // CLEAR
            flag.waiters.erase(std::find(flag.waiters.begin(), flag.waiters.end(), uid));
            wake(*t, 0);
        }
    }
}

void Kernel::signal_mutex_waiters(Mutex &mutex) {
    if (mutex.count != 0) return;
    for (const int uid : wake_order(mutex.waiters, mutex.attr, [&](int u) { return thread(u); })) {
        mutex.waiters.erase(std::find(mutex.waiters.begin(), mutex.waiters.end(), uid));
        Thread *t = thread(uid);
        if (t == nullptr) continue;
        mutex.count = static_cast<int>(t->wait_value[0]); // the free mutex goes to the first one waiting
        mutex.owner = uid;
        wake(*t, 0);
        return;
    }
}

void Kernel::signal_lw_mutex_waiters(LwMutex &mutex) {
    auto &mem = runtime_.memory();
    if (mutex.waiters.empty() || mem.load32(mutex.workarea) != 0) {
        return;
    }
    const int uid = mutex.waiters.front();
    mutex.waiters.pop_front();
    Thread *t = thread(uid);
    if (t == nullptr) {
        return;
    }
    mem.store32(mutex.workarea + 0, t->wait_value[0]);
    mem.store32(mutex.workarea + 4, static_cast<std::uint32_t>(uid));
    mem.store32(mutex.workarea + 12, static_cast<std::uint32_t>(mutex.waiters.size()));
    wake(*t, 0);
}

void Kernel::cancel_waiters(std::deque<int> &waiters, std::uint32_t result) {
    for (const int uid : waiters) {
        if (Thread *t = thread(uid)) {
            wake(*t, result);
        }
    }
    waiters.clear();
}

Kernel::Thread *Kernel::pick_ready() {
    Thread *best = nullptr;
    for (const auto &[uid, t] : threads_) {
        if (t->state != ThreadState::Ready) {
            continue;
        }
        if (best == nullptr || t->priority < best->priority ||
            (t->priority == best->priority && t->ready_order < best->ready_order)) {
            best = t.get();
        }
    }
    return best;
}

void Kernel::wake_timeouts() {
    // Wake expired waits in deadline order, so that threads whose timers fired earlier run earlier even when the
    // host overslept past several deadlines.
    const std::uint64_t now = now_us();
    std::vector<Thread *> expired;
    for (auto &[uid, t] : threads_) {
        if (t->state == ThreadState::Waiting && t->wait_deadline != kNoDeadline && t->wait_deadline <= now) {
            expired.push_back(t.get());
        }
    }
    std::stable_sort(expired.begin(), expired.end(),
                     [](const Thread *a, const Thread *b) { return a->wait_deadline < b->wait_deadline; });
    for (Thread *t : expired) {
        const bool timed_wait = t->wait_type != WaitType::Delay && t->wait_type != WaitType::Vblank;
        remove_from_wait_queue(*t);
        wake(*t, timed_wait ? error::kWaitTimeout : 0u);
    }
}

void Kernel::destroy_finished_fibers() {
    for (auto it = threads_.begin(); it != threads_.end();) {
        Thread &t = *it->second;
        if (t.fiber_finished && t.fiber) {
            t.fiber.reset();
        }
        if (t.state == ThreadState::Dead && !t.fiber) {
            sysmem_.free(t.stack_block);
            it = threads_.erase(it);
        } else {
            ++it;
        }
    }
}

std::uint64_t Kernel::vtimer_time(const VTimer &timer) const {
    return timer.accumulated + (timer.running ? now_us() - timer.started_at : 0u);
}

void Kernel::ensure_interrupt_context() {
    if (interrupt_stack_top_ != 0) {
        return;
    }
    const auto block = sysmem_.allocate(1, "interrupt stack", SysMem::Placement::High, 0x10000u);
    if (!block) {
        throw std::runtime_error("cannot allocate the interrupt stack");
    }
    interrupt_stack_top_ = block->address + block->size;
}

std::uint32_t Kernel::interrupt_scratch() {
    ensure_interrupt_context();
    return interrupt_stack_top_ - 0x100u; // 256 bytes above the handler stack
}

std::uint32_t Kernel::call_from_interrupt(std::uint32_t function, std::initializer_list<std::uint32_t> args) {
    ensure_interrupt_context();
    Context &ctx = interrupt_ctx_;
    ctx = Context{};
    unsigned i = 0;
    for (const auto a : args) {
        ctx.gpr[4u + i++] = a;
    }
    ctx.gpr[28] = module_gp_;
    ctx.gpr[29] = interrupt_stack_top_ - 0x200u;
    ctx.gpr[31] = 0u;
    ctx.fcr31 = 0x00000E00u;
    ctx.vfpu_ctrl[0] = ctx.vfpu_ctrl[1] = 0xE4u;
    Thread *interrupted = current_;
    current_ = nullptr;
    in_interrupt_ = true;
    runtime_.call(ctx, function);
    in_interrupt_ = false;
    current_ = interrupted;
    return ctx.gpr[2];
}

void Kernel::service_from_thread() {
    if (in_interrupt_ || current_ == nullptr) return;
    if (host_poll) {
        host_poll_wanted_ = true; // run_scheduler runs it and comes straight back
        switch_to_scheduler();
    }
    for (auto &poll : pollers) poll();
    service_interrupts();
    preempt_if_needed();
}

void Kernel::run_vblank_handlers() {
    for (const auto &[sub, h] : vblank_handlers) {
        if (h.enabled && h.handler != 0) {
            call_from_interrupt(h.handler, {static_cast<std::uint32_t>(sub), h.argument});
        }
    }
}

bool Kernel::wake_vblank_waiters() {
    bool any = false;
    for (auto &[uid, t] : threads_) {
        if (t->state == ThreadState::Waiting && t->wait_type == WaitType::Vblank) {
            wake(*t, 0);
            any = true;
        }
    }
    return any;
}

void Kernel::service_interrupts() {
    const std::uint64_t now = now_us();
    // Vblank: once per 59.94 Hz frame.
    const std::uint64_t vblank = now / 16683u;
    if (vblank != last_vblank_) {
        last_vblank_ = vblank;
        run_vblank_handlers();
    }
    // Virtual timers.
    for (auto &[uid, t] : vtimers) {
        if (!t.running || t.handler == 0) {
            continue;
        }
        const std::uint64_t time = vtimer_time(t);
        if (time < t.schedule) {
            continue;
        }
        auto &mem = runtime_.memory();
        const std::uint32_t schedule_ptr = interrupt_scratch();
        const std::uint32_t current_ptr = schedule_ptr + 8u;
        mem.store32(schedule_ptr, static_cast<std::uint32_t>(t.schedule));
        mem.store32(schedule_ptr + 4, static_cast<std::uint32_t>(t.schedule >> 32u));
        mem.store32(current_ptr, static_cast<std::uint32_t>(time));
        mem.store32(current_ptr + 4, static_cast<std::uint32_t>(time >> 32u));
        const std::uint32_t handler = t.handler;
        const std::uint32_t next = call_from_interrupt(handler, {static_cast<std::uint32_t>(uid), schedule_ptr,
                                                                 current_ptr, t.common});
        const auto it = vtimers.find(uid);
        if (it == vtimers.end()) {
            break; // deleted by its own handler
        }
        if (next == 0) {
            it->second.handler = 0;
        } else {
            it->second.schedule += next;
        }
    }
}

std::uint64_t Kernel::next_interrupt_time() const {
    std::uint64_t next = kNoDeadline;
    for (const auto &[sub, h] : vblank_handlers) {
        if (h.enabled) {
            next = (last_vblank_ + 1) * 16683u;
            break;
        }
    }
    for (const auto &[uid, t] : vtimers) {
        if (t.running && t.handler != 0) {
            const std::uint64_t remaining = t.schedule > vtimer_time(t) ? t.schedule - vtimer_time(t) : 0u;
            next = std::min(next, now_us() + remaining);
        }
    }
    return next;
}

int Kernel::run_scheduler() {
    hle::profiler_register_thread("game");
    use_cores(Cores::Fast);
    scheduler_fiber_ = Fiber::from_current_thread();
    while (!exit_code_) {
        if (host_poll) {
            host_poll();
        }
        for (auto &poll : pollers) poll();
        service_interrupts();
        if (exit_code_) {
            break;
        }
        wake_timeouts();
        Thread *next = pick_ready();
        if (next == nullptr) {
            if (idle_poll && idle_poll()) continue;
            std::uint64_t earliest = next_interrupt_time();
            bool any_alive = false;
            for (const auto &[uid, t] : threads_) {
                if (t->state == ThreadState::Waiting) {
                    any_alive = true;
                    earliest = std::min(earliest, t->wait_deadline);
                }
            }
            if (!any_alive) {
                std::fprintf(stderr, "[kernel] no threads left to run; stopping\n");
                return 0;
            }
            if (earliest == kNoDeadline && !host_poll) {
                std::fprintf(stderr, "[kernel] deadlock: every thread waits forever\n");
                for (const auto &[uid, t] : threads_) {
                    if (t->state == ThreadState::Waiting) {
                        std::fprintf(stderr, "[kernel]   thread %d '%s' wait type %d object %d\n", uid,
                                     t->name.c_str(), static_cast<int>(t->wait_type), t->wait_object);
                    }
                }
                return 1;
            }
            const std::uint64_t now = now_us();
            const std::uint64_t sleep = earliest == kNoDeadline ? kMaxHostSleepUs
                                                                : std::min(earliest > now ? earliest - now : 0,
                                                                           kMaxHostSleepUs);
            if (sleep > 0) precise_sleep(sleep);
            continue;
        }
        current_ = next;
        next->state = ThreadState::Running;
        Fiber::switch_to(*scheduler_fiber_, *next->fiber);
        while (host_poll_wanted_) { // service_from_thread
            host_poll_wanted_ = false;
            host_poll();
            Fiber::switch_to(*scheduler_fiber_, *next->fiber);
        }
        current_ = nullptr;
        destroy_finished_fibers();
    }
    return *exit_code_;
}

void Kernel::exit_program(int code) {
    exit_code_ = code;
    if (current_ != nullptr) {
        current_->fiber_finished = true;
        Fiber::switch_to(*current_->fiber, *scheduler_fiber_);
        std::abort(); // never resumed
    }
    // Outside any PSP thread (interrupt handler running on the scheduler's own stack): stop the process.
    std::fflush(stdout);
    std::fflush(stderr);
    std::exit(code);
}

} // namespace mhf::psp
