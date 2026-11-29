// A sampling profiler for developers: where the threads that ask for it spend their time (Windows only; elsewhere it
// does nothing). Each sampled thread is stopped about every millisecond and its instruction pointer counted; at the end
// the counts are summed per function, named from the program's debug information, and the busiest ones printed.

#include "sampler.hpp"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
// windows.h first
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mhf::ctr {

struct Sampler::Impl {
    struct Target {
        HANDLE thread{};
        std::string name;
        std::unordered_map<std::uint64_t, unsigned> hits;
        std::unordered_map<std::uint64_t, unsigned> own; // the nearest function of the program itself on the stack
        unsigned samples{};
    };
    std::mutex mutex;
    std::vector<Target> targets;
    std::atomic<bool> stop{false};
    std::atomic<bool> active{true};
    std::thread worker;

    std::uint64_t exe_begin{};
    std::uint64_t exe_end{};

    // Walks the stack up to the first return address inside the program (not a system or driver library).
    std::uint64_t nearest_own(CONTEXT c) const {
        for (int depth = 0; depth < 48 && c.Rip != 0; ++depth) {
            if (c.Rip >= exe_begin && c.Rip < exe_end) return c.Rip;
            DWORD64 base = 0;
            PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
            if (entry == nullptr) {
                c.Rip = *reinterpret_cast<const DWORD64*>(c.Rsp);
                c.Rsp += 8;
            } else {
                void* data = nullptr;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, entry, &c, &data, &frame, nullptr);
            }
        }
        return 0;
    }

    void run() {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleA(nullptr));
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const std::uint8_t*>(dos) + dos->e_lfanew);
        exe_begin = reinterpret_cast<std::uint64_t>(dos);
        exe_end = exe_begin + nt->OptionalHeader.SizeOfImage;
        timeBeginPeriod(1);
        while (!stop) {
            {
                std::lock_guard lock(mutex);
                for (Target& t : targets) {
                    if (!active) break;
                    if (SuspendThread(t.thread) == static_cast<DWORD>(-1)) continue;
                    CONTEXT context{};
                    context.ContextFlags = CONTEXT_FULL;
                    // Nothing that allocates while the thread is stopped: it may hold the heap's lock.
                    const bool got = GetThreadContext(t.thread, &context) != 0;
                    const std::uint64_t own = got ? nearest_own(context) : 0;
                    ResumeThread(t.thread);
                    if (got) {
                        ++t.hits[context.Rip];
                        ++t.samples;
                        ++t.own[own];
                    }
                }
            }
            Sleep(1);
        }
        timeEndPeriod(1);
    }
};

Sampler::Sampler() : impl_(std::make_unique<Impl>()) { impl_->worker = std::thread([this] { impl_->run(); }); }

Sampler::~Sampler() {
    impl_->stop = true;
    if (impl_->worker.joinable()) impl_->worker.join();
    for (auto& t : impl_->targets) CloseHandle(t.thread);
}

void Sampler::set_active(bool on) { impl_->active = on; }

void Sampler::add_this_thread(const std::string& name) {
    HANDLE handle{};
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    std::lock_guard lock(impl_->mutex);
    impl_->targets.push_back({handle, name, {}, {}, 0});
}

void Sampler::report(int top) {
    impl_->stop = true;
    if (impl_->worker.joinable()) impl_->worker.join();
    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    // All threads of a kind (the shading workers, say) are summed under their name.
    std::map<std::string, std::pair<unsigned, std::unordered_map<std::string, unsigned>>> kinds;
    std::map<std::string, std::pair<unsigned, std::unordered_map<std::string, unsigned>>> owners;
    for (const Impl::Target& t : impl_->targets) {
        auto& kind = kinds[t.name];
        kind.first += t.samples;
        for (const auto& [address, hits] : t.hits) {
            char buffer[sizeof(SYMBOL_INFO) + 256]{};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            std::string name;
            if (SymFromAddr(process, address, &displacement, symbol)) {
                name = symbol->Name;
                // MHF_SAMPLE_LINES names functions (a part of the name) whose samples are told apart by source line.
                const char* lines = std::getenv("MHF_SAMPLE_LINES");
                IMAGEHLP_LINE64 line{};
                line.SizeOfStruct = sizeof line;
                DWORD column = 0;
                if (lines != nullptr && name.find(lines) != std::string::npos && SymGetLineFromAddr64(process, address, &column, &line)) {
                    name += " line " + std::to_string(line.LineNumber);
                }
            } else {
                HMODULE module{};
                char path[MAX_PATH]{};
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       reinterpret_cast<LPCSTR>(address), &module) &&
                    GetModuleFileNameA(module, path, MAX_PATH)) {
                    name = std::string("[") + (std::strrchr(path, '\\') ? std::strrchr(path, '\\') + 1 : path) + "]";
                } else {
                    name = "[unknown]";
                }
            }
            kind.second[name] += hits;
        }
        auto& owner = owners[t.name + ", by the program's own function underneath"];
        owner.first += t.samples;
        for (const auto& [address, hits] : t.own) {
            char buffer[sizeof(SYMBOL_INFO) + 256]{};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            owner.second[address != 0 && SymFromAddr(process, address, &displacement, symbol) ? symbol->Name : "[none]"] += hits;
        }
    }
    kinds.insert(owners.begin(), owners.end());
    for (const auto& [name, kind] : kinds) {
        std::vector<std::pair<unsigned, std::string>> sorted;
        for (const auto& [function, hits] : kind.second) sorted.emplace_back(hits, function);
        std::sort(sorted.rbegin(), sorted.rend());
        std::printf("samples of %s: %u\n", name.c_str(), kind.first);
        for (int i = 0; i < top && i < static_cast<int>(sorted.size()); ++i) {
            std::printf("  %5.1f%%  %s\n", 100.0 * sorted[static_cast<std::size_t>(i)].first / std::max(1u, kind.first),
                        sorted[static_cast<std::size_t>(i)].second.c_str());
        }
    }
    std::fflush(stdout);
    SymCleanup(process);
}

Sampler* global_sampler() {
    static std::unique_ptr<Sampler> sampler = std::getenv("MHF_SAMPLE") != nullptr ? std::make_unique<Sampler>() : nullptr;
    return sampler.get();
}

} // namespace mhf::ctr

#else

namespace mhf::ctr {
struct Sampler::Impl {};
Sampler::Sampler() = default;
Sampler::~Sampler() = default;
void Sampler::add_this_thread(const std::string&) {}
void Sampler::set_active(bool) {}
void Sampler::report(int) {}
Sampler* global_sampler() { return nullptr; }
} // namespace mhf::ctr

#endif
