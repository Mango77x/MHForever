// The smaller system services a title asks for as it starts (docs/15-mh4u-plan.md, M2): input (hid), the console's
// configuration (cfg), power (ptm), the network daemons (ndm), titles and add-on content (am, nim) and friends (frd).
// They describe an original 3DS, offline, in Europe or the Americas as the title's region says.

#include "process.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cstdio>
#include <vector>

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

constexpr std::uint32_t copy_handles(std::uint32_t count) { return (count - 1) << 26; }

constexpr std::uint32_t kNotConnected = 0xC8809C0C; // a network service with no network

// The console's regions as cfg names them.
constexpr std::uint32_t kRegionJapan = 0;
constexpr std::uint32_t kRegionUsa = 1;
constexpr std::uint32_t kRegionEurope = 2;
constexpr std::uint8_t kLanguageJapanese = 0;
constexpr std::uint8_t kLanguageEnglish = 1;

} // namespace

std::uint32_t Process::service_block(const std::string& name, std::uint32_t size) {
    const std::uint32_t handle = new_handle(Object::Type::MemoryBlock, name);
    handles_[handle]->size = (size + GuestMemory::kPageSize - 1) / GuestMemory::kPageSize * GuestMemory::kPageSize;
    return handle;
}

bool Process::handle_system(const std::string& service, std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;

    if (service == "hid:USER" || service == "hid:SPVR") {
        switch (id) {
        case 0x000A: { // GetIPCHandles -> the input block and five events: two pad ones, accelerometer, gyroscope, debug pad
            if (hid_block_ == 0) {
                hid_block_ = service_block("shared hid", 0x2B0);
                for (std::size_t i = 0; i < hid_events_.size(); ++i) {
                    hid_events_[i] = new_handle(Object::Type::Event, format("hid event %zu", i));
                }
            }
            memory_.write32(buffer, header(id, 1, 7));
            memory_.write32(buffer + 4, 0);
            memory_.write32(buffer + 8, copy_handles(6));
            memory_.write32(buffer + 12, hid_block_);
            for (std::size_t i = 0; i < hid_events_.size(); ++i) {
                memory_.write32(buffer + 16 + static_cast<std::uint32_t>(i) * 4, hid_events_[i]);
            }
            trace(format("hid:GetIPCHandles -> block 0x%X", hid_block_));
            return true;
        }
        case 0x0011: // EnableAccelerometer
        case 0x0012: // DisableAccelerometer
        case 0x0013: // EnableGyroscopeLow
        case 0x0014: // DisableGyroscopeLow
            reply(id, {});
            return true;
        case 0x0015: // GetGyroscopeLowRawToDpsCoefficient -> a float
            reply(id, {0x41226666}); // 14.375
            return true;
        case 0x0017: // GetSoundVolume -> the slider, all the way up
            reply(id, {0x3F});
            return true;
        default: return false;
        }
    }

    if (service == "cfg:u" || service == "cfg:s" || service == "cfg:i") {
        // The console's region follows the title's, the last letter of its product code: P Europe, E the Americas,
        // J Japan.
        const std::uint32_t region = image_region_ == 'E' ? kRegionUsa : image_region_ == 'J' ? kRegionJapan : kRegionEurope;
        switch (id) {
        case 0x0001: { // GetConfigInfoBlk2(size, block id) -> the block, into the caller's buffer
            const std::uint32_t size = command(1);
            const std::uint32_t block = command(2);
            const std::uint32_t out = command(4);
            std::vector<std::uint8_t> data(size, 0);
            switch (block) {
            case 0x000A0000: { // the user's name, UTF-16
                const char name[] = "Hunter";
                for (std::size_t i = 0; i < sizeof name - 1 && i * 2 + 1 < data.size(); ++i) {
                    data[i * 2] = static_cast<std::uint8_t>(name[i]);
                }
                break;
            }
            case 0x000A0001: // birthday: month, day
                if (size >= 2) {
                    data[0] = 1;
                    data[1] = 1;
                }
                break;
            case 0x000A0002: // the system language: a Japanese console's for a Japanese title, else English
                if (size >= 1) {
                    data[0] = region == kRegionJapan ? kLanguageJapanese : kLanguageEnglish;
                }
                break;
            case 0x000B0000: // country: the last byte is the country code
            case 0x000B0001:
                if (size >= 4) {
                    data[3] = region == kRegionUsa ? 49 : region == kRegionJapan ? 1 : 110; // United States, Japan, United Kingdom
                }
                break;
            case 0x000D0000: // the EULA version accepted
                if (size >= 2) {
                    data[0] = 1;
                    data[1] = 1;
                }
                break;
            case 0x00050005: { // the stereo camera's settings, which every 3D projection is worked out from: zeroes make it all NaN
                constexpr float kStereoCamera[8] = {62.0f, 289.0f, 76.8f, 46.08f, 10.0f, 5.0f, 55.58f, 21.57f};
                std::memcpy(data.data(), kStereoCamera, std::min(data.size(), sizeof kStereoCamera));
                break;
            }
            case 0x00070001: // sound output: stereo
                if (size >= 1) {
                    data[0] = 1;
                }
                break;
            default: break; // zeroes: parental controls off and the rest at their defaults
            }
            memory_.write(out, data.data(), data.size());
            trace(format("cfg:GetConfigInfoBlk2(0x%08X, %u bytes)", block, size));
            reply(id, {});
            return true;
        }
        case 0x0002: // SecureInfoGetRegion
            reply(id, {region});
            return true;
        case 0x0003: // GenHashConsoleUnique(salt) -> this console's hash
            reply(id, {0x335A4155, 0x00005255});
            return true;
        case 0x0004: // GetRegionCanadaUSA
            reply(id, {region == kRegionUsa ? 1u : 0u});
            return true;
        case 0x0005: // GetSystemModel: an original 3DS
            reply(id, {0});
            return true;
        case 0x0006: // GetModelNintendo2DS: not a 2DS
            reply(id, {1});
            return true;
        default: return false;
        }
    }

    if (service == "ptm:u") {
        switch (id) {
        case 0x0005: // GetAdapterState: plugged in
        case 0x0006: // GetShellState: open
        case 0x0008: // GetBatteryChargeState
            reply(id, {1});
            return true;
        case 0x0007: // GetBatteryLevel: full
            reply(id, {5});
            return true;
        case 0x0009: // GetPedometerState
        case 0x000C: // GetTotalStepCount
            reply(id, {0});
            return true;
        default: return false;
        }
    }

    if (service == "ndm:u") { // the network daemons: there is no network, every request simply succeeds
        if (id == 0x0003) { // QueryExclusiveMode
            reply(id, {0});
        } else {
            reply(id, {});
        }
        trace(format("ndm:command 0x%04X", id));
        return true;
    }

    if (service == "frd:u" || service == "frd:a") { // friends: never logged in, no friends, a plain profile
        switch (id) {
        case 0x0001: // HasLoggedIn
        case 0x0002: // IsOnline
        case 0x0011: // GetFriendKeyList -> count
            reply(id, {0});
            return true;
        case 0x0005: // GetMyFriendKey -> principal id, local friend code
            reply(id, {0, 0, 0, 0});
            return true;
        case 0x0006: // GetMyPreference -> public mode, show game, show history
            reply(id, {0, 0, 0});
            return true;
        case 0x0007: // GetMyProfile -> region, country, area, language, platform
            reply(id, {image_region_ == 'E' ? 1u : image_region_ == 'J' ? 0u : 2u, 0, 0});
            return true;
        case 0x0008:   // GetMyPresence, into the caller's buffer
        case 0x0009:   // GetMyScreenName
        case 0x000A: { // GetMyMii
            trace(format("frd:command 0x%04X", id));
            reply(id, {});
            return true;
        }
        case 0x0020: // AttachToEventNotification
        case 0x0021: // SetNotificationMask
        case 0x0032: // SetClientSdkVersion
            trace(format("frd:command 0x%04X", id));
            reply(id, {});
            return true;
        case 0x0026: // GetLastResponseResult
            reply(id, {});
            return true;
        default: return false;
        }
    }

    if (service == "nim:aoc") { // add-on content from the shop: not connected
        trace(format("nim:aoc command 0x%04X -> not connected", id));
        reply_error(id, kNotConnected);
        return true;
    }
    return false;
}

} // namespace mhf::ctr

