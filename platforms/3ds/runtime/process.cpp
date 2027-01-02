#include "process.hpp"

#include "ctr_image.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kPage = GuestMemory::kPageSize;
// Every run of the code gets at least this budget: more than the longest basic block, so a run always gets somewhere.
constexpr std::int32_t kSlice = 1'000'000;
constexpr std::int32_t kMinimumSlice = 100'000;

std::uint32_t page_align(std::uint64_t size) {
    return static_cast<std::uint32_t>((size + kPage - 1) / kPage * kPage);
}

// The application's share of FCRAM for each memory mode of the ExHeader (64 MiB on a plain retail title).
std::uint32_t application_memory(std::uint8_t system_mode) {
    switch (system_mode) {
    case 2: return 96u << 20;
    case 3: return 80u << 20;
    case 4: return 72u << 20;
    case 5: return 32u << 20;
    default: return 64u << 20;
    }
}

std::string hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08X", value);
    return text;
}

} // namespace

Process::Process(CtrImage& image, CodeLibrary& code, std::filesystem::path data_dir, CtrImage* update)
    : code_(code), image_(image), update_(update),
      data_dir_(data_dir.empty() ? std::filesystem::temp_directory_path() / "mhf_3ds_data" : std::move(data_dir)) {
    // An update's executable takes the place of the game's, with its own ExHeader; the title is still the game.
    if (update != nullptr && (!update->is_update() || update->base_program_id() != image.program_id())) {
        throw std::runtime_error("the update is of another game");
    }
    CtrImage& program = update != nullptr ? *update : image;
    const auto& exh = program.exheader();
    program_id_ = image.program_id();
    image_region_ = image.product_code().empty() ? 'E' : image.product_code().back();
    app_memory_ = application_memory(exh.system_mode);
    linear_base_ = exh.kernel_version >= 0x022C ? layout::kLinearHeapNew : layout::kLinearHeapOld;

    // The executable: text and ro whole pages one after another in .code, then data; bss follows data, zeroed.
    const auto bytes = program.code();
    const std::uint64_t text_bytes = static_cast<std::uint64_t>(exh.text.pages) * kPage;
    const std::uint64_t ro_bytes = static_cast<std::uint64_t>(exh.ro.pages) * kPage;
    if (bytes.size() < text_bytes + ro_bytes + exh.data.size) {
        throw std::runtime_error("the executable is shorter than its ExHeader says");
    }
    memory_.map(exh.text.address, static_cast<std::uint32_t>(text_bytes), false, "text");
    memory_.write(exh.text.address, bytes.data(), text_bytes);
    if (exh.ro.pages != 0) {
        memory_.map(exh.ro.address, static_cast<std::uint32_t>(ro_bytes), false, "ro");
        memory_.write(exh.ro.address, bytes.data() + text_bytes, ro_bytes);
    }
    memory_.map(exh.data.address, page_align(static_cast<std::uint64_t>(exh.data.size) + exh.bss_size), true, "data");
    memory_.write(exh.data.address, bytes.data() + text_bytes + ro_bytes, exh.data.size);

    const std::uint32_t stack = page_align(std::max<std::uint32_t>(exh.stack_size, 0x4000));
    memory_.map(layout::kStackTop - stack, stack, true, "stack");

    // The configuration page: firmware 11.x, a retail unit, and this title's memory mode.
    memory_.map(layout::kConfigMemory, kPage, false, "config memory");
    memory_.write8(layout::kConfigMemory + 0x01, 0x34); // kernel version 2.52.0
    memory_.write8(layout::kConfigMemory + 0x02, 0x02);
    memory_.write32(layout::kConfigMemory + 0x10, 2);      // syscore version
    memory_.write8(layout::kConfigMemory + 0x14, 1);       // environment: production
    memory_.write8(layout::kConfigMemory + 0x15, 1);       // unit: retail
    memory_.write32(layout::kConfigMemory + 0x18, 0xF297); // CTR SDK version
    memory_.write32(layout::kConfigMemory + 0x30, exh.system_mode);
    memory_.write32(layout::kConfigMemory + 0x40, app_memory_);
    memory_.write32(layout::kConfigMemory + 0x44, 0x02C00000); // system's share on a 64 MiB title
    memory_.write32(layout::kConfigMemory + 0x48, 0x01400000); // base's share
    memory_.write8(layout::kConfigMemory + 0x61, 0x34);
    memory_.write8(layout::kConfigMemory + 0x62, 0x02);
    memory_.write32(layout::kConfigMemory + 0x64, 2);
    memory_.write32(layout::kConfigMemory + 0x68, 0xF297);

    // The shared page: a retail original 3DS. The clock and the rest arrive with the services that keep them.
    memory_.map(layout::kSharedPage, kPage, false, "shared page");
    memory_.write8(layout::kSharedPage + 0x04, 1); // running hardware: product
    memory_.write8(layout::kSharedPage + 0x05, 1); // original 3DS

    memory_.map(layout::kTlsArea, layout::kTlsPages * kPage, true, "thread local storage");
    memory_.map(layout::kVram, layout::kVramSize, true, "vram");
    memory_.map(layout::kDspRam, layout::kDspRamSize, true, "dsp memory");
    next_vblank_ = vblank_ticks_;

    host_ = {host_read8, host_read16, host_read32, host_write8, host_write16, host_write32, host_interpret, host_lookup,
             host_svc};
    handles_[0xFFFF8001] = std::make_shared<Object>(Object{Object::Type::Process, "self"}); // the current process's pseudo-handle
    // The main thread starts at the beginning of text, with its stack under shared memory.
    current_ = &create_thread("main", exh.text.address, 0, layout::kStackTop, exh.main_thread_priority);
}

