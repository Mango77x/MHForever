#include "runtime/ps2_vu1_compiled.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/ps2_gif_arbiter.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
    constexpr uint32_t kDataSize = 0x4000u;

    struct Registry
    {
        std::array<std::vector<const Vu1CompiledProgram *>, 2048> byEntry;
        // Program found for each entry point in the current code image; checked again after every code upload.
        std::array<const Vu1CompiledProgram *, 2048> active{};
        std::array<uint64_t, 2048> activeGeneration{};
        bool enabled = true;

        Registry()
        {
            activeGeneration.fill(~0ull);
            const char *value = std::getenv("PS2X_VU1_COMPILED");
            enabled = value == nullptr || value[0] != '0';
        }
    };

    Registry &registry()
    {
        static Registry instance;
        return instance;
    }

    struct KickTarget
    {
        GS *gs;
        PS2Memory *memory;
    };

    bool matches(const Vu1CompiledProgram &program, const uint8_t *code)
    {
        const uint8_t *expected = program.code;
        for (uint32_t i = 0; i < program.rangeCount; ++i)
        {
            const uint32_t address = program.ranges[i * 2u];
            const uint32_t bytes = program.ranges[i * 2u + 1u];
            if (std::memcmp(code + address, expected, bytes) != 0)
                return false;
            expected += bytes;
        }
        return true;
    }

    // Size of the GIF packet that starts at a VU1 address; 0 when it never ends.
    uint32_t packetBytes(const uint8_t *data, uint32_t start)
    {
        uint32_t offset = 0;
        while (offset < 0x10000u)
        {
            uint64_t tag = 0;
            std::memcpy(&tag, data + ((start + offset) & (kDataSize - 1u)), sizeof(tag));
            const uint32_t loops = static_cast<uint32_t>(tag & 0x7FFFu);
            const uint32_t format = static_cast<uint32_t>(tag >> 58) & 3u;
            uint32_t registers = static_cast<uint32_t>(tag >> 60) & 15u;
            if (registers == 0u)
                registers = 16u;
            offset += 16u;
            if (format == 0u)
                offset += loops * registers * 16u;
            else if (format == 1u)
                offset += ((loops * registers + 1u) & ~1u) * 8u;
            else
                offset += loops * 16u;
            if (((tag >> 15) & 1u) != 0u)
                return offset <= 0x10000u ? offset : 0u;
        }
        return 0u;
    }

    void kick(Vu1CompiledContext &context, uint32_t qwordAddress)
    {
        const uint32_t start = (qwordAddress * 16u) & (kDataSize - 1u);
        const uint32_t bytes = packetBytes(context.mem, start);
        if (bytes == 0u)
            return;
        const uint8_t *packet = context.mem + start;
        static std::vector<uint8_t> wrapped;
        if (start + bytes > kDataSize)
        {
            wrapped.resize(bytes);
            for (uint32_t copied = 0; copied < bytes;)
            {
                const uint32_t source = (start + copied) & (kDataSize - 1u);
                const uint32_t part = std::min(bytes - copied, kDataSize - source);
                std::memcpy(wrapped.data() + copied, context.mem + source, part);
                copied += part;
            }
            packet = wrapped.data();
        }
        const KickTarget &target = *static_cast<const KickTarget *>(context.user);
        if (target.memory)
            target.memory->submitGifPacket(GifPathId::Path1, packet, bytes);
        else if (target.gs)
            target.gs->processGIFPacket(packet, bytes);
    }
}

void ps2RegisterVu1Programs(const Vu1CompiledProgram *programs, size_t count)
{
    Registry &table = registry();
    for (size_t i = 0; i < count; ++i)
        table.byEntry[(programs[i].pc >> 3) & 2047u].push_back(&programs[i]);
}

bool ps2RunVu1Compiled(VU1State &state, const uint8_t *code, uint8_t *data, uint64_t codeGeneration,
                       GS *gs, PS2Memory *memory, bool &needsInterpreter)
{
    Registry &table = registry();
    if (!table.enabled || state.dBitEnabled || state.tBitEnabled || (state.pc & 7u) != 0u)
        return false;
    const uint32_t index = (state.pc >> 3) & 2047u;
    if (table.activeGeneration[index] != codeGeneration)
    {
        table.activeGeneration[index] = codeGeneration;
        table.active[index] = nullptr;
        for (const Vu1CompiledProgram *program : table.byEntry[index])
        {
            if (matches(*program, code))
            {
                table.active[index] = program;
                break;
            }
        }
    }
    const Vu1CompiledProgram *program = table.active[index];
    if (program == nullptr)
        return false;

    KickTarget target{gs, memory};
    Vu1CompiledContext context{&state, data, &kick, &target};
    needsInterpreter = !program->run(context);
    return true;
}
