// System services (docs/15-mh4u-plan.md, M2), reached through SendSyncRequest. A request is a command buffer in the
// calling thread's TLS: a header (command id, normal and translate parameter counts), then the parameters; the reply
// goes in the same place, its result first. A service or command not written yet stops the run and names itself.

#include "process.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace mhf::ctr {

namespace {

std::string format(const char* fmt, ...) {
    char text[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    return text;
}

constexpr std::uint32_t header(std::uint16_t id, std::uint32_t normal, std::uint32_t translate) {
    return static_cast<std::uint32_t>(id) << 16 | normal << 6 | translate;
}

// The translate descriptor that moves `count` handles to the caller.
constexpr std::uint32_t move_handles(std::uint32_t count) { return (count - 1) << 26 | 0x10; }

} // namespace

std::uint32_t Process::command(std::uint32_t index) const {
    return memory_.read32(current_->ctx.tls + layout::kIpcBuffer + index * 4);
}

void Process::reply(std::uint16_t command_id, std::initializer_list<std::uint32_t> values) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    memory_.write32(buffer, header(command_id, static_cast<std::uint32_t>(values.size()) + 1, 0));
    memory_.write32(buffer + 4, 0);
    std::uint32_t at = buffer + 8;
    for (const std::uint32_t v : values) {
        memory_.write32(at, v);
        at += 4;
    }
}

void Process::reply_with_handle(std::uint16_t command_id, std::uint32_t handle) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    memory_.write32(buffer, header(command_id, 1, 2));
    memory_.write32(buffer + 4, 0);
    memory_.write32(buffer + 8, move_handles(1));
    memory_.write32(buffer + 12, handle);
}

void Process::reply_error(std::uint16_t command_id, std::uint32_t result) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    memory_.write32(buffer, header(command_id, 1, 0));
    memory_.write32(buffer + 4, result);
}

void Process::handle_request(const Object& session) {
    const std::uint32_t head = command(0);
    const auto id = static_cast<std::uint16_t>(head >> 16);
    const std::string& name = session.name;

    if (name.rfind("APT:", 0) == 0 && handle_apt(id)) {
        return;
    }
    if ((name.rfind("fs:", 0) == 0 || name.rfind("fs file", 0) == 0 || name.rfind("fs directory", 0) == 0) &&
        handle_fs(session, id)) {
        return;
    }
    if (name == "ir:USER" && handle_ir(id)) {
        return;
    }
    if (name == "nwm::UDS" && handle_uds(id)) {
        return;
    }
    if (name == "y2r:u" && handle_y2r(id)) {
        return;
    }
    if (name == "dsp::DSP" && handle_dsp(id)) {
        return;
    }
    if (name == "gsp::Gpu" && handle_gsp(id)) {
        return;
    }
    if (handle_system(name, id)) {
        return;
    }
    if (name == "err:f" && id == 0x0001) { // ThrowFatalError(type and revision, result, address, ...): the title gives up
        stop(Stop::Kind::ServiceCall, format("the game stopped on a fatal error: result 0x%08X at 0x%08X (err:f, type %u)", command(2),
                                             command(3), command(1) & 0xFF));
        return;
    }
    if (name == "srv:") {
        switch (id) {
        case 0x0001: // RegisterClient
            trace("srv:RegisterClient");
            reply(id, {});
            return;
        case 0x0002: { // EnableNotification -> a semaphore the caller waits on for notifications
            const std::uint32_t semaphore = new_handle(Object::Type::Semaphore, "srv: notifications");
            trace(format("srv:EnableNotification -> 0x%X", semaphore));
            reply_with_handle(id, semaphore);
            return;
        }
        case 0x0005: { // GetServiceHandle(name[8], length, flags) -> session
            char text[9] = {};
            const std::uint32_t words[2] = {command(1), command(2)};
            std::memcpy(text, words, 8);
            const std::string service(text, std::min<std::uint32_t>(command(3), 8));
            const std::uint32_t handle = new_handle(Object::Type::Session, service);
            trace(format("srv:GetServiceHandle(\"%s\") -> 0x%X", service.c_str(), handle));
            reply_with_handle(id, handle);
            return;
        }
        case 0x0009: // Subscribe(notification)
        case 0x000A: // Unsubscribe(notification)
            trace(format("srv:%s(0x%X)", id == 9 ? "Subscribe" : "Unsubscribe", command(1)));
            reply(id, {});
            return;
        case 0x000C: // PublishToSubscriber(notification, flags): nobody else is listening
            trace(format("srv:PublishToSubscriber(0x%X)", command(1)));
            reply(id, {});
            return;
        default:
            break;
        }
    }

    std::string params;
    const std::uint32_t count = ((head >> 6) & 0x3F) + (head & 0x3F);
    for (std::uint32_t i = 1; i <= std::min<std::uint32_t>(count, 8); ++i) {
        params += format(" 0x%08X", command(i));
    }
    stop(Stop::Kind::ServiceCall, format("service %s command 0x%04X (header 0x%08X):%s", name.c_str(), id, head,
                                         params.c_str()));
}

} // namespace mhf::ctr

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kAptApplication = 0x300; // the running title's applet id
constexpr std::uint32_t kAptSignalWakeup = 1;     // the parameter that starts an application
constexpr std::uint32_t kAptSignalRequest = 2, kAptSignalResponse = 3, kAptSignalMessage = 5;
constexpr std::uint32_t kAptKeyboard = 0x401;     // the software keyboard, the one library applet there is (keyboard.cpp)
constexpr std::uint32_t kAptNoParameter = 0xC8A0CFFC;