Stop Process::run(std::uint64_t max_instructions, bool to_next_frame) {
    const std::uint64_t end = counters_.instructions + max_instructions;
    const std::uint64_t first_frame = frames_;
    std::uint64_t due = 0; // the next timed event, while nothing but time can wake a thread
    while (!stop_ && counters_.instructions < end && (!to_next_frame || frames_ == first_frame)) {
        // After a svc the code comes back here at every function it returns from, and titles take and leave their locks
        // (ArbitrateAddress) thousands of times a frame: neither changes an object, and only a timed event could wake
        // another thread.
        if (!same_objects_ || due == 0 || ticks_ >= due) {
            wake();
            due = next_event();
        } else if (current_->wake_tick != 0) {
            due = std::min(due, current_->wake_tick); // it waits with a timeout
        }
        same_objects_ = false;
        Thread* next = pick();
        yielded_ = false;
        if (next == nullptr) {
            // Every thread waits: time moves on to whatever happens next, or nothing ever will.
            const std::uint64_t at = next_event();
            if (at == 0) {
                stop(Stop::Kind::Deadlock, "every thread waits for ever: " + describe_waits());
                break;
            }
            counters_.idle_ticks += at - ticks_;
            ticks_ = at;
            continue;
        }
        // As the kernel does: an ldrex another thread came in the middle of is over, and its strex fails. Were it to go
        // through, two threads could hold the same lock.
        if (next != current_) next->ctx.exclusive = 0;
        current_ = next;
        recomp::Context& ctx = current_->ctx;
        const std::uint32_t pc = ctx.r[15] | ctx.thumb;
        const recomp::Code code = code_.lookup(pc);
        if (code == nullptr) {
            if (std::uint32_t& last = last_entries_[(pc >> 1) % last_entries_.size()]; last != pc) {
                interpreted_entries_.insert(pc);
                last = pc;
            }
            interpret(end);
            continue;
        }
        // Run until the next timed event at most, so a sleeping thread or a timer is not late by a whole slice.
        std::uint64_t room = std::min<std::uint64_t>(end - counters_.instructions, kSlice);
        if (due > ticks_) {
            room = std::min<std::uint64_t>(room, due - ticks_);
        }
        const auto slice = static_cast<std::int32_t>(std::max<std::uint64_t>(room, kMinimumSlice));
        slice_ = slice;
        ctx.budget = slice;
        ctx.exit = recomp::kExitNone;
        ctx.depth = 0;
        code(&ctx);
        const auto ran = static_cast<std::uint64_t>(slice - ctx.budget);
        counters_.instructions += ran;
        ticks_ += ran;
        same_objects_ = ctx.exit != recomp::kExitSvc;
        if (ctx.exit == recomp::kExitSvc && !stop_) {
            ++counters_.svcs;
            const std::array<std::uint32_t, 3> arguments = {ctx.r[0], ctx.r[1], ctx.r[2]};
            try {
                handle_svc(ctx.svc);
            } catch (const GuestFault& e) {
                stop(Stop::Kind::Fault, std::string(e.what()) + " (in svc " + hex(ctx.svc) + ")");
            }
            if (ctx.r[0] == 0xD8E007F7) {
                trace("svc " + hex(ctx.svc) + " at " + hex(ctx.r[15]) + " in thread " + current_->name + ": invalid handle, arguments " +
                      hex(arguments[0]) + " " + hex(arguments[1]) + " " + hex(arguments[2]));
            }
        }
    }
    if (stop_) {
        return *stop_;
    }
    return {Stop::Kind::Budget, "ran " + std::to_string(max_instructions) + " instructions"};
}

