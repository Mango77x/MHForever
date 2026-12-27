#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace mhf::ctr {

// An access the guest or the host made outside mapped memory, or a write to read-only memory.
class GuestFault : public std::runtime_error {
public:
    GuestFault(const std::string& what, std::uint32_t address) : std::runtime_error(what), address_(address) {}
    [[nodiscard]] std::uint32_t address() const noexcept { return address_; }

private:
    std::uint32_t address_;
};

// The guest's 32-bit address space: 4 KiB pages backed by host memory, with the two page tables the recompiled code
// reads (recomp_abi.hpp). A page is either unmapped (null in both tables), read-only (in the read table only) or
// read-write. The recompiled code goes through the host for everything the tables do not give it directly.
class GuestMemory {
public:
    static constexpr std::uint32_t kPageSize = 0x1000;
    static constexpr std::uint32_t kPageCount = 1u << 20;

    struct Region {
        std::uint32_t address{};
        std::uint32_t size{};
        bool writable{};
        std::string name; // what the region is, for traces: "text", "heap", "linear heap"...
    };

    GuestMemory();
    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;

    // Maps [address, address + size) to new zeroed host memory. Both must be page-aligned and the range unmapped.
    void map(std::uint32_t address, std::uint32_t size, bool writable, std::string name);
    // Unmaps a whole region that map() made.
    void unmap(std::uint32_t address);
    // Makes a mapped region read-only or writable again.
    void protect(std::uint32_t address, bool writable);

    [[nodiscard]] std::optional<Region> region_at(std::uint32_t address) const;
    [[nodiscard]] const std::vector<Region>& regions() const noexcept { return regions_; }

    [[nodiscard]] std::uint8_t* const* read_pages() const noexcept { return read_.data(); }
    [[nodiscard]] std::uint8_t* const* write_pages() const noexcept { return write_.data(); }

    // The host's own accesses. They may cross pages, may write to read-only memory (the kernel fills pages the guest
    // only reads), and throw GuestFault outside mapped memory.
    void read(std::uint32_t address, void* out, std::size_t size) const;
    void write(std::uint32_t address, const void* in, std::size_t size);
    [[nodiscard]] std::uint8_t read8(std::uint32_t address) const { return read_value<std::uint8_t>(address); }
    [[nodiscard]] std::uint16_t read16(std::uint32_t address) const { return read_value<std::uint16_t>(address); }
    [[nodiscard]] std::uint32_t read32(std::uint32_t address) const { return read_value<std::uint32_t>(address); }
    void write8(std::uint32_t address, std::uint8_t value);
    void write16(std::uint32_t address, std::uint16_t value);
    void write32(std::uint32_t address, std::uint32_t value);
    // Where `size` bytes from `address` are in the host, when one mapping holds them all, or null. For the GPU, which
    // reads and writes whole buffers.
    [[nodiscard]] std::uint8_t* span(std::uint32_t address, std::size_t size) const;
    // A NUL-terminated string of at most `max` bytes.
    [[nodiscard]] std::string read_string(std::uint32_t address, std::size_t max) const;

    // The guest's accesses that the page tables send to the host: the same, but a write to read-only memory faults.
    void guest_write(std::uint32_t address, const void* in, std::size_t size) {
        std::uint8_t* const page = write_[address / kPageSize];
        const std::uint32_t offset = address % kPageSize;
        if (page != nullptr && size <= kPageSize - offset) std::memcpy(page + offset, in, size);
        else checked_write(address, in, size);
    }

private:
    // One value, almost always inside a page that is there.
    template <typename T>
    [[nodiscard]] T read_value(std::uint32_t address) const {
        T value{};
        const std::uint8_t* const page = read_[address / kPageSize];
        const std::uint32_t offset = address % kPageSize;
        if (page != nullptr && offset <= kPageSize - sizeof(T)) std::memcpy(&value, page + offset, sizeof(T));
        else read(address, &value, sizeof(T));
        return value;
    }
    void checked_write(std::uint32_t address, const void* in, std::size_t size);

    struct Block {
        std::uint32_t address{};
        std::uint32_t size{};
        std::unique_ptr<std::uint8_t[]> bytes;
    };

    [[nodiscard]] std::uint8_t* page(std::uint32_t address) const;
    void set_tables(const Block& block, bool writable);

    std::vector<std::uint8_t*> read_;
    std::vector<std::uint8_t*> write_;
    std::vector<Block> blocks_;
    std::vector<Region> regions_; // sorted by address, one per block
};

} // namespace mhf::ctr
