#pragma once

// The interface between the code 3dsrecomp generates and the host that runs it, version 5 (docs/15-mh4u-plan.md, G1).
// The layout follows 3dsrecomp's abi/recomp.h (https://github.com/fearkov/3dsrecomp, MIT, Copyright (c) fearkov),
// written again here without its GCC/Clang-only helpers so that MSVC builds the host. The static_asserts hold the two
// to the same layout; 3dsrecomp's docs/interface.md says what every field means.

#include <cstddef>
#include <cstdint>

namespace mhf::ctr::recomp {

inline constexpr std::uint32_t kAbi = 5;
inline constexpr std::uint32_t kOldestAbi = 4; // code made for 4 never calls the svc callback, so a 5 host runs it

struct Context;
using Code = void (*)(Context*);

struct Host {
    std::uint8_t (*read8)(Context*, std::uint32_t);
    std::uint16_t (*read16)(Context*, std::uint32_t);
    std::uint32_t (*read32)(Context*, std::uint32_t);
    void (*write8)(Context*, std::uint32_t, std::uint8_t);
    void (*write16)(Context*, std::uint32_t, std::uint16_t);
    void (*write32)(Context*, std::uint32_t, std::uint32_t);
    // Runs one instruction the recompiler left to the interpreter; sets exit and r15 when it branches or fails.
    void (*interpret)(Context*, std::uint32_t address, std::uint32_t opcode);
    // The code for an address, bit 0 set for Thumb, or null.
    Code (*lookup)(Context*, std::uint32_t address);
    // Runs an svc in place, or sets exit to kExitSvc and svc to the number to leave it to the host's loop.
    void (*svc)(Context*, std::uint32_t number);
};

// Why the code gave control back to the host.
enum Exit : std::uint32_t {
    kExitNone = 0,   // the guest function returned; r15 is the return address
    kExitSvc = 1,    // an svc left for the host's loop; its number is in svc, r15 points after it
    kExitBudget = 2, // the budget ran out; r15 is the first instruction that did not run
    kExitUnwind = 3, // anything else; the host carries on from r15
};

struct Context {
    std::uint32_t r[16]; // r[15] is the next instruction to run, not that address plus 8
    std::uint8_t n, z, c, v, q, thumb, ge;
    std::uint8_t exclusive; // whether ldrex marked exclusive_address
    std::int32_t budget;
    std::uint32_t exit;
    std::uint32_t svc;
    std::uint32_t depth;
    std::uint32_t exclusive_address;
    std::uint32_t tls; // the read-only thread id register: the thread's TLS address
    std::uint8_t* const* read_pages;  // a host pointer for each 4 KiB page, or null when the host handles the access
    std::uint8_t* const* write_pages;
    std::uint32_t* vfp;   // s0 to s31, dN in s2N and s2N+1
    std::uint32_t* fpscr;
    const Host* host;
    void* user;
};

struct Entry {
    std::uint32_t address; // bit 0 set for Thumb
    Code code;
};

struct Module {
    const char* name;
    std::uint32_t* base; // where the host loaded it, written by the host
    std::uint32_t size;
    std::uint32_t count;
    const Entry* entries;
};

// What the code was made from, so a host can tell the functions whose bytes in memory changed (see interface.md).
struct Piece {
    std::uint32_t start;
    std::uint32_t end;
    std::uint64_t hash; // 64-bit FNV-1a of the piece's bytes
};

struct Run {
    std::uint32_t first;
    std::uint32_t end;
};

struct Origin {
    std::uint32_t first;
    std::uint32_t count;
    std::uint32_t start;
};

struct Origins {
    std::uint32_t count;
    std::uint32_t piece_count;
    const Piece* pieces;
    const Origin* functions;
    const Run* runs;
    const std::uint32_t* owners;
    std::uint8_t* stale;
    std::uint32_t* starts;
};

inline constexpr std::uint32_t kNoOrigin = 0xFFFFFFFF;
inline constexpr std::uint32_t kNoStart = 0xFFFFFFFF;

static_assert(offsetof(Context, n) == 64 && offsetof(Context, exclusive) == 71);
static_assert(offsetof(Context, budget) == 72 && offsetof(Context, exit) == 76 && offsetof(Context, svc) == 80);
static_assert(offsetof(Context, depth) == 84 && offsetof(Context, exclusive_address) == 88 && offsetof(Context, tls) == 92);
static_assert(offsetof(Context, read_pages) == 96 && offsetof(Context, write_pages) == 104);
static_assert(offsetof(Context, vfp) == 112 && offsetof(Context, fpscr) == 120);
static_assert(offsetof(Context, host) == 128 && offsetof(Context, user) == 136 && sizeof(Context) == 144);
static_assert(sizeof(Host) == 9 * sizeof(void*) && sizeof(Entry) == 16 && sizeof(Module) == 32);
static_assert(sizeof(Piece) == 16 && sizeof(Run) == 8 && sizeof(Origin) == 12 && sizeof(Origins) == 56);

} // namespace mhf::ctr::recomp