void Process::interpret(std::uint64_t end) {
    recomp::Context& ctx = current_->ctx;
    // A while at a time, so time and the other threads move on even if the code stays where there is none recompiled.
    const auto most = static_cast<std::uint32_t>(std::min<std::uint64_t>(10000, end - counters_.instructions));
    std::uint32_t ran = 0;
    const auto count = [&] {
        counters_.interpreted += ran;
        counters_.instructions += ran;
        ticks_ += ran;
    };
    Interpreter::Result result{};
    try {
        result = interpreter_.run(ctx, code_, most, ran);
    } catch (const GuestFault& e) {
        count();
        stop(Stop::Kind::Fault, std::string(e.what()) + " (interpreting " + hex(ctx.r[15]) + ")");
        return;
    }
    count();
    if (result == Interpreter::Result::Undefined) {
        stop(Stop::Kind::NotImplemented, "the interpreter does not know instruction " + hex(interpreter_.undefined_opcode) + " at " +
                                             hex(ctx.r[15]) + (ctx.thumb ? " (Thumb)" : "") + " in thread " + current_->name);
        return;
    }
    if (result == Interpreter::Result::Svc) {
        ++counters_.svcs;
        try {
            handle_svc(interpreter_.svc);
        } catch (const GuestFault& e) {
            stop(Stop::Kind::Fault, std::string(e.what()) + " (in svc " + hex(interpreter_.svc) + ")");
        }
    }
}

void Process::stop(Stop::Kind kind, std::string message) {
    if (!stop_) {
        if (kind == Stop::Kind::Fault) { // where from: the registers, and what looks like return addresses on the stack
            std::string line = "registers of thread " + current_->name + ":";
            for (const std::uint32_t r : current_->ctx.r) line += " " + hex(r);
            trace(line);
            line = "stack:";
            const std::uint32_t top = current_->ctx.r[13];
            for (std::uint32_t at = top; at < top + 0x400; at += 4) {
                try {
                    const std::uint32_t word = memory_.read32(at);
                    if (word > 0x100000 && word < 0xB00000 && (word & 3) == 0) line += " " + hex(word);
                } catch (const GuestFault&) {
                    break;
                }
            }
            trace(line);
        }
        stop_ = Stop{kind, std::move(message)};
    }
}

void Process::trace(const std::string& line) {
    if (on_trace) {
        on_trace(line);
    }
}

std::uint32_t Process::new_handle(Object::Type type, std::string name, std::uint32_t value) {
    const std::uint32_t handle = next_handle_++;
    Object o;
    o.type = type;
    o.name = std::move(name);
    o.value = value;
    handles_[handle] = std::make_shared<Object>(std::move(o));
    return handle;
}

std::uint32_t Process::service_event(std::uint32_t& handle, const char* name) {
    if (handle == 0) {
        handle = new_handle(Object::Type::Event, name);
    }
    // The service keeps its own handle; the title gets a new one naming the same event, as a copied handle is, so
    // closing it (as a title does with the one it had before asking again) leaves the service's event alone.
    const std::uint32_t copy = next_handle_++;
    handles_[copy] = handles_.at(handle);
    trace(std::string(name) + " event -> " + std::to_string(copy));
    return copy;
}

Process::Object* Process::object(std::uint32_t handle) {
    if (handle == 0xFFFF8000) { // the current thread's pseudo-handle
        handle = current_->handle;
    }
    const auto it = handles_.find(handle);
    return it == handles_.end() ? nullptr : it->second.get();
}

Process& Process::of(recomp::Context* ctx) { return *static_cast<Process*>(ctx->user); }

// The page tables send the code here for unmapped pages, read-only pages it writes and accesses that cross a page.
// A fault cannot stop the code where it is: it is noted, the access reads zero, and run() stops once the code returns.
std::uint8_t Process::host_read8(recomp::Context* ctx, std::uint32_t address) {
    try {
        return of(ctx).memory_.read8(address);
    } catch (const GuestFault& e) {
        of(ctx).stop(Stop::Kind::Fault, std::string(e.what()) + " (read)");
        return 0;
    }
}

