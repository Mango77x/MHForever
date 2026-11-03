// The kernel's svcs (docs/15-mh4u-plan.md, M1): what a title calls before its first request to a system service.
// One thread runs; anything that would need another, or a service, stops the run with a message saying so.

#include "process.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kSuccess = 0;
constexpr std::uint32_t kInvalidHandle = 0xD8E007F7;
constexpr std::uint32_t kInvalidAddress = 0xE0E01BF5;
constexpr std::uint32_t kTimeout = 0x09401BFE;

// ControlMemory's operations and flags.
constexpr std::uint32_t kMemFree = 1;
constexpr std::uint32_t kMemCommit = 3;
constexpr std::uint32_t kMemProtect = 6;
constexpr std::uint32_t kMemLinear = 0x10000;

// QueryMemory's states.
constexpr std::uint32_t kStateFree = 0;
constexpr std::uint32_t kStateCode = 4;
constexpr std::uint32_t kStatePrivate = 5;
constexpr std::uint32_t kStateContinuous = 7;

// GetResourceLimitLimitValues' limits, by resource type: priority, commit (filled in), threads, events, mutexes,
// semaphores, timers, shared memory blocks, address arbiters, CPU time.
constexpr std::uint64_t kLimits[10] = {0x18, 0, 32, 32, 32, 8, 8, 16, 2, 0};

std::string format(const char* fmt, ...) {
    char text[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    return text;
}

} // namespace

