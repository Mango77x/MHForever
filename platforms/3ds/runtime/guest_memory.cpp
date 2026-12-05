#include "guest_memory.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mhf::ctr {

namespace {

std::string hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08X", value);
    return text;
}

} // namespace

GuestMemory::GuestMemory() : read_(kPageCount, nullptr), write_(kPageCount, nullptr) {}

void GuestMemory::map(std::uint32_t address, std::uint32_t size, bool writable, std::string name) {
    if (size == 0 || address % kPageSize != 0 || size % kPageSize != 0 ||
        static_cast<std::uint64_t>(address) + size > (1ull << 32)) {
        throw std::invalid_argument("cannot map " + name + " at " + hex(address) + ": not whole pages");
    }
    for (std::uint32_t p = address / kPageSize; p < address / kPageSize + size / kPageSize; ++p) {
        if (read_[p] != nullptr) {
            throw std::invalid_argument("cannot map " + name + " at " + hex(address) + ": already mapped");
        }
    }
    Block block{address, size, std::make_unique<std::uint8_t[]>(size)}; // zeroed
    set_tables(block, writable);
    const auto at = std::lower_bound(regions_.begin(), regions_.end(), address,
                                     [](const Region& r, std::uint32_t a) { return r.address < a; });
    regions_.insert(at, Region{address, size, writable, std::move(name)});
    blocks_.push_back(std::move(block));
}

void GuestMemory::unmap(std::uint32_t address) {
    const auto block = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& b) { return b.address == address; });
    if (block == blocks_.end()) {
        throw std::invalid_argument("nothing was mapped at " + hex(address));
    }
    for (std::uint32_t p = address / kPageSize; p < (address + block->size) / kPageSize; ++p) {
        read_[p] = nullptr;
        write_[p] = nullptr;
    }
    blocks_.erase(block);
    regions_.erase(std::find_if(regions_.begin(), regions_.end(), [&](const Region& r) { return r.address == address; }));
}

void GuestMemory::protect(std::uint32_t address, bool writable) {
    const auto block = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& b) { return b.address == address; });
    if (block == blocks_.end()) {
        throw std::invalid_argument("nothing was mapped at " + hex(address));
    }
    set_tables(*block, writable);
    std::find_if(regions_.begin(), regions_.end(), [&](const Region& r) { return r.address == address; })->writable = writable;
}

void GuestMemory::set_tables(const Block& block, bool writable) {
    for (std::uint32_t i = 0; i < block.size / kPageSize; ++i) {
        std::uint8_t* bytes = block.bytes.get() + static_cast<std::size_t>(i) * kPageSize;
        read_[block.address / kPageSize + i] = bytes;
        write_[block.address / kPageSize + i] = writable ? bytes : nullptr;
    }
}

std::optional<GuestMemory::Region> GuestMemory::region_at(std::uint32_t address) const {
    for (const auto& r : regions_) {
        if (address >= r.address && address - r.address < r.size) {
            return r;
        }
    }
    return std::nullopt;
}

std::uint8_t* GuestMemory::span(std::uint32_t address, std::size_t size) const {
    for (const auto& b : blocks_) {
        if (address >= b.address && address - b.address < b.size) {
            return size <= b.size - (address - b.address) ? b.bytes.get() + (address - b.address) : nullptr;
        }
    }
    return nullptr;
}

std::uint8_t* GuestMemory::page(std::uint32_t address) const {
    std::uint8_t* p = read_[address / kPageSize];
    if (p == nullptr) {
        throw GuestFault("access to unmapped memory at " + hex(address), address);
    }
    return p;
}

void GuestMemory::read(std::uint32_t address, void* out, std::size_t size) const {
    auto* dst = static_cast<std::uint8_t*>(out);
    while (size > 0) {
        const std::uint32_t offset = address % kPageSize;
        const std::size_t chunk = std::min<std::size_t>(size, kPageSize - offset);
        std::memcpy(dst, page(address) + offset, chunk);
        dst += chunk;
        size -= chunk;
        address += static_cast<std::uint32_t>(chunk);
    }
}

void GuestMemory::write(std::uint32_t address, const void* in, std::size_t size) {
    const auto* src = static_cast<const std::uint8_t*>(in);
    while (size > 0) {
        const std::uint32_t offset = address % kPageSize;
        const std::size_t chunk = std::min<std::size_t>(size, kPageSize - offset);
        std::memcpy(page(address) + offset, src, chunk);
        src += chunk;
        size -= chunk;
        address += static_cast<std::uint32_t>(chunk);
    }
}

void GuestMemory::guest_write(std::uint32_t address, const void* in, std::size_t size) {
    for (std::uint32_t a = address; a - address < size; a = (a / kPageSize + 1) * kPageSize) {
        if (write_[a / kPageSize] == nullptr) {
            (void)page(a); // unmapped faults as such
            throw GuestFault("write to read-only memory at " + hex(a), a);
        }
    }
    write(address, in, size);
}

std::uint8_t GuestMemory::read8(std::uint32_t address) const {
    std::uint8_t v{};
    read(address, &v, 1);
    return v;
}

std::uint16_t GuestMemory::read16(std::uint32_t address) const {
    std::uint16_t v{};
    read(address, &v, 2);
    return v;
}

std::uint32_t GuestMemory::read32(std::uint32_t address) const {
    std::uint32_t v{};
    read(address, &v, 4);
    return v;
}

void GuestMemory::write8(std::uint32_t address, std::uint8_t value) { write(address, &value, 1); }
void GuestMemory::write16(std::uint32_t address, std::uint16_t value) { write(address, &value, 2); }
void GuestMemory::write32(std::uint32_t address, std::uint32_t value) { write(address, &value, 4); }

std::string GuestMemory::read_string(std::uint32_t address, std::size_t max) const {
    std::string out;
    for (std::size_t i = 0; i < max; ++i) {
        const char c = static_cast<char>(read8(address + static_cast<std::uint32_t>(i)));
        if (c == '\0') {
            break;
        }
        out.push_back(c);
    }
    return out;
}

} // namespace mhf::ctr
