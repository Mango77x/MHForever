/* What the C that rpxrecomp.py writes is made of: a Wii U program's instructions on this machine. The guest's 4 GB lie at
   one fixed address of the host's, big-endian as the console keeps them; the registers are in a structure of the thread. */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#define MHF_GUEST 0x4000000000ull /* where the runtime maps the guest's memory */

typedef struct { uint8_t lt, gt, eq, so; } MhfCr;
typedef struct MhfPpc {
    uint32_t r[32];
    double f[32];
    MhfCr cr[8];
    uint32_t lr, ctr;
    uint8_t ca, ov, so;
    int32_t slice;  /* backward branches left until the thread offers its turn */
    void* thread;   /* the runtime's */
} MhfPpc;
typedef void (*MhfFunction)(MhfPpc*);
typedef struct { uint32_t address; MhfFunction function; } MhfEntry;

typedef struct {
    MhfFunction (*find)(uint32_t address);      /* a function by its address, never null */
    void (*turn)(MhfPpc* c);                    /* the slice is over */
    void (*trap)(MhfPpc* c, uint32_t address, uint32_t word);
    const MhfFunction* imports;                 /* in the order of the library's import table */
} MhfHost;
#ifdef __cplusplus
extern "C" {
#endif
extern MhfHost mhf_host;
#ifdef __cplusplus
}
#endif

#if defined(__clang__)
#define TAIL(call) do { __attribute__((musttail)) return call; } while (0)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define TAIL(call) do { call; return; } while (0)
#define UNLIKELY(x) (x)
#endif

#define P(a) ((uint8_t*)(uintptr_t)(MHF_GUEST + (uint32_t)(a)))
static inline uint32_t l8(uint32_t a) { return *P(a); }
static inline uint32_t l16(uint32_t a) { uint16_t v; memcpy(&v, P(a), 2); return __builtin_bswap16(v); }
static inline uint32_t l16s(uint32_t a) { return (uint32_t)(int32_t)(int16_t)l16(a); }
static inline uint32_t l32(uint32_t a) { uint32_t v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline uint64_t l64(uint32_t a) { uint64_t v; memcpy(&v, P(a), 8); return __builtin_bswap64(v); }
static inline void s8(uint32_t a, uint32_t v) { *P(a) = (uint8_t)v; }
static inline void s16(uint32_t a, uint32_t v) { uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(P(a), &x, 2); }
static inline void s32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(P(a), &v, 4); }
static inline void s64(uint32_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(P(a), &v, 8); }
static inline double lfs(uint32_t a) { uint32_t v = l32(a); float f; memcpy(&f, &v, 4); return f; }
static inline double lfd(uint32_t a) { uint64_t v = l64(a); double f; memcpy(&f, &v, 8); return f; }
static inline void sfs(uint32_t a, double d) { float f = (float)d; uint32_t v; memcpy(&v, &f, 4); s32(a, v); }
static inline void sfd(uint32_t a, double d) { uint64_t v; memcpy(&v, &d, 8); s64(a, v); }
static inline void sfi(uint32_t a, double d) { uint64_t v; memcpy(&v, &d, 8); s32(a, (uint32_t)v); }

#define SETCR(n, a, b) do { c->cr[n].lt = (a) < (b); c->cr[n].gt = (a) > (b); c->cr[n].eq = (a) == (b); c->cr[n].so = 0; } while (0)
static inline void cmps(MhfPpc* c, int n, uint32_t a, uint32_t b) { SETCR(n, (int32_t)a, (int32_t)b); }
static inline void cmpu(MhfPpc* c, int n, uint32_t a, uint32_t b) { SETCR(n, a, b); }
static inline void cmpf(MhfPpc* c, int n, double a, double b) { SETCR(n, a, b); c->cr[n].so = a != a || b != b; }
static inline uint32_t adc(MhfPpc* c, uint32_t a, uint32_t b, uint32_t in) { uint64_t t = (uint64_t)a + b + in; c->ca = (uint8_t)(t >> 32); return (uint32_t)t; }
static inline uint32_t rotl(uint32_t v, unsigned n) { n &= 31; return n ? v << n | v >> (32 - n) : v; }
static inline uint32_t sra(MhfPpc* c, uint32_t v, uint32_t n) {
    n &= 63;
    if (n > 31) { c->ca = v >> 31; return (uint32_t)((int32_t)v >> 31); }
    c->ca = (v >> 31) && n && (v << (32 - n)) != 0;
    return (uint32_t)((int32_t)v >> n);
}
static inline uint32_t divs(uint32_t a, uint32_t b) { return b == 0 || (a == 0x80000000u && b == 0xffffffffu) ? (uint32_t)((int32_t)a >> 31) : (uint32_t)((int32_t)a / (int32_t)b); }
static inline uint32_t clz(uint32_t v) { return v ? (uint32_t)__builtin_clz(v) : 32; }
static inline double toint(double v) { /* fctiwz: the integer in the low word */
    uint64_t bits = 0xfff8000000000000ull | (uint32_t)(v != v ? INT32_MIN : v >= 2147483647.0 ? INT32_MAX : v <= -2147483648.0 ? INT32_MIN : (int32_t)v);
    double d; memcpy(&d, &bits, 8); return d;
}
static inline uint32_t mfcr(MhfPpc* c) { uint32_t v = 0; for (int i = 0; i < 8; ++i) v = v << 4 | c->cr[i].lt << 3 | c->cr[i].gt << 2 | c->cr[i].eq << 1 | c->cr[i].so; return v; }
static inline void lswi(MhfPpc* c, unsigned d, uint32_t a, unsigned n) { for (unsigned i = 0; i < n; ++i) { unsigned r = (d + i / 4) & 31; if (!(i & 3)) c->r[r] = 0; c->r[r] |= l8(a + i) << (24 - 8 * (i & 3)); } }
static inline void stswi(MhfPpc* c, unsigned d, uint32_t a, unsigned n) { for (unsigned i = 0; i < n; ++i) s8(a + i, c->r[(d + i / 4) & 31] >> (24 - 8 * (i & 3))); }
static inline void turn(MhfPpc* c) { if (UNLIKELY(--c->slice < 0)) mhf_host.turn(c); }
