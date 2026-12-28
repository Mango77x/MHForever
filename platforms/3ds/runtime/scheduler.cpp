// Threads and waits (docs/15-mh4u-plan.md, M2). The 3DS kernel runs an application's threads on one core by strict
// priority (0 highest): a thread runs until it waits, sleeps, yields, or a higher-priority thread becomes ready. Time
// is virtual: it advances with the instructions run, and jumps ahead when every thread waits for a timed event.

#include "process.hpp"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kTimeout = 0x09401BFE;
constexpr std::uint32_t kInitialFpscr = 0x03C00000; // default NaN and flush to zero, as the kernel starts a thread

} // namespace

std::uint64_t Process::nanos_to_ticks(std::int64_t nanos) {
    const auto n = static_cast<std::uint64_t>(std::max<std::int64_t>(nanos, 0));
    return n / 1'000'000'000 * kTicksPerSecond + n % 1'000'000'000 * kTicksPerSecond / 1'000'000'000;
}

Process::Thread& Process::create_thread(std::string name, std::uint32_t entry, std::uint32_t argument,
                                        std::uint32_t stack_top, std::int32_t priority) {
    // Threads that ended make room: a title can start one after another all along. One a handle still names stays, for whoever
    // asks how it ended, but its thread-local storage goes to the next.
    std::erase_if(threads_, [&](const auto& t) {
        return t->state == Thread::State::Dead && t.get() != current_ &&
               std::none_of(handles_.begin(), handles_.end(), [&](const auto& h) { return h.second->owner == t.get(); });
    });
    std::uint32_t slot = 0;
    while (std::any_of(threads_.begin(), threads_.end(), [&](const auto& t) {
        return t->state != Thread::State::Dead && t->ctx.tls == layout::kTlsArea + slot * layout::kTlsSize;
    })) {
        ++slot;
    }
    if (slot >= layout::kTlsPages * (GuestMemory::kPageSize / layout::kTlsSize)) {
        throw std::runtime_error("too many threads for the TLS area");
    }
    auto t = std::make_unique<Thread>();
    t->id = next_thread_id_++;
    t->name = std::move(name);
    t->priority = priority;
    t->fpscr = kInitialFpscr;
    auto& c = t->ctx;
    c.r[0] = argument;
    c.r[13] = stack_top & ~7u;
    c.r[15] = entry & ~1u;
    c.thumb = static_cast<std::uint8_t>(entry & 1);
    c.tls = layout::kTlsArea + slot * layout::kTlsSize;
    for (std::uint32_t at = 0; at < layout::kTlsSize; at += 4) {
        memory_.write32(c.tls + at, 0);
    }
    c.read_pages = memory_.read_pages();
    c.write_pages = memory_.write_pages();
    c.vfp = t->vfp.data();
    c.fpscr = &t->fpscr;
    c.host = &host_;
    c.user = this;
    Thread& thread = *t;
    threads_.push_back(std::move(t));
    thread.handle = new_handle(Object::Type::Thread, thread.name);
    handles_[thread.handle]->owner = &thread;
    return thread;
}

Process::Thread* Process::pick() const {
    Thread* best = nullptr;
    for (const auto& t : threads_) {
        if (t->state == Thread::State::Ready && (best == nullptr || t->priority < best->priority)) {
            best = t.get();
        }
    }
    // A thread keeps the core against others of its priority until it waits or yields.
    if (best != nullptr && !yielded_ && current_ != nullptr && current_->state == Thread::State::Ready &&
        current_->priority == best->priority) {
        return current_;
    }
    return best;
}

bool Process::signaled(const Object& o, const Thread& t) const {
    switch (o.type) {
    case Object::Type::Event:
    case Object::Type::Timer: return o.value != 0;
    case Object::Type::Semaphore: return o.value > 0;
    case Object::Type::Mutex: return o.value == 0 || o.owner == &t;
    case Object::Type::Thread: return o.owner != nullptr && o.owner->state == Thread::State::Dead;
    default: return false;
    }
}

void Process::acquire(Object& o, Thread& t) {
    switch (o.type) {
    case Object::Type::Event:
    case Object::Type::Timer:
        if (o.limit == Object::kOneShot) {
            o.value = 0;
        }
        break;
    case Object::Type::Semaphore: --o.value; break;
    case Object::Type::Mutex:
        ++o.value;
        o.owner = &t;
        break;
    default: break;
    }
}

void Process::ready(Thread& t, std::uint32_t result, std::uint32_t index) {
    if (t.wait == Thread::Wait::Objects) {
        t.ctx.r[1] = index;
    }
    t.ctx.r[0] = result;
    t.state = Thread::State::Ready;
    t.wait = Thread::Wait::None;
    t.wait_handles.clear();
    t.wake_tick = 0;
}

