#pragma once

#include "code_library.hpp"
#include "guest_memory.hpp"
#include "recomp_abi.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mhf::ctr {

class CtrImage;

// The guest's memory map on an original 3DS (docs/15-mh4u-plan.md, M1).
namespace layout {
inline constexpr std::uint32_t kHeap = 0x08000000;          // ControlMemory's ordinary heap
inline constexpr std::uint32_t kHeapEnd = 0x10000000;
inline constexpr std::uint32_t kStackTop = 0x10000000;      // the main thread's stack ends where shared memory starts
inline constexpr std::uint32_t kSharedMemory = 0x10000000;  // where the kernel maps memory blocks it places itself
inline constexpr std::uint32_t kLinearHeapOld = 0x14000000; // kernels before 2.44 (firmware 8.0)
inline constexpr std::uint32_t kLinearHeapNew = 0x30000000;
inline constexpr std::uint32_t kConfigMemory = 0x1FF80000; // read-only to the guest
inline constexpr std::uint32_t kSharedPage = 0x1FF81000;   // read-only to the guest
inline constexpr std::uint32_t kTlsArea = 0x1FF82000;      // 0x200 bytes per thread
inline constexpr std::uint32_t kTlsSize = 0x200;
inline constexpr std::uint32_t kTlsPages = 8;
inline constexpr std::uint32_t kIpcBuffer = 0x80; // the IPC command buffer, in a thread's TLS
} // namespace layout

// The ARM11's clock: GetSystemTick counts it, and the runtime's virtual time is counted in it.
inline constexpr std::uint64_t kTicksPerSecond = 268111856;

// Why Process::run gave control back.
struct Stop {
    enum class Kind { Budget, ServiceCall, NotImplemented, NoCode, Fault, Deadlock, Exit };
    Kind kind{Kind::Budget};
    std::string message;
};

// A title's process: its memory, the kernel's objects and threads, and the loop that runs the recompiled code.
class Process {
public:
    struct Counters {
        std::uint64_t instructions{}; // as the code's budget counts them
        std::uint64_t interpreted{};  // instructions the code handed to the host one at a time
        std::uint64_t svcs{};
        std::uint64_t requests{};     // to services
        std::uint64_t idle_ticks{};   // virtual time that passed with every thread waiting
    };

    // Lays out the title's executable, stack, configuration pages and TLS. `image` and `code` must outlive the process.
    // Save data, extra data and the SD card live under `data_dir` (a folder in the system's temporary one if empty).
    Process(CtrImage& image, CodeLibrary& code, std::filesystem::path data_dir = {});
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // Runs until the guest needs something the runtime does not do, or `max_instructions` have run.
    Stop run(std::uint64_t max_instructions);

    [[nodiscard]] GuestMemory& memory() noexcept { return memory_; }
    // The running thread's registers (the main thread's before the first run).
    [[nodiscard]] recomp::Context& context() noexcept { return current_->ctx; }
    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }
    [[nodiscard]] std::uint64_t ticks() const noexcept { return ticks_; }
    [[nodiscard]] std::uint32_t app_memory() const noexcept { return app_memory_; }
    [[nodiscard]] std::uint32_t linear_heap() const noexcept { return linear_base_; }
    [[nodiscard]] std::size_t thread_count() const noexcept { return threads_.size(); }

    // Each svc and service request the guest makes, with its arguments and results, for traces.
    std::function<void(const std::string&)> on_trace;

