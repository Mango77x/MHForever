// What every part of the Wii U runtime shares: the guest's memory, how the console's functions are written here, and the
// threads' interface.
#pragma once
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

#include "../recomp/ppc.h"

namespace mhf::wiiu {

// The console's functions -------------------------------------------------------------------------------------------
// WIIU_FUNCTION(OSGetTime) { ... } takes the caller's registers in `c` and leaves its result there.
struct Registration {
    Registration(const char* name, MhfFunction function);
};
MhfFunction find_function(const std::string& name);  // null when this runtime does not have it
#define WIIU_FUNCTION(name)                                                 \
    static void wiiu_##name(MhfPpc* c);                                     \
    static const ::mhf::wiiu::Registration registered_##name(#name, wiiu_##name); \
    static void wiiu_##name([[maybe_unused]] MhfPpc* c)
#define WIIU_RETURNS(name, value) \
    WIIU_FUNCTION(name) { c->r[3] = static_cast<uint32_t>(value); }

inline uint64_t pair(const MhfPpc* c, int first) { return static_cast<uint64_t>(c->r[first]) << 32 | c->r[first + 1]; }
inline void set_pair(MhfPpc* c, uint64_t value) { c->r[3] = static_cast<uint32_t>(value >> 32), c->r[4] = static_cast<uint32_t>(value); }
inline std::string text_at(uint32_t address) { return address ? reinterpret_cast<const char*>(P(address)) : ""; }
inline float float_at(uint32_t address) { return static_cast<float>(lfs(address)); }

// Memory of the runtime's own in the guest's space, never given back.
uint32_t guest_allocate(uint32_t size, uint32_t alignment = 32);
uint32_t guest_text(const std::string& text);
// The address the guest calls one of the console's functions by, for the ones it looks up itself. 0: not here.
uint32_t function_address(const std::string& name);
extern uint32_t small_data, small_data2;  // r13 and r2 of every thread

// Calls the guest's function and gives back its r3; the caller's registers stay as they were.
uint32_t call_guest(MhfPpc* c, uint32_t address, std::initializer_list<uint32_t> arguments);

// Threads -----------------------------------------------------------------------------------------------------------
// The console's three cores are one thread of the host: guest threads are fibers that hand over at calls that wait and,
// through `turn`, when they have run for long.
constexpr uint64_t kTicksPerSecond = 62156250;
uint64_t system_ticks();  // since the start, less the time it was held
void hold_time(bool on);
void skip_time(uint64_t ticks);  // the system stopped the program for as long
uint64_t calendar_ticks();  // since 2000
void sleep_until(uint64_t ticks);
// Waits until somebody wakes `object`; false when `deadline` (0: none) came first.
bool wait_on(uint32_t object, uint64_t deadline = 0);
void wake(uint32_t object);
void yield_turn();
int start_threads(uint32_t entry, uint32_t stack_size);  // runs until stop(); what it was given
// Runs `f` on the program's first stack and comes back: Android's Java does not work on the stacks of the game's threads.
void on_host_stack(const std::function<void()>& f);
void start_native_thread(const char* name, int priority, std::function<void(MhfPpc*)> body);
void stop(int code);
void print_threads();
MhfPpc* current_registers();

inline std::filesystem::path utf8_path(const std::string& s) { return std::filesystem::path(reinterpret_cast<const char8_t*>(s.c_str())); }
// Files -------------------------------------------------------------------------------------------------------------
struct Archive;
void mount(const std::string& wua, const std::string& data_folder);
std::vector<uint8_t> read_archive_file(const std::string& suffix);  // the first whose path ends so

// Picture, sound and controls ---------------------------------------------------------------------------------------
struct Options {
    std::string game, code, data = "data", dump, script, live;
    int frames = 0, every = 0;
    bool hidden = false, trace = false, graphics = false;
};
extern Options options;
void open_window();
void after_frame();  // a new picture was shown
uint64_t vsync_period();
void controls_frame();
// The console's keyboard: whether the game has it open, with its text so far, and what the player does with it.
bool keyboard_text(std::string& text);
void typed(const char* text);
enum class Typing { Back, Accept, Cancel };
void typing(Typing what);
inline int volume = 100;  // percent of the game's own loudness
void picture_done();
// Where the time of each picture goes; the slow ones are told in the log.
enum class Spent { Shaders, Textures, Files, Idle, Count };
struct Timed {
    explicit Timed(Spent what) : what_(what), from_(system_ticks()) {}
    ~Timed() { total[static_cast<int>(what_)] += system_ticks() - from_; }
    Timed(const Timed&) = delete;
    Timed& operator=(const Timed&) = delete;
    static inline uint64_t total[static_cast<int>(Spent::Count)]{};

private:
    Spent what_;
    uint64_t from_;
};
void profile(int seconds);
void memory_written(uint32_t address, uint32_t size);  // for the drawing, which keeps copies

}  // namespace mhf::wiiu
