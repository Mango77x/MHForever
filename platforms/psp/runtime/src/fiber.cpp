#if defined(__APPLE__) && !defined(_XOPEN_SOURCE)
// Darwin's SDK exposes the POSIX context APIs only with X/Open declarations enabled.
#define _XOPEN_SOURCE 700
// X/Open alone hides Darwin's own extensions, MAP_ANONYMOUS among them (the fibers' stacks).
#define _DARWIN_C_SOURCE
#endif

#include "fiber.hpp"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#if !defined(__ANDROID__) && !defined(MHF_FIBER_ASM)
#include <ucontext.h>
#endif
#endif

namespace mhf::psp {

#if !defined(_WIN32)
namespace {
// A stack of its own mapping, with a page below it that nothing may touch: an overflow stops the program there instead of
// writing over other memory. The system gives it memory as it grows.
class Stack {
public:
    Stack() = default;
    explicit Stack(std::size_t size) {
        const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        const std::size_t total = (size + page - 1u) / page * page + page;
        void *memory = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory == MAP_FAILED) throw std::runtime_error("no memory for a fiber's stack");
        base_ = static_cast<unsigned char *>(memory);
        total_ = total;
        guard_ = page;
        if (mprotect(base_, page, PROT_NONE) != 0) throw std::runtime_error("cannot protect a fiber's stack");
    }
    ~Stack() {
        if (base_ != nullptr) munmap(base_, total_);
    }
    Stack(const Stack &) = delete;
    Stack &operator=(const Stack &) = delete;
    Stack &operator=(Stack &&other) noexcept {
        std::swap(base_, other.base_);
        std::swap(total_, other.total_);
        std::swap(guard_, other.guard_);
        return *this;
    }
    [[nodiscard]] unsigned char *data() const { return base_ + guard_; }
    [[nodiscard]] std::size_t size() const { return total_ - guard_; }

private:
    unsigned char *base_ = nullptr;
    std::size_t total_ = 0, guard_ = 0;
};
} // namespace
#endif

#if defined(_WIN32)

struct Fiber::Impl {
    LPVOID handle{};
    bool owns{};
    Entry entry{};
    void *argument{};
};

namespace {
void WINAPI fiber_start(LPVOID parameter) {
    auto *impl = static_cast<Fiber::Impl *>(parameter);
    impl->entry(impl->argument);
    std::abort(); // a fiber entry must never return
}
} // namespace

std::unique_ptr<Fiber> Fiber::from_current_thread() {
    std::unique_ptr<Fiber> fiber{new Fiber()};
    fiber->impl_ = std::make_unique<Impl>();
    fiber->impl_->handle = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);
    if (fiber->impl_->handle == nullptr) {
        throw std::runtime_error("ConvertThreadToFiber failed");
    }
    return fiber;
}

Fiber::Fiber(std::size_t stack_size, Entry entry, void *argument) : impl_(std::make_unique<Impl>()) {
    impl_->entry = entry;
    impl_->argument = argument;
    impl_->owns = true;
    // CreateFiber commits stack_size, and a stack committed whole has no guard page: a thread that overflowed it wrote
    // over whatever lay below, another thread's stack for one, and that one crashed instead. Reserved and committed as it
    // grows, the stack keeps its guard page.
    impl_->handle = CreateFiberEx(64u * 1024u, stack_size, 0, &fiber_start, impl_.get());
    if (impl_->handle == nullptr) {
        throw std::runtime_error("CreateFiberEx failed");
    }
}

Fiber::~Fiber() {
    if (impl_ && impl_->owns && impl_->handle != nullptr) {
        DeleteFiber(impl_->handle);
    }
}

void Fiber::switch_to(Fiber & /*from*/, Fiber &to) { SwitchToFiber(to.impl_->handle); }

#elif defined(__ANDROID__) || defined(MHF_FIBER_ASM)

// Android's libc has no getcontext/makecontext/swapcontext, so stacks are switched by hand. A switch saves the
// callee-saved registers on the current stack, stores the stack pointer in `from` and resumes `to` from its own.
// A new fiber's stack starts with a frame that "returns" into mhf_fiber_trampoline, with the fiber's Impl in a
// callee-saved register; the trampoline passes it to mhf_fiber_start. arm64-v8a is what phones run; x86_64 is for the
// Android emulator on a PC. Linux builds can use them too (MHF_FIBER_ASM), so that CI tests them.
extern "C" void mhf_fiber_swap(void **from_sp, void *to_sp);
extern "C" void mhf_fiber_trampoline();

