#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::ctr {

// Minimal read-only reader for decrypted Nintendo 3DS titles: a cartridge image (.cci/.3ds, NCSD), a single title
// (.cxi, NCCH) or an installable one (.cia), such as a game's update. Only the game partition is read, a .cia's first
// content: its header, ExHeader, ExeFS and RomFS (docs/15-mh4u-plan.md, M0 and section 8).
class CtrImage {
public:
    static constexpr std::uint32_t kMediaUnit = 0x200; // NCSD and NCCH offsets and sizes count these
    static constexpr std::uint64_t kUpdateBits = 0x0000000E00000000; // what an update's title id adds to its game's

    // Where a segment of the executable is loaded, how many 4 KiB pages it takes and its size in bytes.
    struct Segment {
        std::uint32_t address{};
        std::uint32_t pages{};
        std::uint32_t size{};
    };

    // The fields of the ExHeader's system control info the tools and the runtime need.
    struct ExHeader {
        std::string title;                // the ExHeader's own name for the program, e.g. "redgiant"
        std::uint16_t remaster_version{}; // 0 on a cartridge; an update raises it
        bool code_compressed{};
        Segment text;
        Segment ro;
        Segment data;
        std::uint32_t bss_size{};
        std::uint32_t stack_size{};
        // From the access control info: the memory mode (0 = 64 MiB for the application, 2 = 96, 3 = 80, 4 = 72,
        // 5 = 32), the kernel version the title was built for (which places the linear heap) and the main thread's
        // priority.
        std::uint8_t system_mode{};
        std::uint16_t kernel_version{};
        std::uint8_t main_thread_priority{};
    };

    struct ExeFsFile {
        std::string name;     // ".code", "banner", "icon", "logo"
        std::uint64_t offset{}; // from the start of the image
        std::uint32_t size{};
    };

    struct RomFsFile {
        std::string path; // absolute, as stored (case-sensitive), e.g. "/arc/quest/q0001.arc"
        std::uint64_t offset{}; // from the start of the image
        std::uint64_t size{};
    };

    // Opens the image and indexes its ExeFS and (when index_romfs is true) RomFS. Throws std::runtime_error on
    // malformed or encrypted images.
    explicit CtrImage(const std::filesystem::path& path, bool index_romfs = true);

    [[nodiscard]] std::uint64_t image_size() const noexcept { return image_size_; }
    [[nodiscard]] bool is_cartridge() const noexcept { return cartridge_; }
    [[nodiscard]] std::uint64_t program_id() const noexcept { return program_id_; }
    // An update of a game (title 0004000E...): a whole executable that replaces the game's, and the RomFS files it
    // changes. base_program_id() is the game's own title id, for an update and for a game.
    [[nodiscard]] bool is_update() const noexcept { return (program_id_ >> 32) == 0x0004000E; }
    [[nodiscard]] std::uint64_t base_program_id() const noexcept { return is_update() ? program_id_ & ~kUpdateBits : program_id_; }
    [[nodiscard]] const std::string& product_code() const noexcept { return product_code_; } // e.g. "CTR-P-BFGP"
    [[nodiscard]] const ExHeader& exheader() const noexcept { return exheader_; }
    [[nodiscard]] const std::vector<ExeFsFile>& exefs() const noexcept { return exefs_; }
    [[nodiscard]] const std::vector<RomFsFile>& romfs() const noexcept { return romfs_; }
    // The RomFS's level 3, the file system a title reads itself through fs (its header, tables and file data), as an
    // offset in the image and a size; 0 and 0 when there is no RomFS.
    [[nodiscard]] std::uint64_t romfs_level3() const noexcept { return romfs_level3_; }
    [[nodiscard]] std::uint64_t romfs_level3_size() const noexcept { return romfs_level3_size_; }

    [[nodiscard]] std::optional<ExeFsFile> find_exefs(std::string_view name) const;
    [[nodiscard]] std::optional<RomFsFile> find(std::string_view path) const;

    // The executable: text, ro and data one after another, decompressed when the ExHeader says it is compressed.
    [[nodiscard]] std::vector<std::uint8_t> code();

    // Runs another executable in place of the image's, a mod's: its bytes, decompressed, and its ExHeader (empty: it has
    // the header there is now).
    void use_executable(std::vector<std::uint8_t> code, const std::vector<std::uint8_t>& exheader);

    // Reads `size` bytes starting at byte `offset` from the beginning of the image.
    [[nodiscard]] std::vector<std::uint8_t> read_bytes(std::uint64_t offset, std::size_t size);

    // Reads `size` bytes at `offset` inside a RomFS file. The range must be within the file.
    [[nodiscard]] std::vector<std::uint8_t> read_file(const RomFsFile& file, std::uint64_t offset, std::size_t size);

private:
    [[nodiscard]] std::uint64_t cia_content(const std::vector<std::uint8_t>& start);
    void read_exefs(std::uint64_t ncch, const std::vector<std::uint8_t>& header);
    void read_romfs(std::uint64_t ncch, const std::vector<std::uint8_t>& header);

    std::ifstream file_;
    std::uint64_t image_size_{};
    bool cartridge_{};
    std::uint64_t program_id_{};
    std::string product_code_;
    ExHeader exheader_;
    std::vector<std::uint8_t> other_code_;
    std::vector<ExeFsFile> exefs_;
    std::vector<RomFsFile> romfs_;
    std::uint64_t romfs_level3_{};
    std::uint64_t romfs_level3_size_{};
};

// Undoes the backward LZSS the SDK compresses `.code` with: it runs from the end of the buffer towards its start, and
// a footer gives the compressed span and how much bigger the result is. Throws std::runtime_error on malformed input.
[[nodiscard]] std::vector<std::uint8_t> decompress_code(std::span<const std::uint8_t> compressed);

} // namespace mhf::ctr
