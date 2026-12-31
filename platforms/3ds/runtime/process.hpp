#pragma once

#include "code_library.hpp"
#include "guest_memory.hpp"
#include "interpreter.hpp"
#include "pica.hpp"
#include "recomp_abi.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mhf::ctr {

class CtrImage;
class RomFsLayer;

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
inline constexpr std::uint32_t kVram = 0x1F000000;      // 6 MiB of video memory
inline constexpr std::uint32_t kVramSize = 0x00600000;
inline constexpr std::uint32_t kVramPhysical = 0x18000000;
inline constexpr std::uint32_t kFcramPhysical = 0x20000000; // where the linear heap's memory starts for the GPU
inline constexpr std::uint32_t kDspRam = 0x1FF00000;        // the DSP's memory, shared with the title
inline constexpr std::uint32_t kDspRamSize = 0x00080000;
} // namespace layout

// A picture one screen shows: where it is in the guest, its format and the distance between its rows.
struct Framebuffer {
    std::uint32_t address{}; // virtual, 0 before the title sets one
    std::uint32_t stride{};
    std::uint32_t format{}; // 0 RGBA8, 1 RGB8, 2 RGB565, 3 RGB5A1, 4 RGBA4
};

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
        std::uint64_t swaps{};        // pictures the title put on the top screen
    };

    // Lays out the title's executable, stack, configuration pages and TLS. `image` and `code` must outlive the process.
    // Save data, extra data and the SD card live under `data_dir` (a folder in the system's temporary one if empty).
    // `update` is the game's update, if any: its executable (and `code`, made from it) replaces the game's, and the game
    // finds the files it changes in its RomFS. It must outlive the process too.
    Process(CtrImage& image, CodeLibrary& code, std::filesystem::path data_dir = {}, CtrImage* update = nullptr);
    // What the title opens as its own RomFS and as its update's in place of the images', with mods' files; null for the
    // images' own. They must outlive the process.
    void set_romfs_layers(RomFsLayer* own, RomFsLayer* update) {
        layer_ = own;
        update_layer_ = update;
    }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // Runs until the guest needs something the runtime does not do, or `max_instructions` have run, or the screens
    // refresh, when `to_next_frame` says so.
    Stop run(std::uint64_t max_instructions, bool to_next_frame = false);

    [[nodiscard]] GuestMemory& memory() noexcept { return memory_; }
    // The running thread's registers (the main thread's before the first run).
    [[nodiscard]] recomp::Context& context() noexcept { return current_->ctx; }
    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }
    [[nodiscard]] std::uint64_t ticks() const noexcept { return ticks_; }
    [[nodiscard]] std::uint32_t app_memory() const noexcept { return app_memory_; }
    [[nodiscard]] std::uint32_t linear_heap() const noexcept { return linear_base_; }
    [[nodiscard]] std::size_t thread_count() const noexcept { return threads_.size(); }
    // Where the interpreter had to start because there was no recompiled code: hints for 3dsrecomp's next build
    // (odd for Thumb).
    [[nodiscard]] const std::set<std::uint32_t>& interpreted_entries() const noexcept { return interpreted_entries_; }

    // What each thread waits for, in words.
    [[nodiscard]] std::string describe_waits() const;
    // Each svc and service request the guest makes, with its arguments and results, for traces.
    std::function<void(const std::string&)> on_trace;
    // Each vertical blank, after the screens took their new pictures: the frame's number.
    std::function<void(std::uint64_t frame)> on_frame;

    // What the screens show (0 the top screen, 1 the bottom one), and the picture as 8-bit RGB rows, top row first,
    // the way a player sees it: 400 x 240 for the top screen, 320 x 240 for the bottom one. Empty before the title
    // sets a framebuffer.
    [[nodiscard]] const Framebuffer& framebuffer(int screen) const { return framebuffers_[screen]; }
    [[nodiscard]] std::vector<std::uint8_t> screen_rgb(int screen, int& width, int& height);
    [[nodiscard]] std::uint64_t frames() const noexcept { return frames_; }
    // How often the screens refresh, 59.83 a second as on the console unless a title made faster asks for more (MH4U
    // above 60 fps: the title shows at most one new picture per refresh).
    // The title sees one refresh in so many: at 2, 30 steady pictures a second, while its pad and the runtime keep to
    // every refresh.
    void show_every(unsigned refreshes) noexcept { show_every_ = std::max(refreshes, 1u); }
    void set_refresh_rate(double hz) { vblank_ticks_ = static_cast<std::uint64_t>(static_cast<double>(kTicksPerSecond) / hz); }
    [[nodiscard]] std::uint64_t command_lists() const noexcept { return command_lists_; }
    [[nodiscard]] const Pica::Counters& gpu() const noexcept { return pica_.counters(); }
    // The PICA200 and how addresses reach it, for a window that fills its triangles on the graphics card.
    [[nodiscard]] Pica& pica() noexcept { return pica_; }
    // The sound made since the last call: stereo samples at 32728 Hz, left first.
    [[nodiscard]] std::vector<std::int16_t> take_audio();
    [[nodiscard]] std::uint32_t virtual_address(std::uint32_t physical) const { return to_virtual(physical); }
    // Where a screen's framebuffer is, as the GPU sees it.
    [[nodiscard]] std::uint32_t screen_address(int screen) const { return to_physical(framebuffers_[static_cast<std::size_t>(screen)].address); }

    // The console's software keyboard, while the title waits for the player to write something; the answer, or none when
    // the player gives up. The title goes on by itself after answer_keyboard().
    struct Keyboard {
        std::string text;   // what is written already
        std::string hint;   // what the title asks for
        std::string error;  // why the title refused the last answer
        std::uint32_t max_length{}; // in UTF-16 units
        bool can_cancel{};
    };
    [[nodiscard]] const std::optional<Keyboard>& keyboard() const noexcept { return keyboard_; }
    void answer_keyboard(const std::optional<std::string>& text);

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
        std::uint32_t handle{};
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
    [[nodiscard]] bool lock_free(std::uint32_t address, std::uint32_t type, std::int32_t value) const;
    [[nodiscard]] static std::uint64_t nanos_to_ticks(std::int64_t nanos);

    std::uint32_t new_handle(Object::Type type, std::string name, std::uint32_t value = 0);
    // A new handle to a service's event (made the first time; `handle` is the service's own), as the console copies
    // one to the title: each ask gives another handle to the same event.
    std::uint32_t service_event(std::uint32_t& handle, const char* name);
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
    Interpreter interpreter_{memory_};
    Pica pica_{memory_, [this](std::uint32_t physical) { return to_virtual(physical); }};
    std::set<std::uint32_t> interpreted_entries_;
    std::array<std::uint32_t, 1024> last_entries_{}; // lately put in there, each in a slot its address picks
    void interpret(std::uint64_t end); // runs the current thread in the interpreter until it reaches recompiled code
    recomp::Host host_{};
    Counters counters_;
    std::uint64_t ticks_{};
    std::optional<Stop> stop_;

    std::vector<std::unique_ptr<Thread>> threads_; // in round-robin order within a priority
    Thread* current_{};
    bool yielded_{}; // the current thread gave way to others of its priority
    bool same_objects_{}; // what ran last changed no object a thread could wait for
    std::uint32_t next_thread_id_{1};

    std::uint32_t app_memory_{};
    std::uint32_t linear_base_{};
    std::uint32_t linear_used_{};
    std::uint32_t heap_used_{};
    std::uint32_t shared_next_{layout::kSharedMemory};
    std::map<std::uint32_t, std::shared_ptr<Object>> handles_; // a handle names a kernel object; DuplicateHandle and handles copied to the title name the same one
    std::uint32_t next_handle_{0x10};
    std::vector<std::uint32_t> timers_; // the handles of the timers: time moves on every svc, and timers are few
    std::int32_t slice_{};              // the budget the code runs with now

    // What the services keep between requests (services.cpp).
    bool handle_apt(std::uint16_t id); // false when the command is not written yet
    bool handle_system(const std::string& service, std::uint16_t id); // hid, cfg, ptm, ndm, am, nim, frd (system.cpp)
    // A memory block a service shares with the title (hid's input, gsp's interrupts...), mapped when the title maps it.
    std::uint32_t service_block(const std::string& name, std::uint32_t size);
    // gsp::Gpu and the GPU's memory side (gpu.cpp).
    bool handle_gsp(std::uint16_t id);
    void gsp_interrupt(std::uint32_t interrupt); // 0 PSC0, 1 PSC1, 2 top vblank, 3 bottom vblank, 4 PPF, 5 P3D, 6 DMA
    void gsp_run_queue();
    void gsp_command(std::uint32_t id, const std::uint32_t* data);
    void vblank();
    [[nodiscard]] std::uint32_t to_virtual(std::uint32_t physical) const;
    [[nodiscard]] std::uint32_t to_physical(std::uint32_t address) const;
    void memory_fill(std::uint32_t start, std::uint32_t end, std::uint32_t value, std::uint32_t control);
    void display_transfer(std::uint32_t from, std::uint32_t to, std::uint32_t from_size, std::uint32_t to_size,
                          std::uint32_t flags);
    void texture_copy(std::uint32_t from, std::uint32_t to, std::uint32_t size, std::uint32_t from_gap,
                      std::uint32_t to_gap);
    std::uint32_t gsp_block_{};
    std::uint32_t gsp_event_{};    // the title's event GSP signals with each interrupt it queues
    std::uint32_t gsp_slot_{};     // the title's slot in the shared block
    std::array<Framebuffer, 2> framebuffers_{};
    std::uint64_t next_vblank_{};
    unsigned show_every_{1};
    std::uint64_t vblank_ticks_{kTicksPerSecond * 100 / 5983}; // the screens refresh at 59.83 Hz
    std::uint64_t frames_{};
    std::uint64_t command_lists_{};

    // dsp::DSP (dsp.cpp): the audio firmware's pipes, its memory and the semaphore it signals each audio frame.
    bool handle_dsp(std::uint16_t id);
    void dsp_frame();
    void dsp_play(); // dsp_voices.cpp: an audio frame of the voices and the mixer
    struct DspMix;
    std::shared_ptr<DspMix> dsp_mix_;
    std::vector<std::uint8_t> dsp_audio_pipe_;
    std::uint32_t dsp_semaphore_event_{};
    std::vector<std::uint32_t> dsp_interrupt_events_;
    std::uint32_t dsp_mask_{};
    std::uint32_t dsp_value_{};
    bool dsp_running_{};
    std::uint64_t next_audio_frame_{};

    // ir:USER (ir.cpp): the Circle Pad Pro.
    struct Ir {
        std::uint32_t block{};
        bool shared{};
        std::uint32_t size{}, slots{}, begin{}, end{}, count{};
        bool connected{};
        std::uint64_t period{};
        std::uint64_t next_report{};
        std::array<std::uint32_t, 3> events{}; // received, sent, connection status
    };
    bool handle_ir(std::uint16_t id);
    void ir_write(const void* bytes, std::uint32_t size, std::uint32_t offset);
    void ir_write8(std::uint8_t value, std::uint32_t offset);
    void ir_signal(std::size_t event);
    void ir_receive_info();
    void ir_receive(const std::vector<std::uint8_t>& payload);
    void ir_report();
    Ir ir_;

    // nwm::UDS, local wireless with nobody in range (uds.cpp).
    struct Uds {
        std::uint32_t event{};                           // says the connection's status changed
        std::map<std::uint32_t, std::uint32_t> received; // an event for each bind id
        std::array<std::uint32_t, 10> node{};            // this console's, as the title gave it
        std::uint32_t most{1};                           // nodes its network takes
        bool host{};
        bool joined{}; // the title was not told yet that this console is in the network
    };
    bool handle_uds(std::uint16_t id);
    void uds_changed();
    Uds uds_;

    // y2r:u (y2r.cpp): the video colour converter.
    struct Y2r {
        struct Buffer {
            std::uint32_t address{};
            std::uint16_t transfer{};
            std::uint16_t gap{};
        };
        std::uint32_t input_format{};
        std::uint32_t output_format{};
        std::uint32_t rotation{};
        bool tiled{};
        std::uint32_t line_width{};
        std::uint32_t lines{};
        std::array<std::int32_t, 8> coefficients{0x100, 0x166, 0xB6, 0x58, 0x1C5, -0x166F, 0x10EE, -0x1C5B};
        std::uint32_t standard{};
        std::uint32_t alpha{0xFF};
        Buffer y, u, v, yuyv, output;
        std::uint32_t event{};
    };
    bool handle_y2r(std::uint16_t id);
    void y2r_gather(const Y2r::Buffer& from, std::size_t count, std::uint32_t width, std::vector<std::uint8_t>& out);
    void y2r_convert();
    Y2r y2r_;

    char image_region_{}; // the last letter of the title's product code
    std::uint32_t hid_block_{};
    std::array<std::uint32_t, 5> hid_events_{};
    // Each frame, hid writes the buttons and the touch screen into its block and signals the pad events.
    void hid_update();
    std::uint32_t hid_pad_index_{};
    std::uint32_t hid_touch_index_{};
    std::uint32_t hid_previous_{};
    std::array<std::array<std::uint64_t, 2>, 2> hid_reset_ticks_{}; // pad and touch: the latest ring restart, the one before