void Process::sleep_current(std::uint64_t wake_tick) {
    current_->state = Thread::State::Waiting;
    current_->wait = Thread::Wait::Sleep;
    current_->wake_tick = wake_tick;
}

void Process::wake() {
    while (ticks_ >= next_vblank_) {
        next_vblank_ += vblank_ticks_;
        vblank();
    }
    ir_report();
    while (dsp_running_ && ticks_ >= next_audio_frame_) {
        next_audio_frame_ += kTicksPerSecond * 160 / 32728; // an audio frame: 160 samples at 32728 Hz
        dsp_frame();
    }
    // Scratch kept from call to call: this runs between any two slices of every thread.
    static thread_local std::vector<Object*> pulsed;
    static thread_local std::vector<Object*> objects;
    pulsed.clear();
    for (const std::uint32_t handle : timers_) {
        const auto it = handles_.find(handle);
        if (it == handles_.end()) {
            continue;
        }
        Object& o = *it->second;
        if (o.next_tick != 0 && o.next_tick <= ticks_) {
            o.value = 1;
            o.next_tick = o.interval != 0 ? o.next_tick + o.interval : 0;
            if (o.limit == Object::kPulse) {
                pulsed.push_back(&o);
            }
        }
    }
    static thread_local std::vector<Thread*> waiting;
    waiting.clear();
    for (const auto& t : threads_) {
        if (t->state == Thread::State::Waiting) {
            waiting.push_back(t.get());
        }
    }
    std::stable_sort(waiting.begin(), waiting.end(), [](const Thread* a, const Thread* b) { return a->priority < b->priority; });
    for (Thread* t : waiting) {
        if (t->wait == Thread::Wait::Objects) {
            objects.clear();
            for (const std::uint32_t h : t->wait_handles) {
                const auto it = handles_.find(h);
                objects.push_back(it == handles_.end() ? nullptr : it->second.get());
            }
            if (t->wait_all) {
                if (std::all_of(objects.begin(), objects.end(), [&](Object* o) { return o && signaled(*o, *t); })) {
                    for (Object* o : objects) {
                        acquire(*o, *t);
                    }
                    ready(*t, 0, 0);
                    continue;
                }
            } else {
                const auto it = std::find_if(objects.begin(), objects.end(), [&](Object* o) { return o && signaled(*o, *t); });
                if (it != objects.end()) {
                    acquire(**it, *t);
                    ready(*t, 0, static_cast<std::uint32_t>(it - objects.begin()));
                    continue;
                }
            }
        }
        if (t->wake_tick != 0 && t->wake_tick <= ticks_) {
            ready(*t, t->wait == Thread::Wait::Sleep ? 0 : kTimeout, 0);
        }
    }
    for (Object* o : pulsed) {
        o->value = 0;
    }
}

std::uint64_t Process::next_event() const {
    std::uint64_t at = 0;
    const auto consider = [&](std::uint64_t tick) {
        if (tick != 0 && (at == 0 || tick < at)) {
            at = tick;
        }
    };
    // The screens refresh whether anyone waits for it or not; with nothing else to come, a run where every thread
    // waits for ever would otherwise look like one that waits for the next frame.
    if (gsp_block_ != 0 || hid_block_ != 0) {
        consider(next_vblank_);
    }
    if (dsp_running_) {
        consider(next_audio_frame_);
    }
    if (ir_.connected && ir_.period != 0) {
        consider(ir_.next_report);
    }
    for (const auto& t : threads_) {
        if (t->state == Thread::State::Waiting) {
            consider(t->wake_tick);
        }
    }
    for (const std::uint32_t handle : timers_) {
        const auto it = handles_.find(handle);
        if (it != handles_.end()) {
            consider(it->second->next_tick);
        }
    }
    return at;
}

std::string Process::describe_waits() const {
    std::string out;
    for (const auto& t : threads_) {
        if (!out.empty()) {
            out += "; ";
        }
        out += t->name + " ";
        if (t->state == Thread::State::Dead) {
            out += "ended";
            continue;
        }
        switch (t->wait) {
        case Thread::Wait::Objects: {
            out += t->wait_all ? "waits for all of" : "waits for";
            for (const std::uint32_t h : t->wait_handles) {
                const auto it = handles_.find(h);
                char text[24];
                std::snprintf(text, sizeof text, " 0x%X", h);
                out += text;
                if (it != handles_.end()) {
                    out += " (" + it->second->name + ")";
                }
            }
            break;
        }
        case Thread::Wait::Address: {
            char text[48];
            std::snprintf(text, sizeof text, "waits at address 0x%08X", t->wait_address);
            out += text;
            break;
        }
        case Thread::Wait::Sleep: out += "sleeps"; break;
        case Thread::Wait::None: out += "is ready"; break;
        }
    }
    return out;
}

} // namespace mhf::ctr
