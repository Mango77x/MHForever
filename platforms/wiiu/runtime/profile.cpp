// Where the time goes: looks at the running thread five hundred times a second and says the functions it was in.
#include "guest.hpp"
#if defined(_WIN32)
#include <windows.h>

#include <dbghelp.h>

#include <algorithm>
#include <map>
#include <thread>
#pragma comment(lib, "dbghelp.lib")

namespace mhf::wiiu {
void profile(int seconds) {
    HANDLE thread = nullptr;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    std::thread([thread, seconds] {
        std::map<DWORD64, int> seen;
        for (int i = 0; i < seconds * 500; ++i) {
            Sleep(1);
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            SuspendThread(thread);
            GetThreadContext(thread, &context);
            ResumeThread(thread);
            ++seen[context.Rip];
        }
        const HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS), SymInitialize(process, nullptr, TRUE);
        std::map<std::string, int> names;
        int total = 0;
        for (const auto& [at, count] : seen) {
            alignas(SYMBOL_INFO) char memory[sizeof(SYMBOL_INFO) + 256]{};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(memory);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO), symbol->MaxNameLen = 255;
            IMAGEHLP_MODULE64 module{};
            module.SizeOfStruct = sizeof module;
            SymGetModuleInfo64(process, at, &module);
            DWORD64 inside = 0;
            names[std::string(module.ModuleName) + "!" + (SymFromAddr(process, at, &inside, symbol) ? symbol->Name : "?")] += count, total += count;
        }
        std::vector<std::pair<int, std::string>> order;
        for (const auto& [name, count] : names) order.emplace_back(count, name);
        std::sort(order.rbegin(), order.rend());
        for (size_t i = 0; i < std::min<size_t>(order.size(), 30); ++i) std::printf("time %5.1f%% %s\n", 100.0 * order[i].first / total, order[i].second.c_str());
        std::fflush(stdout);
        CloseHandle(thread);
    }).detach();
}
}  // namespace mhf::wiiu
#else
#include <dlfcn.h>
#include <signal.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <thread>

namespace mhf::wiiu {
namespace {
std::atomic<uint64_t> instruction, callers_at[24];
void look(int, siginfo_t*, void* context) {
    const auto& machine = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__aarch64__)
    instruction = machine.pc, callers_at[0] = machine.regs[30];
#else
    instruction = static_cast<uint64_t>(machine.gregs[REG_RIP]);
    // The caller is among the first words of the stack. Not past the page: a thread's stack may end there.
    const auto top = static_cast<uint64_t>(machine.gregs[REG_RSP]);
    for (uint64_t i = 0; i < 24; ++i) callers_at[i] = (top & 4095) + 8 * i + 8 <= 4096 ? reinterpret_cast<const uint64_t*>(top)[i] : 0;
#endif
}
}  // namespace
void profile(int seconds) {
    struct sigaction action{};
    action.sa_sigaction = look, action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
    sigaction(SIGPROF, &action, nullptr);
    std::thread([thread = gettid(), seconds] {
        std::map<std::string, int> names, modules, callers;
        int total = 0;
        for (int i = 0; i < seconds * 500; ++i) {
            instruction = 0;
            syscall(SYS_tgkill, getpid(), thread, SIGPROF);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            const uint64_t at = instruction;
            Dl_info info{};
            if (!at || !dladdr(reinterpret_cast<void*>(at), &info) || !info.dli_fname) continue;
            const std::string path = info.dli_fname, module = path.substr(path.rfind('/') + 1);
            ++total, ++modules[module], ++names[module + " " + (info.dli_sname ? info.dli_sname : "?")];
            for (const auto& each : callers_at) {
                const uint64_t caller = each;
                Dl_info from{};
                if (!module.starts_with("libc.")) break;
                if (!dladdr(reinterpret_cast<void*>(caller), &from) || !from.dli_fname || std::string(from.dli_fname).ends_with("/libc.so")) continue;
                char offset[32];
                std::snprintf(offset, sizeof offset, " +%llx", static_cast<unsigned long long>(caller - reinterpret_cast<uint64_t>(from.dli_fbase)));
                ++callers[(info.dli_sname ? info.dli_sname : "?") + std::string(" called from ") + std::string(from.dli_fname).substr(std::string(from.dli_fname).rfind('/') + 1) + offset];
                break;
            }
        }
        for (const auto* each : {&modules, &names, &callers}) {
            std::vector<std::pair<int, std::string>> order;
            for (const auto& [name, count] : *each) order.emplace_back(count, name);
            std::sort(order.rbegin(), order.rend());
            for (size_t i = 0; i < std::min<size_t>(order.size(), 30); ++i) std::printf("time %5.1f%% %s\n", 100.0 * order[i].first / total, order[i].second.c_str());
        }
        std::fflush(stdout);
    }).detach();
}
}  // namespace mhf::wiiu
#endif