#if defined(__aarch64__)
// x19-x30 and d8-d15 (AAPCS64), 176 bytes. The frame's x19 holds the Impl and its x30 the trampoline.
constexpr std::size_t kFrameWords = 22;
constexpr std::size_t kImplSlot = 0;
constexpr std::size_t kReturnSlot = 11;
asm(R"(
    .text
    .global mhf_fiber_swap
    .type mhf_fiber_swap, %function
    .p2align 2
mhf_fiber_swap:
    sub sp, sp, #176
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mov x2, sp
    str x2, [x0]
    mov sp, x1
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    add sp, sp, #176
    ret
    .size mhf_fiber_swap, .-mhf_fiber_swap

    .global mhf_fiber_trampoline
    .type mhf_fiber_trampoline, %function
    .p2align 2
mhf_fiber_trampoline:
    mov x0, x19
    mov x29, #0
    bl mhf_fiber_start
    brk #0
    .size mhf_fiber_trampoline, .-mhf_fiber_trampoline
)");
#elif defined(__x86_64__)
// System V: the SSE and x87 control words (one word), r15, r14, r13, r12, rbx, rbp and the return address, 64 bytes.
// The frame's rbx holds the Impl and its return address is the trampoline, entered with the stack 16-byte aligned.
constexpr std::size_t kFrameWords = 8;
constexpr std::size_t kImplSlot = 5;
constexpr std::size_t kReturnSlot = 7;
asm(R"(
    .intel_syntax noprefix
    .text
    .global mhf_fiber_swap
    .type mhf_fiber_swap, @function
    .p2align 4
mhf_fiber_swap:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    stmxcsr [rsp]
    fnstcw [rsp + 4]
    mov [rdi], rsp
    mov rsp, rsi
    ldmxcsr [rsp]
    fldcw [rsp + 4]
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
    .size mhf_fiber_swap, .-mhf_fiber_swap

    .global mhf_fiber_trampoline
    .type mhf_fiber_trampoline, @function
    .p2align 4
mhf_fiber_trampoline:
    mov rdi, rbx
    xor ebp, ebp
    call mhf_fiber_start
    ud2
    .size mhf_fiber_trampoline, .-mhf_fiber_trampoline
    .att_syntax prefix
)");
#else
#error "Android fibers are written for arm64-v8a and x86_64 only"
#endif

struct Fiber::Impl {
    void *sp{};
    Stack stack;
    Entry entry{};
    void *argument{};
};

extern "C" [[noreturn]] void mhf_fiber_start(Fiber::Impl *impl) {
    impl->entry(impl->argument);
    std::abort(); // a fiber entry must never return
}

std::unique_ptr<Fiber> Fiber::from_current_thread() {
    std::unique_ptr<Fiber> fiber{new Fiber()};
    fiber->impl_ = std::make_unique<Impl>();
    return fiber; // its stack pointer is stored by the first switch away from it
}

Fiber::Fiber(std::size_t stack_size, Entry entry, void *argument) : impl_(std::make_unique<Impl>()) {
    impl_->entry = entry;
    impl_->argument = argument;
    impl_->stack = Stack(stack_size);
    const auto top = reinterpret_cast<std::uintptr_t>(impl_->stack.data() + impl_->stack.size()) & ~std::uintptr_t{15};
    auto *frame = reinterpret_cast<std::uint64_t *>(top - kFrameWords * 8);
    for (std::size_t i = 0; i < kFrameWords; ++i) frame[i] = 0;
#if defined(__x86_64__)
    frame[0] = 0x1F80u | (std::uint64_t{0x037F} << 32u); // MXCSR and the x87 control word at their defaults
#endif
    frame[kImplSlot] = reinterpret_cast<std::uint64_t>(impl_.get());
    frame[kReturnSlot] = reinterpret_cast<std::uint64_t>(&mhf_fiber_trampoline);
    impl_->sp = frame;
}

Fiber::~Fiber() = default;

void Fiber::switch_to(Fiber &from, Fiber &to) { mhf_fiber_swap(&from.impl_->sp, to.impl_->sp); }

#else

struct Fiber::Impl {
    ucontext_t context{};
    Stack stack;
    Entry entry{};
    void *argument{};
};

namespace {
// makecontext only passes int arguments; split the pointer in two halves.
void fiber_start(unsigned int high, unsigned int low) {
    const auto bits = (static_cast<std::uintptr_t>(high) << 32u) | static_cast<std::uintptr_t>(low);
    auto *impl = reinterpret_cast<Fiber::Impl *>(bits);
    impl->entry(impl->argument);
    std::abort(); // a fiber entry must never return
}
} // namespace

std::unique_ptr<Fiber> Fiber::from_current_thread() {
    std::unique_ptr<Fiber> fiber{new Fiber()};
    fiber->impl_ = std::make_unique<Impl>();
    return fiber; // its context is filled by the first switch away from it
}

Fiber::Fiber(std::size_t stack_size, Entry entry, void *argument) : impl_(std::make_unique<Impl>()) {
    impl_->entry = entry;
    impl_->argument = argument;
    impl_->stack = Stack(stack_size);
    if (getcontext(&impl_->context) != 0) {
        throw std::runtime_error("getcontext failed");
    }
    impl_->context.uc_stack.ss_sp = impl_->stack.data();
    impl_->context.uc_stack.ss_size = impl_->stack.size();
    impl_->context.uc_link = nullptr;
    const auto bits = reinterpret_cast<std::uintptr_t>(impl_.get());
    makecontext(&impl_->context, reinterpret_cast<void (*)()>(&fiber_start), 2,
                static_cast<unsigned int>(bits >> 32u), static_cast<unsigned int>(bits & 0xFFFFFFFFu));
}

Fiber::~Fiber() = default;

void Fiber::switch_to(Fiber &from, Fiber &to) {
    if (swapcontext(&from.impl_->context, &to.impl_->context) != 0) {
        std::abort();
    }
}

#endif

} // namespace mhf::psp
