#include "code_library.hpp"

#include "guest_memory.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace mhf::ctr {

namespace {

void* load_library(const std::filesystem::path& path) {
#ifdef _WIN32
    return LoadLibraryW(path.wstring().c_str());
#else
    return dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void* symbol(void* handle, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), name));
#else
    return dlsym(handle, name);
#endif
}

void close_library(void* handle) {
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

template <typename T>
const T* exported(void* handle, const char* name, bool required) {
    const auto* value = static_cast<const T*>(symbol(handle, name));
    if (value == nullptr && required) {
        close_library(handle);
        throw std::runtime_error(std::string("the recompiled code does not export ") + name);
    }
    return value;
}

std::uint64_t fnv1a(const std::vector<std::uint8_t>& bytes) {
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (const std::uint8_t b : bytes) {
        hash = (hash ^ b) * 0x100000001B3ull;
    }
    return hash;
}

} // namespace

CodeLibrary::CodeLibrary(const Tables& tables) : tables_(tables) {
    if (tables_.abi < recomp::kOldestAbi || tables_.abi > recomp::kAbi) {
        throw std::runtime_error("the recompiled code speaks version " + std::to_string(tables_.abi) +
                                 " of the interface; this host speaks " + std::to_string(recomp::kOldestAbi) + " to " +
                                 std::to_string(recomp::kAbi));
    }
    mark_starts();
}

bool CodeLibrary::dropped(std::uint32_t entry) const {
    const auto* o = tables_.origins;
    if (o == nullptr) return false;
    if (o->owners[entry] != recomp::kNoOrigin) return o->stale[o->owners[entry]] != 0;
    return std::find(dropped_.begin(), dropped_.end(), entry) != dropped_.end();
}

void CodeLibrary::mark_starts() {
    if (tables_.entry_count == 0) return;
    starts_first_ = tables_.entries[0].address >> 1; // they are in the order of their addresses
    starts_count_ = (tables_.entries[tables_.entry_count - 1].address >> 1) - starts_first_ + 1;
    starts_.assign((static_cast<std::size_t>(starts_count_) + 63) / 64, 0);
    for (std::uint32_t i = 0; i < tables_.entry_count; ++i) {
        if (dropped(i)) continue;
        const std::uint32_t bit = (tables_.entries[i].address >> 1) - starts_first_;
        starts_[bit >> 6] |= std::uint64_t{1} << (bit & 63);
    }
    for (const auto& [address, code] : replaced_) {
        const std::uint32_t bit = (address >> 1) - starts_first_;
        if (bit < starts_count_) starts_[bit >> 6] |= std::uint64_t{1} << (bit & 63);
    }
}

CodeLibrary CodeLibrary::open(const std::filesystem::path& path) {
    void* handle = load_library(path);
    if (handle == nullptr) {
        throw std::runtime_error("cannot load the recompiled code: " + path.string());
    }
    Tables t;
    t.abi = *exported<std::uint32_t>(handle, "recomp_abi", true);
    const auto* generation = exported<std::uint32_t>(handle, "recomp_generation", false);
    t.generation = generation ? *generation : 0;
    t.entry_count = *exported<std::uint32_t>(handle, "recomp_entry_count", true);
    t.entries = exported<recomp::Entry>(handle, "recomp_entries", true);
    t.module_count = *exported<std::uint32_t>(handle, "recomp_module_count", true);
    t.modules = exported<recomp::Module>(handle, "recomp_modules", false);
    t.origins = t.generation >= 3 ? exported<recomp::Origins>(handle, "recomp_origins", false) : nullptr;
    try {
        CodeLibrary library{t};
        library.handle_ = handle;
        return library;
    } catch (...) {
        close_library(handle);
        throw;
    }
}

CodeLibrary::CodeLibrary(CodeLibrary&& other) noexcept
    : replaced_(std::move(other.replaced_)), starts_(std::move(other.starts_)), starts_first_(other.starts_first_),
      starts_count_(other.starts_count_), tables_(other.tables_), handle_(other.handle_), found_(std::move(other.found_)) {
    other.handle_ = nullptr;
}

CodeLibrary::~CodeLibrary() {
    if (handle_ != nullptr) {
        close_library(handle_);
    }
}

recomp::Code CodeLibrary::replace(std::uint32_t address, recomp::Code code) {
    const recomp::Code original = search(address);
    replaced_.emplace_back(address, code);
    std::fill(found_.begin(), found_.end(), Found{});
    mark_starts();
    return original;
}

recomp::Code CodeLibrary::search(std::uint32_t address) const {
    for (const auto& [at, code] : replaced_) {
        if (at == address) {
            found_[(address >> 1) & (kFoundSlots - 1)] = {address, code};
            return code;
        }
    }
    std::uint32_t low = 0;
    std::uint32_t high = tables_.entry_count;
    while (low < high) {
        const std::uint32_t middle = low + (high - low) / 2;
        const auto& entry = tables_.entries[middle];
        if (entry.address == address) {
            if (dropped(middle)) break;
            found_[(address >> 1) & (kFoundSlots - 1)] = {address, entry.code};
            return entry.code;
        }
        if (entry.address < address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    // Remembered too: the interpreter asks after every instruction it runs.
    found_[(address >> 1) & (kFoundSlots - 1)] = {address, nullptr};
    return nullptr;
}

std::uint32_t CodeLibrary::check(const GuestMemory& memory) {
    const auto* o = tables_.origins;
    if (o == nullptr) {
        return 0;
    }
    std::vector<bool> changed(o->piece_count);
    std::vector<std::uint8_t> bytes;
    for (std::uint32_t i = 0; i < o->piece_count; ++i) {
        const auto& piece = o->pieces[i];
        bytes.resize(piece.end - piece.start);
        try {
            memory.read(piece.start, bytes.data(), bytes.size());
            changed[i] = fnv1a(bytes) != piece.hash;
        } catch (const GuestFault&) {
            changed[i] = true;
        }
    }
    std::fill(found_.begin(), found_.end(), Found{});
    std::uint32_t stale = 0;
    std::unordered_set<std::uint32_t> changed_starts;
    for (std::uint32_t f = 0; f < o->count; ++f) {
        const auto& function = o->functions[f];
        bool differs = false;
        for (std::uint32_t r = function.first; r < function.first + function.count && !differs; ++r) {
            for (std::uint32_t p = o->runs[r].first; p < o->runs[r].end && !differs; ++p) {
                differs = changed[p];
            }
        }
        o->stale[f] = differs ? 1 : 0;
        if (differs) changed_starts.insert(function.start);
        o->starts[f] = differs ? recomp::kNoStart : function.start;
        stale += differs ? 1 : 0;
    }
    // The generator has code of its own for a few routines (the 64-bit divisions), whose entries name no function. That code
    // gives way when the function there changed, and so must its entry, or the two would send the thread to each other.
    dropped_.clear();
    for (std::uint32_t i = 0; i < tables_.entry_count; ++i) {
        if (o->owners[i] == recomp::kNoOrigin && changed_starts.contains(tables_.entries[i].address)) dropped_.push_back(i);
    }
    mark_starts();
    return stale;
}

} // namespace mhf::ctr
