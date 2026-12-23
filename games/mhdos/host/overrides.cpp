// MH Dos (SLPM_662.80) research overrides for PS2Recomp's runner.
// The game's libkernel asks the IOP's LOADFILE RPC (0x80000006) to stop, unload or find modules; with no BIOS on
// the IOP nobody serves it, and _lf_bind retries forever. These calls go to the runtime instead.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_syscalls.h"
#include "runtime/ee_scheduler.h"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>
#include <iostream>

namespace
{
    constexpr uint32_t kSceSifStopModule = 0x0011C1A8u;
    constexpr uint32_t kSceSifUnloadModule = 0x0011C3B0u;
    constexpr uint32_t kSceSifSearchModuleByName = 0x0011C440u;
    // libkernel fileio: the semaphore its RPC-done interrupt signals. The runtime answers fileio RPCs at once.
    constexpr uint32_t kSceFsSemInit = 0x001182E0u;
    constexpr uint32_t kSceFsWaitS = 0x00118338u;
    // libkernel DelayThread waits on an EE timer alarm (SetTimerAlarm), and the runtime has no EE timers. Here it
    // waits on a kernel alarm (HSYNC ticks, ~63.6 us each) whose handler is the game's own _DelayThreadHandler slot.
    constexpr uint32_t kDelayThread = 0x00114B98u;
    constexpr uint32_t kDelayThreadHandler = 0x00114DD8u;
    constexpr int32_t kUnknownModule = -202; // KE_UNKNOWN_MODULE
    // libusbkb init: binds USBKB.IRX's RPC 0x80000211 in an endless retry loop. USB is not emulated (usbd and
    // usbkb are not started), so report what the library reports when its bind fails: no keyboard support.
    constexpr uint32_t kSceUsbKbInit = 0x001285D0u;

    void setV0(R5900Context *ctx, int32_t value) { setReturnS32(ctx, value); }
    uint32_t reg32(const R5900Context *ctx, int index) { return getRegU32(ctx, index); }
    void returnToCaller(R5900Context *ctx) { ctx->pc = getRegU32(ctx, 31); }


    void searchModuleByName(uint8_t *rdram, R5900Context *ctx, PS2Runtime *)
    {
        const uint32_t nameAddr = reg32(ctx, 4) & 0x01FFFFFFu;
        char name[64] = {};
        if (nameAddr < PS2_RAM_SIZE - sizeof(name))
            std::memcpy(name, rdram + nameAddr, sizeof(name) - 1);
        std::cout << "[mhdos] sceSifSearchModuleByName(\"" << name << "\") -> not loaded" << std::endl;
        setV0(ctx, kUnknownModule);
        returnToCaller(ctx);
    }

    void unloadModule(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        std::cout << "[mhdos] sceSifUnloadModule(" << static_cast<int32_t>(reg32(ctx, 4)) << ")" << std::endl;
        setV0(ctx, static_cast<int32_t>(reg32(ctx, 4)));
        returnToCaller(ctx);
    }

    void stopModule(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        std::cout << "[mhdos] sceSifStopModule(" << static_cast<int32_t>(reg32(ctx, 4)) << ")" << std::endl;
        returnToCaller(ctx); // the stub convention: pc = ra, then the handler sets v0
        ps2_syscalls::SifStopModule(rdram, ctx, runtime);
    }

    void usbKbInit(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        std::cout << "[mhdos] sceUsbKbInit -> no USB keyboard" << std::endl;
        setV0(ctx, -1);
        returnToCaller(ctx);
    }

    void returnZero(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        setV0(ctx, 0);
        returnToCaller(ctx);
    }

    std::mutex g_semaMutex;
    std::vector<int> g_freeSemas; // signalled delay semaphores: count back at 0, no waiters

    void delayThread(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t usec = getRegU32(ctx, 4);
        returnToCaller(ctx); // the thread resumes at ra once the semaphore is signalled
        EeScheduler &scheduler = runtime->eeScheduler();
        scheduler.bindMainContextForSyscall(*ctx, rdram);
        int sema = 0;
        {
            std::lock_guard<std::mutex> lock(g_semaMutex);
            if (!g_freeSemas.empty())
            {
                sema = g_freeSemas.back();
                g_freeSemas.pop_back();
            }
        }
        if (sema <= 0)
            sema = scheduler.createSemaphore(0, 1, 0, 0);
        const uint16_t ticks = static_cast<uint16_t>(std::clamp<uint32_t>((usec * 10u + 635u) / 636u, 1u, 0xFFFFu));
        if (sema <= 0 || scheduler.setAlarm(ticks, kDelayThreadHandler, static_cast<uint32_t>(sema),
                                             getRegU32(ctx, 28), getRegU32(ctx, 29)) < 0)
        {
            setV0(ctx, 0);
            return;
        }
        setV0(ctx, 0);
        scheduler.waitSemaphore(sema); // blocks: the dispatcher switches threads
    }

    void delayThreadHandler(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const int sema = static_cast<int>(getRegU32(ctx, 6)); // kernel alarm handler(id, time, arg)
        returnToCaller(ctx);
        EeScheduler &scheduler = runtime->eeScheduler();
        scheduler.bindMainContextForSyscall(*ctx, rdram);
        scheduler.signalSemaphore(sema, true);
        std::lock_guard<std::mutex> lock(g_semaMutex);
        g_freeSemas.push_back(sema);
    }

    void apply(PS2Runtime &runtime)
    {
        runtime.replaceFunction(kDelayThread, delayThread);
        runtime.replaceFunction(kDelayThreadHandler, delayThreadHandler);
        runtime.replaceFunction(kSceFsSemInit, returnZero);
        runtime.replaceFunction(kSceFsWaitS, returnZero);
        runtime.replaceFunction(kSceSifStopModule, stopModule);
        runtime.replaceFunction(kSceSifUnloadModule, unloadModule);
        runtime.replaceFunction(kSceSifSearchModuleByName, searchModuleByName);
        runtime.replaceFunction(kSceUsbKbInit, usbKbInit);
        std::cout << "[mhdos] overrides applied" << std::endl;
    }
}

PS2_REGISTER_GAME_OVERRIDE("MH Dos module RPCs", "SLPM_662.80", 0x00100008u, 0u, apply)