namespace mhf::ctr {

void Process::hid_update() {
    const Object* block = object(hid_block_);
    if (block == nullptr || block->address == 0) {
        return;
    }
    const std::uint32_t base = block->address;
    // A section starts with the ticks its ring last started over at, the latest then the one before, and the index of
    // the newest sample. Readers count new samples by the index and take a changed tick as the ring having come round.
    const auto section = [&](std::uint32_t at, std::size_t which, std::uint32_t index) {
        auto& ticks = hid_reset_ticks_[which];
        if (index == 0) {
            ticks = {ticks_ & 0x7FFFFFFFFFFFFFFFull, ticks[0]};
        }
        memory_.write32(at, static_cast<std::uint32_t>(ticks[0]));
        memory_.write32(at + 4, static_cast<std::uint32_t>(ticks[0] >> 32));
        memory_.write32(at + 8, static_cast<std::uint32_t>(ticks[1]));
        memory_.write32(at + 12, static_cast<std::uint32_t>(ticks[1] >> 32));
        memory_.write32(at + 0x10, index);
    };

    // The pad: the circle pad's direction bits come from its axes, about +-150 at the rim.
    std::uint32_t buttons = input.buttons & 0xFFF;
    constexpr float kThreshold = 0.25f;
    buttons |= (input.circle_x > kThreshold ? 1u << 28 : 0) | (input.circle_x < -kThreshold ? 1u << 29 : 0) |
               (input.circle_y > kThreshold ? 1u << 30 : 0) | (input.circle_y < -kThreshold ? 1u << 31 : 0);
    const std::uint32_t added = buttons & ~hid_previous_;
    const std::uint32_t removed = ~buttons & hid_previous_;
    hid_previous_ = buttons;
    hid_pad_index_ = (hid_pad_index_ + 1) % 8;
    section(base, 0, hid_pad_index_);
    memory_.write32(base + 0x1C, buttons);
    const std::uint32_t entry = base + 0x28 + hid_pad_index_ * 0x10;
    memory_.write32(entry, buttons);
    memory_.write32(entry + 4, added);
    memory_.write32(entry + 8, removed);
    memory_.write16(entry + 12, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::clamp(input.circle_x, -1.0f, 1.0f) * 150)));
    memory_.write16(entry + 14, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::clamp(input.circle_y, -1.0f, 1.0f) * 150)));

    // The touch screen.
    hid_touch_index_ = (hid_touch_index_ + 1) % 8;
    section(base + 0xA8, 1, hid_touch_index_);
    const std::uint32_t touch = base + 0xA8 + 0x20 + hid_touch_index_ * 8;
    memory_.write16(touch, input.touching ? input.touch_x : 0);
    memory_.write16(touch + 2, input.touching ? input.touch_y : 0);
    memory_.write32(touch + 4, input.touching ? 1 : 0);

    for (std::size_t i = 0; i < 2; ++i) {
        if (Object* event = object(hid_events_[i])) {
            event->value = 1;
        }
    }
}

} // namespace mhf::ctr