public:
    // The input the next frames report: 3DS button bits (A 0, B 1, Select 2, Start 3, right 4, left 5, up 6, down 7,
    // R 8, L 9, X 10, Y 11), the circle pad from -1 to 1, and a touch on the bottom screen when `touching`.
    struct Input {
        std::uint32_t buttons{};
        float circle_x{};
        float circle_y{};
        bool touching{};
        std::uint16_t touch_x{};
        std::uint16_t touch_y{};
        float c_stick_x{}; // the Circle Pad Pro's stick and buttons
        float c_stick_y{};
        bool zl{};
        bool zr{};
    };
    Input input;

private:
    std::uint32_t apt_lock_{};
    std::uint32_t apt_notification_{};
    std::uint32_t apt_parameter_event_{};
    struct AptParameter {
        std::uint32_t sender{};
        std::uint32_t signal{};
        std::vector<std::uint8_t> data{};
        std::uint32_t block_size{}; // of the memory it shares, if any
    };
    void apt_send(AptParameter parameter); // to the title, which waits for it on its parameter event
    void open_keyboard();
    void keyboard_checked(const std::vector<std::uint8_t>& config); // the title looked at the answer
    void finish_keyboard(std::int32_t result);
    std::vector<std::uint8_t> keyboard_config_; // as the title filled it (keyboard.cpp)
    std::uint32_t keyboard_text_{};             // the block the title shares for the text
    std::string keyboard_answer_;
    std::optional<Keyboard> keyboard_;
    std::optional<AptParameter> apt_parameter_;
    std::uint64_t program_id_{};
    RomFsLayer* layer_{};
    RomFsLayer* update_layer_{};
    bool text_open_{}; // a mod made the title's code writable: it is checked again when the mod flushes the caches

    // fs (fs.cpp): archives by the 64-bit handle fs gives out, and the files and directories open as sessions.
    bool handle_fs(const Object& session, std::uint16_t id); // false when the command is not written yet
    struct FsArchive {
        std::uint32_t id{};
        std::filesystem::path host; // the folder that holds it; empty for the title's own RomFS
    };
    struct FsFile {
        std::filesystem::path host; // a file on the host, or
        std::uint64_t base{};       // a range of an image, for a RomFS
        std::uint64_t size{};
        CtrImage* image{};          // the game's or its update's
        RomFsLayer* layer{};        // or one of them with mods' files over it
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
    CtrImage* update_{}; // the game's update, or null
    std::filesystem::path data_dir_;
};

} // namespace mhf::ctr
