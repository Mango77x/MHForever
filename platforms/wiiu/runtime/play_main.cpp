// mhf_wiiu_play <game.wua> --code <library> [--data <folder>] [--frames N] [--hidden] [--dump <folder> --every N]
// The player's choices, from the launcher: [--layout top-corner|stacked|side|bottom-corner|hidden] [--corner-size N]
// [--hud-size N] [--volume N] [--mouse-camera-speed N] [--fullscreen] [--keymap ...] [--padmap ...] [--actions ...]
// [--controls-file <file>]
// Runs a Wii U game of the player's: its files from the .wua, its code from the library rpxrecomp.py's output makes.
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "graphics.hpp"
#include "guest.hpp"
#include "play_host.hpp"
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#endif

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace mhf::wiiu {
Options options;
void host_turn(MhfPpc* c);
extern uint32_t main_memory_start, main_memory_end;

namespace {
constexpr uint32_t kCode = 0x02000000, kCodeSize = 0x01000000, kOwn = 0xc1800000, kOwnEnd = 0xc4000000;
constexpr int kMaxImports = 2048;
std::map<std::string, MhfFunction>& functions() {
    static std::map<std::string, MhfFunction> all;
    return all;
}
std::vector<MhfFunction> code_table;
MhfFunction import_table[kMaxImports];
std::string import_names[kMaxImports];
MhfFunction real_functions[kMaxImports];
std::unordered_map<uint32_t, MhfFunction> by_address;
std::map<std::string, uint32_t> addresses;
int import_count = 0;
uint32_t own_next = kOwn, looked_up_next = 0xc1700000;
MhfHost* host = nullptr;

template <int K>
void missing(MhfPpc* c) {
    static bool said = false;
    if (!said) std::printf("not made yet: %s (r3 %08x r4 %08x r5 %08x, from %08x)\n", import_names[K].c_str(), c->r[3], c->r[4], c->r[5], c->lr);
    said = true;
    c->r[3] = 0;
}
template <int K>
void traced(MhfPpc* c) {
    std::printf("%s(%x, %x, %x, %x, %x) from %08x\n", import_names[K].c_str(), c->r[3], c->r[4], c->r[5], c->r[6], c->r[7], c->lr);
    real_functions[K](c);
}
template <int... K>
void fill(std::integer_sequence<int, K...>, MhfFunction* m, MhfFunction* t) {
    static constexpr MhfFunction all[] = {missing<K>...}, told[] = {traced<K>...};
    std::copy(std::begin(all), std::end(all), m), std::copy(std::begin(told), std::end(told), t);
}

void unknown_function(MhfPpc* c) {
    std::printf("a call to something that is no function: ctr %08x lr %08x r3 %08x\n", c->ctr, c->lr, c->r[3]);
    print_threads();
    stop(4);
}
MhfFunction find(uint32_t address) {
    if (address - kCode < kCodeSize && !(address & 3))
        if (const MhfFunction f = code_table[(address - kCode) / 4]) return f;
    const auto found = by_address.find(address);
    if (found != by_address.end()) return found->second;
    std::printf("no function at %08x\n", address);
    return unknown_function;
}
void trap(MhfPpc* c, uint32_t address, uint32_t word) {
    std::printf("stopped at %08x (%08x), lr %08x\n", address, word, c->lr);
    print_threads();
    stop(5);
}

void commit(uint32_t at, uint64_t size) {
#if defined(_WIN32)
    if (!VirtualAlloc(P(at), size, MEM_COMMIT, PAGE_READWRITE)) throw std::runtime_error("not enough memory");
#else
    if (mprotect(P(at), size, PROT_READ | PROT_WRITE)) throw std::runtime_error("not enough memory");
#endif
}
void make_memory() {
#if defined(_WIN32)
    if (!VirtualAlloc(reinterpret_cast<void*>(MHF_GUEST), (1ull << 32) + 65536, MEM_RESERVE, PAGE_NOACCESS)) throw std::runtime_error("the game's address space is taken");
#else
    if (mmap(reinterpret_cast<void*>(MHF_GUEST), (1ull << 32) + 65536, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0) == MAP_FAILED)
        throw std::runtime_error("the game's address space is taken");
#endif
    commit(kCode, kCodeSize), commit(0x10000000, 0x40000000), commit(0xc0000000, kOwnEnd - 0xc0000000);
    commit(0xe0000000, 0x02800000), commit(0xf4000000, 0x02000000);
}

struct Section {
    uint32_t kind, address, size, link, info, name;
    std::vector<uint8_t> data;
};
uint32_t be32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// Puts the program in memory; the code itself comes from the library, only its constants are read here.
uint32_t load(const std::vector<uint8_t>& b, uint32_t& stack_size) {
    if (b.size() < 52 || std::memcmp(b.data(), "\177ELF", 4) || b[16] != 0xfe) throw std::runtime_error("the game's program is damaged");
    const uint32_t table = be32(&b[32]), count = b[48] << 8 | b[49], names = b[50] << 8 | b[51];
    std::vector<Section> sections(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* h = &b.at(table + i * 40);
        Section& s = sections[i];
        s = {be32(h + 4), be32(h + 12), be32(h + 20), be32(h + 24), be32(h + 28), be32(h), {}};
        const uint32_t offset = be32(h + 16);
        if (s.kind == 8 || !offset) continue;
        if (be32(h + 8) & 0x08000000) {
            s.data.resize(be32(&b.at(offset)));
            const int n = stbi_zlib_decode_buffer(reinterpret_cast<char*>(s.data.data()), static_cast<int>(s.data.size()), reinterpret_cast<const char*>(&b.at(offset + 4)), static_cast<int>(s.size - 4));
            if (n != static_cast<int>(s.data.size())) throw std::runtime_error("the game's program is damaged");
        } else s.data.assign(b.begin() + offset, b.begin() + offset + s.size);
    }
    const auto name = [&](const Section& t, uint32_t at) { return std::string(reinterpret_cast<const char*>(&t.data.at(at))); };
    uint32_t end = 0;
    for (const Section& s : sections) {
        if (!s.address || s.address >= 0xc0000000) continue;
        if (!s.data.empty()) std::memcpy(P(s.address), s.data.data(), s.data.size());
        if (s.address >= 0x10000000) end = std::max<uint32_t>(end, s.address + static_cast<uint32_t>(std::max<size_t>(s.data.size(), s.kind == 8 ? s.size : 0)));
    }
    main_memory_start = (end + 0xffff) & ~0xffffu, main_memory_end = 0x50000000;

    static MhfFunction misses[kMaxImports], traces[kMaxImports];
    fill(std::make_integer_sequence<int, kMaxImports>{}, misses, traces);
    for (const Section& s : sections)
        if (s.kind == 0x80000004) small_data = be32(&s.data[0x24]), small_data2 = be32(&s.data[0x28]), stack_size = be32(&s.data[0x2c]);
    std::vector<uint32_t> values;
    std::map<uint32_t, uint32_t> moved;  // the variables of the system's libraries: as in rpxrecomp.py
    for (const Section& s : sections) {
        if (s.kind != 2) continue;
        for (size_t k = 0; k < s.data.size(); k += 16) {
            const uint8_t* e = &s.data[k];
            const uint32_t value = be32(e + 4), section = e[14] << 8 | e[15];
            const std::string own = name(sections[s.link], be32(e));
            values.push_back(value);
            if (own.empty() || section >= count || sections[section].kind != 0x80000002 || addresses.contains(own)) continue;
            const int k_import = import_count++;
            if (k_import >= kMaxImports) throw std::runtime_error("too many functions of the console");
            addresses[own] = value, import_names[k_import] = own;
            const MhfFunction f = find_function(own);
            real_functions[k_import] = f ? f : misses[k_import];
            import_table[k_import] = options.trace ? traces[k_import] : real_functions[k_import];
            if (name(sections[names], sections[section].name)[1] == 'f') by_address[value] = import_table[k_import];
            else moved[value] = 0xc1000000 + 0x1000 * k_import;
        }
    }
    for (const auto [value, at] : moved)
        for (const auto& [own, address] : std::map(addresses))
            if (address == value) {
                addresses[own] = at;
                if (own.starts_with("MEM")) s32(at, function_address(own + ".call"));
                else if (own == "__gh_FOPEN_MAX") s32(at, 100);
            }
    for (const Section& s : sections) {
        if (s.kind != 4 || !sections[s.info].address || sections[s.info].address < 0x10000000) continue;
        for (size_t k = 0; k < s.data.size(); k += 12) {
            const uint32_t at = be32(&s.data[k]), info = be32(&s.data[k + 4]);
            uint32_t value = values.at(info >> 8);
            if (const auto m = moved.find(value); m != moved.end()) value = m->second;
            if ((info & 255) == 1) s32(at, value + be32(&s.data[k + 8]));
        }
    }
    return be32(&b[24]);
}

void* symbol(void* library, const char* name) {
#if defined(_WIN32)
    void* p = reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
    void* p = dlsym(library, name);
#endif
    if (!p) throw std::runtime_error("the code library is not one of these");
    return p;
}
void load_code(const std::string& path) {
#if defined(_WIN32)
    void* library = LoadLibraryW(std::filesystem::absolute(utf8_path(path)).c_str());
#else
    void* library = dlopen(std::filesystem::absolute(utf8_path(path)).c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    if (!library) throw std::runtime_error("cannot load " + path);
    host = reinterpret_cast<MhfHost* (*)()>(symbol(library, "mhf_code_host"))();
    const uint32_t count = *static_cast<uint32_t*>(symbol(library, "mhf_code_count"));
    const auto* entries = static_cast<const MhfEntry*>(symbol(library, "mhf_code_entries"));
    code_table.assign(kCodeSize / 4, nullptr);
    for (uint32_t i = 0; i < count; ++i) code_table[(entries[i].address - kCode) / 4] = entries[i].function;
}

// Says where a fault was, in the game's terms, and ends the program.
void tell_fault(unsigned kind, uint64_t at, uint64_t instruction, uint64_t module, const char* file) {
    static bool once = false;
    if (std::exchange(once, true)) std::_Exit(6);
    std::printf("fault %08x at %llx (the game's %08x), instruction %llx\n", kind, static_cast<unsigned long long>(at), static_cast<uint32_t>(at - MHF_GUEST),
                static_cast<unsigned long long>(instruction));
    // The function of the game it was in: the nearest below the instruction.
    uint32_t best = 0;
    uint64_t nearest = 0;
    for (uint32_t i = 0; i < code_table.size(); ++i)
        if (const auto f = reinterpret_cast<uint64_t>(code_table[i]); f && f <= instruction && f > nearest) nearest = f, best = kCode + 4 * i;
    std::printf("in %s +%llx, near function %08x\n", file, static_cast<unsigned long long>(instruction - module), best);
    if (const MhfPpc* c = current_registers())
        for (int i = 0; i < 32; ++i) std::printf("r%-2d %08x%s", i, c->r[i], i % 8 == 7 ? "\n" : "  ");
    print_threads();
    std::fflush(stdout);
#if !defined(__ANDROID__)
    std::_Exit(6);
#endif
}
#if defined(_WIN32)
LONG CALLBACK on_fault(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->ExceptionCode != EXCEPTION_STACK_OVERFLOW &&
        e->ExceptionRecord->ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    HMODULE module = nullptr;
    GetModuleHandleExW(6, reinterpret_cast<LPCWSTR>(e->ContextRecord->Rip), &module);
    char file[MAX_PATH] = "";
    GetModuleFileNameA(module, file, MAX_PATH);
    tell_fault(e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionInformation[1], e->ContextRecord->Rip, reinterpret_cast<uint64_t>(module), file);
    return EXCEPTION_CONTINUE_SEARCH;
}
void watch_faults() { AddVectoredExceptionHandler(1, on_fault); }
#else
struct sigaction systems[NSIG];
void on_fault(int signal, siginfo_t* info, void* context) {
    const auto& machine = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__aarch64__)
    const uint64_t instruction = machine.pc;
#else
    const auto instruction = static_cast<uint64_t>(machine.gregs[REG_RIP]);
#endif
    Dl_info module{};
    dladdr(reinterpret_cast<void*>(instruction), &module);
    tell_fault(static_cast<unsigned>(signal), reinterpret_cast<uint64_t>(info->si_addr), instruction, reinterpret_cast<uint64_t>(module.dli_fbase), module.dli_fname ? module.dli_fname : "?");
    sigaction(signal, &systems[signal], nullptr);  // it happens again, and Android keeps a report of it
}
void watch_faults() {
    static char stack[128 << 10];  // the thread's own may be what is full
    stack_t own{};
    own.ss_sp = stack, own.ss_size = sizeof stack;
    sigaltstack(&own, nullptr);
    struct sigaction action{};
    action.sa_sigaction = on_fault, action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (const int signal : {SIGSEGV, SIGBUS, SIGILL}) sigaction(signal, &action, &systems[signal]);
}
#endif
}  // namespace

Registration::Registration(const char* name, MhfFunction function) { functions()[name] = function; }
MhfFunction find_function(const std::string& name) {
    const auto f = functions().find(name);
    return f == functions().end() ? nullptr : f->second;
}
uint32_t function_address(const std::string& asked) {
    const std::string name = asked.substr(0, asked.find('.'));
    if (name == asked)
        if (const auto a = addresses.find(name); a != addresses.end()) return a->second;
    if (const auto a = addresses.find(name + ".call"); a != addresses.end()) return a->second;
    const MhfFunction f = find_function(name);
    if (!f) return 0;
    const uint32_t at = looked_up_next;
    looked_up_next += 4;
    by_address[at] = f, addresses[name + ".call"] = at;
    return at;
}
uint32_t guest_allocate(uint32_t size, uint32_t alignment) {
    const uint32_t at = (own_next + alignment - 1) & ~(alignment - 1);
    if (at + size > kOwnEnd) throw std::runtime_error("the runtime's own memory is full");
    own_next = at + size;
    return at;
}
uint32_t guest_text(const std::string& text) {
    const uint32_t at = guest_allocate(static_cast<uint32_t>(text.size()) + 1, 4);
    std::memcpy(P(at), text.c_str(), text.size() + 1);
    return at;
}
uint32_t call_guest(MhfPpc* c, uint32_t address, std::initializer_list<uint32_t> arguments) {
    const MhfPpc saved = *c;
    int i = 3;
    for (const uint32_t a : arguments) c->r[i++] = a;
    c->r[1] = (c->r[1] - 64) & ~15u;
    s32(c->r[1], saved.r[1]);
    host->find(address)(c);
    const uint32_t result = c->r[3];
    *c = saved;
    return result;
}
}  // namespace mhf::wiiu