private:
    struct Thread;

    struct Object {
        enum class Type { Session, Thread, Process, Mutex, Semaphore, Event, Timer, AddressArbiter, MemoryBlock,
                          ResourceLimit };
        enum Reset : std::uint32_t { kOneShot = 0, kSticky = 1, kPulse = 2 };
        Type type{};
        std::string name;
        std::uint32_t value{};  // an event's or timer's state, a semaphore's count, a mutex's lock count
        std::uint32_t limit{};  // a semaphore's maximum, an event's or timer's reset type
        Thread* owner{};        // a mutex's owner; the thread a thread handle names
        std::uint64_t next_tick{};  // a timer's next expiry, 0 when it is stopped
        std::uint64_t interval{};   // a timer's period in ticks, 0 for one shot
        std::uint32_t address{};    // a memory block's address in the guest, 0 until mapped
        std::uint32_t size{};
    };

    struct Thread {
        enum class State { Ready, Waiting, Dead };
        enum class Wait { None, Objects, Address, Sleep };
        std::uint32_t id{};
        std::string name;
        recomp::Context ctx{};
        std::array<std::uint32_t, 32> vfp{};
        std::uint32_t fpscr{};
        std::int32_t priority{};
        State state{State::Ready};
        Wait wait{Wait::None};
        std::vector<std::uint32_t> wait_handles;
        bool wait_all{};
        std::uint32_t wait_address{};
        std::uint64_t wake_tick{}; // when a sleep or a timed wait ends, 0 for never
    };

    void handle_svc(std::uint32_t number);
    // A request to a service session (services.cpp): reads the thread's command buffer and writes the reply there.
    void handle_request(const Object& session);
    [[nodiscard]] std::uint32_t command(std::uint32_t index) const;
    void reply(std::uint16_t command_id, std::initializer_list<std::uint32_t> values);
    void reply_with_handle(std::uint16_t command_id, std::uint32_t handle);
    void reply_error(std::uint16_t command_id, std::uint32_t result);

    // Threads and waits (scheduler.cpp).
    Thread& create_thread(std::string name, std::uint32_t entry, std::uint32_t argument, std::uint32_t stack_top,
                          std::int32_t priority);
    [[nodiscard]] Thread* pick() const;
    [[nodiscard]] bool signaled(const Object& o, const Thread& t) const;
    void acquire(Object& o, Thread& t);
    // Wakes the threads whose wait is now satisfied, and those whose time has come; fires timers.
    void wake();
    void ready(Thread& t, std::uint32_t result, std::uint32_t index);
    void sleep_current(std::uint64_t wake_tick);
    [[nodiscard]] std::uint64_t next_event() const;
    [[nodiscard]] std::string describe_waits() const;
    [[nodiscard]] static std::uint64_t nanos_to_ticks(std::int64_t nanos);

    std::uint32_t new_handle(Object::Type type, std::string name, std::uint32_t value = 0);
    [[nodiscard]] Object* object(std::uint32_t handle);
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
    Counters counters_;
    std::uint64_t ticks_{};
    std::optional<Stop> stop_;

    std::vector<std::unique_ptr<Thread>> threads_; // in round-robin order within a priority
    Thread* current_{};
    bool yielded_{}; // the current thread gave way to others of its priority
    std::uint32_t next_thread_id_{1};

    std::uint32_t app_memory_{};
    std::uint32_t linear_base_{};
    std::uint32_t linear_used_{};
    std::uint32_t heap_used_{};
    std::uint32_t shared_next_{layout::kSharedMemory};
    std::map<std::uint32_t, Object> handles_;
    std::uint32_t next_handle_{0x10};

    // What the services keep between requests (services.cpp).
    bool handle_apt(std::uint16_t id); // false when the command is not written yet
    std::uint32_t apt_lock_{};
    std::uint32_t apt_notification_{};
    std::uint32_t apt_parameter_event_{};
    struct AptParameter {
        std::uint32_t sender{};
        std::uint32_t signal{};
    };
    std::optional<AptParameter> apt_parameter_;
    std::uint64_t program_id_{};

    // fs (fs.cpp): archives by the 64-bit handle fs gives out, and the files and directories open as sessions.
    bool handle_fs(const Object& session, std::uint16_t id); // false when the command is not written yet
    struct FsArchive {
        std::uint32_t id{};
        std::filesystem::path host; // the folder that holds it; empty for the title's own RomFS
    };
    struct FsFile {
        std::filesystem::path host; // a file on the host, or
        std::uint64_t base{};       // a range of the image, for the RomFS
        std::uint64_t size{};
    };
    struct FsDirectory {
        std::vector<std::filesystem::directory_entry> entries;
        std::size_t next{};
    };
    std::map<std::uint64_t, FsArchive> fs_archives_;
    std::uint64_t fs_next_archive_{1};
    std::map<std::uint32_t, FsFile> fs_files_;            // by session handle
    std::map<std::uint32_t, FsDirectory> fs_directories_; // by session handle

    CtrImage& image_;
    std::filesystem::path data_dir_;
};

} // namespace mhf::ctr