// The translate descriptor that copies `count` handles to the caller, and the one for a static buffer.
constexpr std::uint32_t copy_handles(std::uint32_t count) { return (count - 1) << 26; }
constexpr std::uint32_t static_buffer(std::uint32_t size, std::uint32_t id) { return size << 14 | id << 10 | 0x2; }

} // namespace

// APT, the applet manager: the lock every applet shares, the events that bring notifications and parameters, and the
// Wakeup parameter that starts the application. The one other applet is the software keyboard (keyboard.cpp).
bool Process::handle_apt(std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    switch (id) {
    case 0x0001: { // GetLockHandle(flags) -> attributes, power state, lock
        if (apt_lock_ == 0) {
            apt_lock_ = new_handle(Object::Type::Mutex, "APT lock");
        }
        const std::uint32_t attributes = command(1);
        memory_.write32(buffer, header(id, 3, 2));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, attributes);
        memory_.write32(buffer + 12, 0); // the power button is not pressed
        memory_.write32(buffer + 16, copy_handles(1));
        memory_.write32(buffer + 20, apt_lock_);
        trace(format("APT:GetLockHandle -> 0x%X", apt_lock_));
        return true;
    }
    case 0x0002: { // Initialize(app id, attributes) -> notification and parameter events
        apt_notification_ = new_handle(Object::Type::Event, "APT notification");
        apt_parameter_event_ = new_handle(Object::Type::Event, "APT parameter");
        // The application starts by receiving Wakeup: it waits for the parameter event, then reads the parameter.
        apt_parameter_ = AptParameter{0, kAptSignalWakeup};
        handles_[apt_parameter_event_]->value = 1;
        memory_.write32(buffer, header(id, 1, 3));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, copy_handles(2));
        memory_.write32(buffer + 12, apt_notification_);
        memory_.write32(buffer + 16, apt_parameter_event_);
        trace(format("APT:Initialize(app 0x%X) -> 0x%X 0x%X", command(1), apt_notification_, apt_parameter_event_));
        return true;
    }
    case 0x0003: // Enable(attributes)
    case 0x0004: // Finalize(app id)
        trace(format("APT:%s", id == 3 ? "Enable" : "Finalize"));
        reply(id, {});
        return true;
    case 0x0005: // GetAppletManInfo -> active position, requested, home menu and active applet ids
        reply(id, {0, 0, 0x101, kAptApplication});
        return true;
    case 0x0006: // GetAppletInfo(app id) -> title id, media type, registered, loaded, attributes
        reply(id, {static_cast<std::uint32_t>(program_id_), static_cast<std::uint32_t>(program_id_ >> 32), 0, 1, 1, 0});
        return true;
    case 0x0009: // IsRegistered(app id): there are no library applets
        reply(id, {command(1) == 0x400 ? 0u : 1u});
        return true;
    case 0x000B: // InquireNotification -> none
        reply(id, {0});
        return true;
    case 0x000D:   // ReceiveParameter(app id, size) -> sender, signal, size, handle, buffer
    case 0x000E: { // GlanceParameter: the same, and the parameter stays
        if (!apt_parameter_) {
            reply_error(id, kAptNoParameter);
            return true;
        }
        AptParameter p = *apt_parameter_;
        if (id == 0x000D) {
            apt_parameter_.reset();
        }
        const std::uint32_t receive = memory_.read32(current_->ctx.tls + 0x180 + 4); // the caller's static buffer 0
        memory_.write32(buffer, header(id, 4, 4));
        memory_.write32(buffer + 4, 0);
        memory_.write32(buffer + 8, p.sender);
        memory_.write32(buffer + 12, p.signal);
        p.data.resize(std::min<std::size_t>(p.data.size(), command(2)));
        if (!p.data.empty()) memory_.write(receive, p.data.data(), p.data.size());
        memory_.write32(buffer + 16, static_cast<std::uint32_t>(p.data.size()));
        memory_.write32(buffer + 20, move_handles(1));
        // A handle of its own each time: the title closes the one it glanced at.
        memory_.write32(buffer + 24, p.block_size != 0 ? service_block("shared capture", p.block_size) : 0);
        memory_.write32(buffer + 28, static_buffer(static_cast<std::uint32_t>(p.data.size()), 0));
        memory_.write32(buffer + 32, receive);
        trace(format("APT:%sParameter -> signal %u", id == 0x000D ? "Receive" : "Glance", p.signal));
        return true;
    }
    case 0x000C: { // SendParameter(sender, receiver, signal, size, object, data) -> sent
        const std::uint32_t receiver = command(2), signal = command(3), size = command(4), data = command(8); // the reply takes their place
        trace(format("APT:SendParameter(to 0x%X, signal %u, 0x%X bytes)", receiver, signal, size));
        reply(id, {1});
        if (receiver != kAptKeyboard) return true;
        if (signal == kAptSignalRequest) { // the block where the title puts its last pictures: room for them all
            const std::uint32_t wanted = size >= 4 ? memory_.read32(data) : 0;
            apt_send({kAptKeyboard, kAptSignalResponse, {}, std::max(wanted, 0x100000u)});
        } else if (signal == kAptSignalMessage) {
            std::vector<std::uint8_t> config(std::min<std::uint32_t>(size, 0x400));
            memory_.read(data, config.data(), config.size());
            keyboard_checked(config);
        }
        return true;
    }
    case 0x001E: { // StartLibraryApplet(app id, size, object, data)
        trace(format("APT:StartLibraryApplet(0x%X, 0x%X bytes)", command(1), command(2)));
        if (command(1) != kAptKeyboard) return false;
        keyboard_config_.assign(0x400, 0);
        memory_.read(command(6), keyboard_config_.data(), std::min<std::uint32_t>(command(2), 0x400));
        const Object* shared = object(command(4));
        keyboard_text_ = shared != nullptr ? shared->address : 0;
        reply(id, {});
        open_keyboard();
        return true;
    }
    case 0x0016: // PreloadLibraryApplet(app id)
    case 0x0018: // PrepareToStartLibraryApplet(app id)
    case 0x003B: // CancelLibraryApplet(to exit)
    case 0x003C: // SendDspSleep(sender, object)
    case 0x003D: // SendDspWakeUp(sender, object)
    case 0x003E: // ReplySleepQuery(app id, answer)
    case 0x003F: // ReceiveSleepQuery's end
    case 0x0040: // SendCaptureBufferInfo(size, data): the picture a library applet would show behind it
        trace(format("APT:command 0x%04X(0x%X, 0x%X)", id, command(1), command(2)));
        reply(id, {});
        return true;
    case 0x000F: // CancelParameter -> cancelled
        apt_parameter_.reset();
        reply(id, {1});
        return true;
    case 0x0043: // NotifyToWait(app id)
        reply(id, {});
        return true;
    case 0x004B: // AppletUtility -> one output word
        reply(id, {0});
        return true;
    case 0x004F: // SetAppCpuTimeLimit
    case 0x0055: // SetScreenCapPostPermission
        trace(format("APT:command 0x%04X(%u, %u)", id, command(1), command(2)));
        reply(id, {});
        return true;
    case 0x0050: // GetAppCpuTimeLimit
    case 0x0056: // GetScreenCapPostPermission
        reply(id, {0});
        return true;
    case 0x0101: // CheckNew3DSApp
    case 0x0102: // CheckNew3DS: an original 3DS
        reply(id, {0});
        return true;
    default:
        return false;
    }
}

} // namespace mhf::ctr