void Process::handle_svc(std::uint32_t number) {
    auto& r = ctx_.r;
    switch (number) {
    case 0x01: { // ControlMemory(operation, addr0, addr1, size, permissions) -> address
        const std::uint32_t op = r[0];
        const std::uint32_t size = r[3];
        const bool linear = (op & kMemLinear) != 0;
        std::uint32_t address = r[1];
        std::uint32_t result = kSuccess;
        try {
            switch (op & 0xFF) {
            case kMemCommit:
                if (linear) {
                    address = linear_base_ + linear_used_;
                    linear_used_ += size;
                } else {
                    heap_used_ += size;
                }
                if (linear_used_ + heap_used_ > app_memory_) {
                    stop(Stop::Kind::NotImplemented, "the title asked for more memory than its mode gives");
                    return;
                }
                memory_.map(address, size, true, linear ? "linear heap" : "heap");
                break;
            case kMemFree:
                memory_.unmap(address);
                (linear ? linear_used_ : heap_used_) -= size;
                break;
            case kMemProtect:
                memory_.protect(address, (r[4] & 2) != 0);
                break;
            default:
                stop(Stop::Kind::NotImplemented, format("ControlMemory operation 0x%X", op));
                return;
            }
        } catch (const std::exception& e) {
            result = kInvalidAddress;
            trace(std::string("  ") + e.what());
        }
        trace(format("svc ControlMemory(op 0x%X, 0x%08X, size 0x%X, perm %u) -> 0x%08X at 0x%08X", op, r[1], size, r[4],
                     result, address));
        r[0] = result;
        r[1] = address;
        return;
    }
    case 0x02: { // QueryMemory(address) -> base, size, permission, state, page flags
        const std::uint32_t address = r[2];
        const auto region = memory_.region_at(address);
        if (region) {
            const bool code = region->name == "text" || region->name == "ro";
            r[1] = region->address;
            r[2] = region->size;
            r[3] = region->writable ? 3 : (region->name == "text" ? 5 : 1);
            r[4] = code ? kStateCode : region->name == "linear heap" ? kStateContinuous : kStatePrivate;
        } else {
            // The free run of pages around the address, up to the next region.
            std::uint32_t start = 0;
            std::uint32_t end = 0xFFFFF000;
            for (const auto& reg : memory_.regions()) {
                if (reg.address + reg.size <= address) {
                    start = std::max(start, reg.address + reg.size);
                } else if (reg.address > address) {
                    end = std::min(end, reg.address);
                }
            }
            r[1] = start;
            r[2] = end - start;
            r[3] = 0;
            r[4] = kStateFree;
        }
        r[5] = 0;
        trace(format("svc QueryMemory(0x%08X) -> 0x%08X size 0x%X perm %u state %u", address, r[1], r[2], r[3], r[4]));
        r[0] = kSuccess;
        return;
    }
    case 0x03: // ExitProcess
        stop(Stop::Kind::Exit, "the title exited");
        return;
    case 0x08: { // CreateThread(priority, entry, argument, stack top, processor) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Thread, format("thread at 0x%08X", r[1]));
        trace(format("svc CreateThread(entry 0x%08X, arg 0x%08X, stack 0x%08X, priority %d, core %d) -> 0x%X (not run: "
                     "one thread for now)", r[1], r[2], r[3], static_cast<int>(r[0]), static_cast<int>(r[4]), handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x0A: // SleepThread(nanoseconds)
        trace(format("svc SleepThread(%llu ns)", static_cast<unsigned long long>(r[0] | static_cast<std::uint64_t>(r[1]) << 32)));
        r[0] = kSuccess;
        return;
    case 0x0B: // GetThreadPriority(thread) -> priority
        r[0] = kSuccess;
        r[1] = 0x30;
        return;
    case 0x0C: // SetThreadPriority(thread, priority)
        trace(format("svc SetThreadPriority(0x%X, %u)", r[0], r[1]));
        r[0] = kSuccess;
        return;
    case 0x13: { // CreateMutex(locked) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Mutex, "mutex", r[1]);
        trace(format("svc CreateMutex(locked %u) -> 0x%X", r[1], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x14: // ReleaseMutex(handle)
        r[0] = object(r[0]) ? kSuccess : kInvalidHandle;
        return;
    case 0x15: { // CreateSemaphore(initial, maximum) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Semaphore, format("semaphore, max %u", r[2]), r[1]);
        trace(format("svc CreateSemaphore(%u, %u) -> 0x%X", r[1], r[2], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x16: { // ReleaseSemaphore(handle, count) -> previous count
        auto it = handles_.find(r[1]);
        if (it == handles_.end()) {
            r[0] = kInvalidHandle;
            return;
        }
        const std::uint32_t previous = it->second.value;
        it->second.value += r[2];
        r[0] = kSuccess;
        r[1] = previous;
        return;
    }
    case 0x17: { // CreateEvent(reset type) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Event, format("event, reset %u", r[1]));
        trace(format("svc CreateEvent(%u) -> 0x%X", r[1], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x18: // SignalEvent(handle)
    case 0x19: { // ClearEvent(handle)
        auto it = handles_.find(r[0]);
        if (it == handles_.end()) {
            r[0] = kInvalidHandle;
            return;
        }
        it->second.value = number == 0x18 ? 1 : 0;
        r[0] = kSuccess;
        return;
    }
    case 0x1A: { // CreateTimer(reset type) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Timer, "timer");
        trace(format("svc CreateTimer(%u) -> 0x%X", r[1], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x21: { // CreateAddressArbiter -> handle
        const std::uint32_t handle = new_handle(Object::Type::AddressArbiter, "address arbiter");
        trace(format("svc CreateAddressArbiter -> 0x%X", handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x22: { // ArbitrateAddress(arbiter, address, type, value, timeout)
        const std::uint32_t type = r[2];
        if (type == 0) { // signal: nobody else is waiting
            r[0] = kSuccess;
            return;
        }
        // Wait if the word is less than the value: with one thread, a wait that would block blocks for ever.
        const auto word = static_cast<std::int32_t>(memory_.read32(r[1]));
        if (word < static_cast<std::int32_t>(r[3])) {
            stop(Stop::Kind::NotImplemented, format("ArbitrateAddress waits at 0x%08X (%d < %d): needs another thread",
                                                    r[1], word, static_cast<int>(r[3])));
            return;
        }
        r[0] = kSuccess;
        return;
    }
    case 0x23: // CloseHandle(handle)
        r[0] = handles_.erase(r[0]) != 0 ? kSuccess : kInvalidHandle;
        return;
    case 0x24: { // WaitSynchronization1(handle, timeout)
        const Object* o = object(r[0]);
        if (o == nullptr) {
            r[0] = kInvalidHandle;
            return;
        }
        const bool ready = (o->type == Object::Type::Mutex && o->value == 0) ||
                           (o->type != Object::Type::Mutex && o->value != 0) || o->type == Object::Type::Thread;
        const auto timeout = static_cast<std::int64_t>(r[2] | static_cast<std::uint64_t>(r[3]) << 32);
        trace(format("svc WaitSynchronization1(0x%X %s, timeout %lld) -> %s", r[0], o->name.c_str(),
                     static_cast<long long>(timeout), ready ? "ready" : timeout == 0 ? "timeout" : "blocks"));
        if (!ready && timeout != 0) {
            stop(Stop::Kind::NotImplemented, "the main thread waits for " + o->name + ": needs another thread");
            return;
        }
        r[0] = ready ? kSuccess : kTimeout;
        return;
    }
    case 0x27: { // DuplicateHandle(handle) -> new handle
        const Object* o = object(r[1]);
        if (o == nullptr) {
            r[0] = kInvalidHandle;
            return;
        }
        const Object copy = *o;
        r[1] = new_handle(copy.type, copy.name, copy.value);
        r[0] = kSuccess;
        return;
    }
    case 0x28: // GetSystemTick: the ARM11 runs at 268 MHz; one instruction counts as one cycle here
        r[0] = static_cast<std::uint32_t>(counters_.instructions);
        r[1] = static_cast<std::uint32_t>(counters_.instructions >> 32);
        return;
    case 0x2B: { // GetProcessInfo(process, type) -> 64-bit value
        std::int64_t value = 0;
        switch (r[2]) {
        case 0: // memory the process uses
            value = static_cast<std::int64_t>(heap_used_) + linear_used_;
            break;
        case 20: // what turns a physical address into the linear heap's virtual one: FCRAM starts at 0x20000000
            value = 0x20000000ll - static_cast<std::int64_t>(linear_base_);
            break;
        default:
            stop(Stop::Kind::NotImplemented, format("GetProcessInfo type %u", r[2]));
            return;
        }
        trace(format("svc GetProcessInfo(type %u) -> %lld", r[2], static_cast<long long>(value)));
        r[0] = kSuccess;
        r[1] = static_cast<std::uint32_t>(value);
        r[2] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(value) >> 32);
        return;
    }
    case 0x2D: { // ConnectToPort(name) -> session
        const std::string name = memory_.read_string(r[1], 12);
        const std::uint32_t handle = new_handle(Object::Type::Session, "port " + name);
        trace(format("svc ConnectToPort(\"%s\") -> 0x%X", name.c_str(), handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x32: { // SendSyncRequest(session): the first request to a system service ends M1's run
        const Object* o = object(r[0]);
        const std::uint32_t buffer = ctx_.tls + layout::kIpcBuffer;
        const std::uint32_t header = memory_.read32(buffer);
        stop(Stop::Kind::ServiceCall,
             format("first service request: %s, command 0x%04X (header 0x%08X)", o ? o->name.c_str() : "unknown handle",
                    header >> 16, header));
        return;
    }
    case 0x35: // GetProcessId(process) -> id
        r[0] = kSuccess;
        r[1] = 0x28;
        return;
    case 0x37: // GetThreadId(thread) -> id
        r[0] = kSuccess;
        r[1] = r[1] == 0xFFFF8000 ? main_thread_ : r[1];
        return;
    case 0x38: { // GetResourceLimit(process) -> handle
        const std::uint32_t handle = new_handle(Object::Type::ResourceLimit, "resource limit");
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x39:   // GetResourceLimitLimitValues(values, limit, names, count)
    case 0x3A: { // GetResourceLimitCurrentValues(values, limit, names, count)
        for (std::uint32_t i = 0; i < r[3]; ++i) {
            const std::uint32_t name = memory_.read32(r[2] + i * 4);
            std::uint64_t value = 0;
            if (number == 0x39) {
                value = name == 1 ? app_memory_ : name < 10 ? kLimits[name] : 0;
            } else if (name == 1) {
                value = static_cast<std::uint64_t>(heap_used_) + linear_used_;
            }
            memory_.write32(r[0] + i * 8, static_cast<std::uint32_t>(value));
            memory_.write32(r[0] + i * 8 + 4, static_cast<std::uint32_t>(value >> 32));
        }
        r[0] = kSuccess;
        return;
    }
    case 0x3C: // Break(reason)
        stop(Stop::Kind::Exit, format("the title broke (reason %u)", r[0]));
        return;
    case 0x3D: // OutputDebugString(text, length)
        trace("debug: " + memory_.read_string(r[0], std::min<std::uint32_t>(r[1], 256)));
        r[0] = kSuccess;
        return;
    default:
        stop(Stop::Kind::NotImplemented, format("svc 0x%02X at 0x%08X", number, r[15]));
        return;
    }
}

} // namespace mhf::ctr
