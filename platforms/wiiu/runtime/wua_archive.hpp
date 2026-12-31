#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mhf::wiiu {
class WuaArchive {
public:
    struct File {
        uint64_t offset = 0, size = 0;
        std::string name;
    };
    explicit WuaArchive(const std::filesystem::path& path);
    const File* find(const std::string& path) const;
    const File* find_ending(const std::string& ending) const;
    // The titles it holds, by the names of their folders ("0005000010117200_v0").
    std::vector<std::string> titles() const;
    bool is_folder(const std::string& path) const;
    // The names in a folder; a folder in it has no file.
    std::vector<std::pair<std::string, const File*>> list(const std::string& folder) const;
    size_t read(const File& file, uint64_t at, void* into, size_t size);

private:
    struct Block {
        uint64_t index = ~0ull, used = 0;
        std::vector<uint8_t> data;
    };
    std::vector<uint8_t> read_raw(uint64_t at, uint64_t size);
    const std::vector<uint8_t>& block(uint64_t index);
    std::ifstream file_;
    uint64_t data_ = 0, clock_ = 0;
    std::vector<uint8_t> records_;
    std::map<std::string, File> files_;
    std::set<std::string> folders_;
    std::array<Block, 64> cache_;
};
}  // namespace mhf::wiiu
