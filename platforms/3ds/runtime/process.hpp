#pragma once

#include "code_library.hpp"
#include "guest_memory.hpp"
#include "recomp_abi.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mhf::ctr {

class CtrImage;

// The guest's memory map on an original 3DS (docs/15-mh4u-plan.md, M1).
namespace layout {
inline constexpr std::uint32_t kHeap = 0x08000000;         // ControlMemory's ordinary heap
inline constexpr std::uint32_t kHeapEnd = 0x10000000;
inline constexpr std::uint32_t kStackTop = 0x10000000;     // the main thread's stack ends where shared memory starts
inline constexpr std::uint32_t kLinearHeapOld = 0x14000000; // kernels before 2.44 (firmware 8.0)
inline constexpr std::uint32_t kLinearHeapNew = 0x30000000;
inline constexpr std::uint32_t kConfigMemory = 0x1FF80000; // read-only to the guest
inline constexpr std::uint32_t kSharedPage = 0x1FF81000;   // read-only to the guest
inline constexpr std::uint32_t kTlsArea = 0x1FF82000;      // 0x200 bytes per thread
inline constexpr std::uint32_t kTlsSize = 0x200;
inline constexpr std::uint32_t kTlsPages = 4;
inline constexpr std::uint32_t kIpcBuffer = 0x80;           // the IPC command buffer, in a thread's TLS
} // namespace layout

// Why Process::run gave control back.
struct Stop {
    enum class Kind { Budget, ServiceCall, NotImplemented, NoCode, Fault, Exit };
    Kind kind{Kind::Budget};
    std::string message;
};

// A title's process: its memory, the kernel's objects, the main thread and the loop that runs the recompiled code.
// M1 covers boot up to the first request to a system service: there is one thread and no service yet.
class Process {
public:
    struct Counters {
        std::uint64_t instructions{}; // as the code's budget counts them
        std::uint64_t interpreted{};  // instructions the code handed to the host one at a time
        std::uint64_t svcs{};
    };

    // Lays out the title's executable, stack, configuration pages and TLS. `code` must outlive the process.
    Process(CtrImage& image, CodeLibrary& code);
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // Runs until the guest needs something M1 does not do, or `max_instructions` have run.
    Stop run(std::uint64_t max_instructions);

    [[nodiscard]] GuestMemory& memory() noexcept { return memory_; }
    [[nodiscard]] recomp::Context& context() noexcept { return ctx_; }
    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }
    [[nodiscard]] std::uint32_t app_memory() const noexcept { return app_memory_; }
    [[nodiscard]] std::uint32_t linear_heap() const noexcept { return linear_base_; }

    // Each svc the guest makes, with its arguments and results, for traces.
    std::function<void(const std::string&)> on_trace;

private:
    struct Object {
        enum class Type { Port, Session, Thread, Process, Mutex, Semaphore, Event, Timer, AddressArbiter, MemoryBlock,
                          ResourceLimit };
        Type type{};
        std::string name;
        std::uint32_t value{}; // a semaphore's count, an event's state, a mutex's lock...
    };

    void handle_svc(std::uint32_t number);
    std::uint32_t new_handle(Object::Type type, std::string name, std::uint32_t value = 0);
    [[nodiscard]] const Object* object(std::uint32_t handle) const;
    void trace(const std::string& line);
    void stop(Stop::Kind kind, std::string message);

    // The host's side of recomp_abi.hpp: static thunks that reach the process through Context::user.
    static Process& of(recomp::Context* ctx);
    static std::uint8_t host_read8(recomp::Context*, std::uint32_t);
    static std::uint16_t host_read16(recomp::Context*, std::uint32_t);
    static std::uint32_t host_read32(recomp::Context*, std::uint32_t);
    static void host_write8(recomp::Context*, std::uint32_t, std::uint8_t);
    static void host_write16(recomp::Context*, std::uint32_t, std::uint16_t);
    static void host_write32(recomp::Context*, std::uint32_t, std::uint32_t);
    static void host_interpret(recomp::Context*, std::uint32_t address, std::uint32_t opcode);
    static recomp::Code host_lookup(recomp::Context*, std::uint32_t address);
    static void host_svc(recomp::Context*, std::uint32_t number);

    CodeLibrary& code_;
    GuestMemory memory_;
    recomp::Host host_{};
    recomp::Context ctx_{};
    std::array<std::uint32_t, 32> vfp_{};
    std::uint32_t fpscr_{};
    Counters counters_;
    std::optional<Stop> stop_;

    std::uint32_t app_memory_{};
    std::uint32_t linear_base_{};
    std::uint32_t linear_used_{};
    std::uint32_t heap_used_{};
    std::uint32_t main_thread_{};
    std::map<std::uint32_t, Object> handles_;
    std::uint32_t next_handle_{0x10};
};

} // namespace mhf::ctr