std::uint16_t Process::host_read16(recomp::Context* ctx, std::uint32_t address) {
    try {
        return of(ctx).memory_.read16(address);
    } catch (const GuestFault& e) {
        of(ctx).stop(Stop::Kind::Fault, std::string(e.what()) + " (read)");
        return 0;
    }
}

std::uint32_t Process::host_read32(recomp::Context* ctx, std::uint32_t address) {
    try {
        return of(ctx).memory_.read32(address);
    } catch (const GuestFault& e) {
        of(ctx).stop(Stop::Kind::Fault, std::string(e.what()) + " (read)");
        return 0;
    }
}

void Process::host_write8(recomp::Context* ctx, std::uint32_t address, std::uint8_t value) {
    try {
        of(ctx).memory_.guest_write(address, &value, 1);
    } catch (const GuestFault& e) {
        of(ctx).stop(Stop::Kind::Fault, e.what());
    }
}

void Process::host_write16(recomp::Context* ctx, std::uint32_t address, std::uint16_t value) {
    try {
        of(ctx).memory_.guest_write(address, &value, 2);
    } catch (const GuestFault& e) {
        of(ctx).stop(Stop::Kind::Fault, e.what());
    }
}

void Process::host_write32(recomp::Context* ctx, std::uint32_t address, std::uint32_t value) {
    try {
        of(ctx).memory_.guest_write(address, &value, 4);
    } catch (const GuestFault& e) {
        of(ctx).stop(Stop::Kind::Fault, e.what());
    }
}

void Process::host_interpret(recomp::Context* ctx, std::uint32_t address, std::uint32_t opcode) {
    // One instruction the generated code left alone: run it, and send the code back to the host if it branched.
    Process& p = of(ctx);
    ++p.counters_.interpreted;
    const bool thumb = ctx->thumb != 0;
    Interpreter::Result result{};
    try {
        result = p.interpreter_.execute(*ctx, address, opcode, thumb);
    } catch (const GuestFault& e) {
        p.stop(Stop::Kind::Fault, std::string(e.what()) + " (interpreting " + hex(address) + ")");
        ctx->r[15] = address;
        ctx->exit = recomp::kExitUnwind;
        return;
    }
    if (result == Interpreter::Result::Undefined) {
        p.stop(Stop::Kind::NotImplemented, "the interpreter does not know instruction " + hex(opcode) + " at " + hex(address));
        ctx->r[15] = address;
        ctx->exit = recomp::kExitUnwind;
        return;
    }
    if (result == Interpreter::Result::Svc) {
        ctx->svc = p.interpreter_.svc;
        ctx->exit = recomp::kExitSvc;
        return;
    }
    if (ctx->r[15] != address + (thumb ? 2u : 4u) || (ctx->thumb != 0) != thumb) {
        ctx->exit = recomp::kExitUnwind;
    }
}

recomp::Code Process::host_lookup(recomp::Context* ctx, std::uint32_t address) {
    return of(ctx).code_.lookup(address);
}

void Process::host_svc(recomp::Context* ctx, std::uint32_t number) {
    // GetSystemTick and the locks nobody waits for, which titles call all the time, run in place; the others go through
    // run()'s loop, which can switch threads.
    if (number == 0x28) {
        Process& p = of(ctx);
        ++p.counters_.svcs;
        const std::uint64_t now = p.ticks_ + static_cast<std::uint64_t>(p.slice_ - ctx->budget);
        ctx->r[0] = static_cast<std::uint32_t>(now);
        ctx->r[1] = static_cast<std::uint32_t>(now >> 32);
        return;
    }
    if (number == 0x22 && of(ctx).lock_free(ctx->r[1], ctx->r[2], static_cast<std::int32_t>(ctx->r[3]))) {
        ++of(ctx).counters_.svcs;
        ctx->r[0] = 0;
        return;
    }
    ctx->svc = number;
    ctx->exit = recomp::kExitSvc;
}

// Whether an ArbitrateAddress neither wakes a thread nor makes this one wait.
bool Process::lock_free(std::uint32_t address, std::uint32_t type, std::int32_t value) const {
    if (type == 0) {
        return std::none_of(threads_.begin(), threads_.end(), [&](const auto& t) {
            return t->state == Thread::State::Waiting && t->wait == Thread::Wait::Address && t->wait_address == address;
        });
    }
    try {
        return type <= 4 && static_cast<std::int32_t>(memory_.read32(address)) >= value;
    } catch (const GuestFault&) {
        return false; // run()'s loop reports it
    }
}

} // namespace mhf::ctr
