// The kernel's svcs (docs/15-mh4u-plan.md, M1 and M2). Arguments come in r0 to r5 of the calling thread and results
// go back there, r0 the result code. A thread that has to wait stops being ready; scheduler.cpp wakes it and writes
// its results then. An svc not written yet stops the run and names itself.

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
constexpr std::uint32_t kOutOfRange = 0xD8E007FD;

// ControlMemory's operations and flags.
constexpr std::uint32_t kMemFree = 1;
constexpr std::uint32_t kMemCommit = 3;
constexpr std::uint32_t kMemProtect = 6;
constexpr std::uint32_t kMemLinear = 0x10000;

// QueryMemory's states.
constexpr std::uint32_t kStateFree = 0;
constexpr std::uint32_t kStateCode = 4;
constexpr std::uint32_t kStatePrivate = 5;
constexpr std::uint32_t kStateShared = 6;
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

std::int64_t join(std::uint32_t low, std::uint32_t high) {
    return static_cast<std::int64_t>(low | static_cast<std::uint64_t>(high) << 32);
}

} // namespace

void Process::handle_svc(std::uint32_t number) {
    auto& r = current_->ctx.r;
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
                if (linear_used_ + heap_used_ + static_cast<std::uint64_t>(size) > app_memory_) {
                    stop(Stop::Kind::NotImplemented, "the title asked for more memory than its mode gives");
                    return;
                }
                if (linear) {
                    address = linear_base_ + linear_used_;
                }
                memory_.map(address, size, true, linear ? "linear heap" : "heap");
                (linear ? linear_used_ : heap_used_) += size;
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
            r[4] = code ? kStateCode
                 : region->name == "linear heap" ? kStateContinuous
                 : region->name.rfind("shared", 0) == 0 ? kStateShared
                 : kStatePrivate;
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
        const auto priority = static_cast<std::int32_t>(r[0]);
        if (priority < 0 || priority > 0x3F) {
            r[0] = kOutOfRange;
            return;
        }
        Thread& t = create_thread(format("thread %u at 0x%08X", next_thread_id_, r[1]), r[1], r[2], r[3], priority);
        const std::uint32_t handle = t.handle;
        trace(format("svc CreateThread(entry 0x%08X, arg 0x%08X, stack 0x%08X, priority %d, core %d) -> 0x%X", r[1], r[2],
                     r[3], priority, static_cast<int>(r[4]), handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x09: // ExitThread
        trace("svc ExitThread: " + current_->name);
        current_->state = Thread::State::Dead;
        return;
    case 0x0A: { // SleepThread(nanoseconds); 0 yields to the threads of the same priority
        const std::int64_t nanos = join(r[0], r[1]);
        if (nanos <= 0) {
            yielded_ = true;
            const auto it = std::find_if(threads_.begin(), threads_.end(), [&](const auto& t) { return t.get() == current_; });
            std::rotate(it, it + 1, threads_.end());
        } else {
            sleep_current(ticks_ + std::max<std::uint64_t>(nanos_to_ticks(nanos), 1));
        }
        r[0] = kSuccess;
        return;
    }
    case 0x0B: { // GetThreadPriority(thread) -> priority
        const Object* o = object(r[1]);
        if (o == nullptr || o->type != Object::Type::Thread) {
            r[0] = kInvalidHandle;
            return;
        }
        r[0] = kSuccess;
        r[1] = static_cast<std::uint32_t>(o->owner->priority);
        return;
    }
    case 0x0C: { // SetThreadPriority(thread, priority)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Thread) {
            r[0] = kInvalidHandle;
            return;
        }
        trace(format("svc SetThreadPriority(%s, %u)", o->owner->name.c_str(), r[1]));
        o->owner->priority = static_cast<std::int32_t>(r[1]);
        r[0] = kSuccess;
        return;
    }
    case 0x11: // GetCurrentProcessorNumber: the application's core
        r[0] = 0;
        return;
    case 0x13: { // CreateMutex(locked) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Mutex, "mutex", r[1] != 0 ? 1 : 0);
        if (r[1] != 0) {
            handles_[handle]->owner = current_;
        }
        trace(format("svc CreateMutex(locked %u) -> 0x%X", r[1], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x14: { // ReleaseMutex(handle)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Mutex || o->owner != current_ || o->value == 0) {
            r[0] = kInvalidHandle;
            return;
        }
        if (--o->value == 0) {
            o->owner = nullptr;
        }
        wake();
        r[0] = kSuccess;
        return;
    }
    case 0x15: { // CreateSemaphore(initial, maximum) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Semaphore, format("semaphore %u/%u", r[1], r[2]), r[1]);
        handles_[handle]->limit = r[2];
        trace(format("svc CreateSemaphore(%u, %u) -> 0x%X", r[1], r[2], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x16: { // ReleaseSemaphore(handle, count) -> previous count
        Object* o = object(r[1]);
        if (o == nullptr || o->type != Object::Type::Semaphore) {
            r[0] = kInvalidHandle;
            return;
        }
        const std::uint32_t previous = o->value;
        o->value = std::min(o->value + r[2], o->limit);
        wake();
        r[0] = kSuccess;
        r[1] = previous;
        return;
    }
    case 0x17: { // CreateEvent(reset type) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Event, format("event %u", next_handle_));
        handles_[handle]->limit = r[1];
        trace(format("svc CreateEvent(reset %u) -> 0x%X", r[1], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x18: { // SignalEvent(handle)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Event) {
            r[0] = kInvalidHandle;
            return;
        }
        o->value = 1;
        wake();
        if (o->limit == Object::kPulse) {
            o->value = 0;
        }
        r[0] = kSuccess;
        return;
    }
    case 0x19: { // ClearEvent(handle)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Event) {
            r[0] = kInvalidHandle;
            return;
        }
        o->value = 0;
        r[0] = kSuccess;
        return;
    }
    case 0x1A: { // CreateTimer(reset type) -> handle
        const std::uint32_t handle = new_handle(Object::Type::Timer, format("timer %u", next_handle_));
        handles_[handle]->limit = r[1];
        timers_.push_back(handle);
        trace(format("svc CreateTimer(reset %u) -> 0x%X", r[1], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x1B: { // SetTimer(handle, interval low, initial low, initial high, interval high)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Timer) {
            r[0] = kInvalidHandle;
            return;
        }
        const std::int64_t initial = join(r[2], r[3]);
        const std::int64_t interval = join(r[1], r[4]);
        o->next_tick = ticks_ + std::max<std::uint64_t>(nanos_to_ticks(initial), 1);
        o->interval = nanos_to_ticks(interval);
        trace(format("svc SetTimer(%s, initial %lld ns, interval %lld ns)", o->name.c_str(), static_cast<long long>(initial),
                     static_cast<long long>(interval)));
        r[0] = kSuccess;
        return;
    }
    case 0x1C:   // CancelTimer(handle)
    case 0x1D: { // ClearTimer(handle)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Timer) {
            r[0] = kInvalidHandle;
            return;
        }
        if (number == 0x1C) {
            o->next_tick = 0;
        } else {
            o->value = 0;
        }
        r[0] = kSuccess;
        return;
    }
    case 0x1E: { // CreateMemoryBlock(other permission, address, size, my permission) -> handle
        const std::uint32_t handle = new_handle(Object::Type::MemoryBlock, format("memory block at 0x%08X", r[1]));
        handles_[handle]->address = r[1];
        handles_[handle]->size = r[2];
        trace(format("svc CreateMemoryBlock(0x%08X, size 0x%X) -> 0x%X", r[1], r[2], handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x1F: { // MapMemoryBlock(handle, address, my permission, other permission)
        Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::MemoryBlock) {
            r[0] = kInvalidHandle;
            return;
        }
        if (o->address != 0 && o->name.rfind("shared", 0) != 0) {
            // A block the title made from its own memory: it is already where the title put it.
            trace(format("svc MapMemoryBlock(%s at 0x%08X) on the title's own memory", o->name.c_str(), r[1]));
            r[0] = kSuccess;
            return;
        }
        // A block a service shares: where the title asks, or the next free place in the shared memory region.
        std::uint32_t address = r[1];
        if (address == 0) {
            address = shared_next_;
            shared_next_ += o->size;
        }
        try {
            memory_.map(address, o->size, true, o->name);
        } catch (const std::exception& e) {
            trace(std::string("  ") + e.what());
            r[0] = kInvalidAddress;
            return;
        }
        o->address = address;
        trace(format("svc MapMemoryBlock(%s) at 0x%08X, 0x%X bytes", o->name.c_str(), address, o->size));
        r[0] = kSuccess;
        return;
    }
    case 0x20: { // UnmapMemoryBlock(handle, address)
        Object* o = object(r[0]);
        if (o != nullptr && o->type == Object::Type::MemoryBlock && o->name.rfind("shared", 0) == 0 && o->address == r[1]) {
            memory_.unmap(r[1]);
            o->address = 0;
        }
        r[0] = kSuccess;
        return;
    }
    case 0x21: { // CreateAddressArbiter -> handle
        const std::uint32_t handle = new_handle(Object::Type::AddressArbiter, "address arbiter");
        trace(format("svc CreateAddressArbiter -> 0x%X", handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x22: { // ArbitrateAddress(arbiter, address, type, value, timeout low, timeout high)
        const std::uint32_t address = r[1];
        const std::uint32_t type = r[2];
        const auto value = static_cast<std::int32_t>(r[3]);
        same_objects_ = true;
        if (type == 0) { // signal: wake up to `value` threads waiting at the address, all when negative
            std::vector<Thread*> waiting;
            for (const auto& t : threads_) {
                if (t->state == Thread::State::Waiting && t->wait == Thread::Wait::Address && t->wait_address == address) {
                    waiting.push_back(t.get());
                }
            }
            std::stable_sort(waiting.begin(), waiting.end(), [](const Thread* a, const Thread* b) { return a->priority < b->priority; });
            for (std::size_t i = 0; i < waiting.size() && (value < 0 || i < static_cast<std::size_t>(value)); ++i) {
                ready(*waiting[i], kSuccess, 0);
            }
            r[0] = kSuccess;
            return;
        }
        // 1 and 3 wait if the word is less than the value; 2 and 4 also decrement it; 3 and 4 have a timeout.
        const auto word = static_cast<std::int32_t>(memory_.read32(address));
        r[0] = kSuccess;
        if (type > 4) {
            stop(Stop::Kind::NotImplemented, format("ArbitrateAddress type %u", type));
            return;
        }
        if (word < value) {
            if (type == 2 || type == 4) {
                memory_.write32(address, static_cast<std::uint32_t>(word - 1));
            }
            current_->state = Thread::State::Waiting;
            current_->wait = Thread::Wait::Address;
            current_->wait_address = address;
            const std::int64_t timeout = join(r[4], r[5]);
            current_->wake_tick = (type >= 3 && timeout >= 0) ? ticks_ + std::max<std::uint64_t>(nanos_to_ticks(timeout), 1) : 0;
        }
        return;
    }
    case 0x23: { // CloseHandle(handle)
        if (const Object* o = object(r[0])) {
            trace(format("svc CloseHandle(0x%X, %s)", r[0], o->name.c_str()));
        }
        r[0] = handles_.erase(r[0]) != 0 ? kSuccess : kInvalidHandle;
        return;
    }
    case 0x24:   // WaitSynchronization1(handle, -, timeout low, timeout high)
    case 0x25: { // WaitSynchronizationN(timeout low, handles, count, wait all, timeout high) -> index
        std::vector<std::uint32_t> wanted;
        std::int64_t timeout = 0;
        bool all = false;
        if (number == 0x24) {
            wanted.push_back(r[0]);
            timeout = join(r[2], r[3]);
        } else {
            for (std::uint32_t i = 0; i < r[2]; ++i) {
                wanted.push_back(memory_.read32(r[1] + i * 4));
            }
            all = r[3] != 0;
            timeout = join(r[0], r[4]);
        }
        std::vector<std::uint32_t> handles;
        for (const std::uint32_t h : wanted) {
            Object* o = object(h);
            if (o == nullptr) {
                r[0] = kInvalidHandle;
                return;
            }
            // The pseudo-handle of the current thread resolves to its real one.
            handles.push_back(h == 0xFFFF8000 ? current_->handle : h);
        }
        current_->state = Thread::State::Waiting;
        current_->wait = Thread::Wait::Objects;
        current_->wait_handles = handles;
        current_->wait_all = all;
        current_->wake_tick = timeout > 0 ? ticks_ + nanos_to_ticks(timeout) : 0;
        wake(); // satisfied at once, or it waits
        if (current_->state == Thread::State::Waiting && timeout == 0) {
            ready(*current_, kTimeout, 0);
        }
        return;
    }
    case 0x27: { // DuplicateHandle(handle) -> new handle
        const auto it = handles_.find(r[1] == 0xFFFF8000 ? current_->handle : r[1]);
        if (it == handles_.end()) {
            r[0] = kInvalidHandle;
            return;
        }
        const std::uint32_t handle = next_handle_++;
        handles_[handle] = it->second; // the same object, not a copy of it
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x28: // GetSystemTick
        r[0] = static_cast<std::uint32_t>(ticks_);
        r[1] = static_cast<std::uint32_t>(ticks_ >> 32);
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
        const std::uint32_t handle = new_handle(Object::Type::Session, name);
        trace(format("svc ConnectToPort(\"%s\") -> 0x%X", name.c_str(), handle));
        r[0] = kSuccess;
        r[1] = handle;
        return;
    }
    case 0x32: { // SendSyncRequest(session): the service answers in the thread's command buffer
        const Object* o = object(r[0]);
        if (o == nullptr || o->type != Object::Type::Session) {
            r[0] = kInvalidHandle;
            return;
        }
        ++counters_.requests;
        const Object session = *o; // the request may create handles, which can move the map's entries
        handle_request(session);
        if (!stop_) {
            r[0] = kSuccess;
        }
        return;
    }
    case 0x35: // GetProcessId(process) -> id
        r[0] = kSuccess;
        r[1] = 0x28;
        return;
    case 0x37: { // GetThreadId(thread) -> id
        const Object* o = object(r[1]);
        if (o == nullptr || o->type != Object::Type::Thread) {
            r[0] = kInvalidHandle;
            return;
        }
        r[0] = kSuccess;
        r[1] = o->owner->id;
        return;
    }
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
            } else if (name == 2) {
                value = threads_.size();
            }
            memory_.write32(r[0] + i * 8, static_cast<std::uint32_t>(value));
            memory_.write32(r[0] + i * 8 + 4, static_cast<std::uint32_t>(value >> 32));
        }
        r[0] = kSuccess;
        return;
    }
    case 0x54: // FlushProcessDataCache(process, address, size)
    case 0x93: // the instruction cache, a range and all of it: calls of custom firmware that mods make after writing code
    case 0x94:
        if (text_open_) code_.check(memory_);
        if (number == 0x54) pica_.written(to_physical(r[1]), r[2]);
        r[0] = kSuccess;
        return;
    case 0x70: { // ControlProcessMemory(process, address, 0, size, operation, permission): code runs from any page here
        constexpr std::uint32_t kProtect = 6, kWrite = 2;
        const auto region = memory_.region_at(r[1]);
        if (r[4] == kProtect && (r[5] & kWrite) != 0 && region && !region->writable) {
            memory_.protect(region->address, true);
            text_open_ = text_open_ || region->name == "text";
        }
        r[0] = kSuccess;
        return;
    }
    case 0x3C: // Break(reason)
        stop(Stop::Kind::Exit, format("the title broke (reason %u) in thread %s", r[0], current_->name.c_str()));
        return;
    case 0x3D: // OutputDebugString(text, length)
        trace("debug: " + memory_.read_string(r[0], std::min<std::uint32_t>(r[1], 256)));
        r[0] = kSuccess;
        return;
    default:
        stop(Stop::Kind::NotImplemented, format("svc 0x%02X at 0x%08X in thread %s", number, r[15], current_->name.c_str()));
        return;
    }
}

} // namespace mhf::ctr
