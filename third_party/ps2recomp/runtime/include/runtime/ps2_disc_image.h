#pragma once

// The player's disc image (.iso), read as it is: the runtime takes the game's files straight from it.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class PS2DiscImage
{
public:
    static constexpr uint32_t kSectorSize = 2048u;

    struct Entry
    {
        uint32_t lsn = 0u;
        uint32_t size = 0u;
        bool directory = false;
    };

    // Reads the ISO 9660 directories. False when it is not such an image.
    bool open(const std::filesystem::path &path);
    // A file by its path on the disc: any case, either slash, with or without the device and the ";1".
    [[nodiscard]] bool find(std::string_view path, Entry &entry) const;
    bool read(uint64_t offset, void *destination, size_t size);
    [[nodiscard]] std::vector<uint8_t> readFile(const Entry &entry);
    [[nodiscard]] uint64_t size() const { return m_size; }

    // The image PS2Runtime::IoPaths::cdImage names, opened on first use; null when there is none.
    static PS2DiscImage *current();
    static void close();

    [[nodiscard]] static std::string key(std::string_view path);

private:
    bool walk(uint32_t lsn, uint32_t size, const std::string &prefix, int depth);

    std::mutex m_mutex;
    std::ifstream m_file;
    uint64_t m_size = 0u;
    std::unordered_map<std::string, Entry> m_entries;
};