MhfHost mhf_host;

int main(int argc, char** argv) {
    using namespace mhf::wiiu;
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            const auto next = [&] {
                if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
                return std::string(argv[++i]);
            };
            if (a == "--code") options.code = next();
            else if (a == "--data") options.data = next();
            else if (a == "--frames") options.frames = std::stoi(next());
            else if (a == "--dump") options.dump = next();
            else if (a == "--every") options.every = std::stoi(next());
            else if (a == "--script") options.script = next();
            else if (a == "--live") options.live = next();
            else if (a == "--hidden") options.hidden = true;
            else if (a == "--layout") {
                if (!parse_layout(next(), play.settings.layout)) throw std::runtime_error("--layout takes top-corner, stacked, side, bottom-corner or hidden");
            } else if (a == "--corner-size") play.settings.corner_size = std::clamp(std::stoi(next()), 50, 150);
            else if (a == "--hud-size") play.settings.hud_size = std::clamp(std::stoi(next()) / 10 * 10, 50, 100);
            else if (a == "--fps") play.settings.fps = std::clamp((std::stoi(next()) + 15) / 30 * 30, 30, 180);
            else if (a == "--native-rate") play.settings.native_rate = true;
            else if (a == "--volume") play.settings.volume = std::clamp(std::stoi(next()), 0, 100);
            else if (a == "--mouse-camera-speed") play.settings.mouse_speed = std::clamp(std::stoi(next()), 25, 300);
            else if (a == "--fullscreen") play.settings.fullscreen = true;
            else if (a == "--keymap") play.keys = mhf::host::parse_keymap(next());
            else if (a == "--padmap") play.pad = mhf::host::with_own_triggers(mhf::host::parse_padmap(next()));
            else if (a == "--actions") play.actions = mhf::host::parse_action_map(next());
            else if (a == "--controls-file") play.controls_file = next();  // where the menu writes what the player changed
            else if (a == "--trace") options.trace = true;
            else if (a == "--graphics") options.graphics = true;  // says what it draws with and keeps the shaders
            else options.game = a;
        }
        if (options.game.empty() || options.code.empty()) throw std::runtime_error("usage: mhf_wiiu_play <game.wua> --code <library>");
        watch_faults();
        std::setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
        mount(options.game, options.data);
        make_memory();
        load_code(options.code);
        uint32_t stack_size = 1 << 20;
        const uint32_t entry = load(read_archive_file(".rpx"), stack_size);
        *host = {find, host_turn, trap, import_table};
        mhf_host = *host;
        std::printf("program loaded: entry %08x, %d functions of the console, memory from %08x\n", entry, import_count, main_memory_start);
        open_window();
        return start_threads(entry, std::max(stack_size, 1u << 20));
    } catch (const std::exception& e) {
        std::printf("error: %s\n", e.what());
        return 1;
    }
}
