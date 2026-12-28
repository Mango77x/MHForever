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
namespace mhf::wiiu {
void profile(int) {}
}
#endif
