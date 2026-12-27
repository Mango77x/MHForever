#include "runtime/ps2_disc_image.h"

#include "ps2_runtime.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <utility>

namespace
{
    uint32_t le32(const uint8_t *p)
    {
        return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
    }

    std::mutex g_currentMutex;
    std::unique_ptr<PS2DiscImage> g_current;
    std::filesystem::path g_currentPath;
    std::function<void(PS2DiscImage &)> g_onOpen;
}

std::string PS2DiscImage::key(std::string_view path)
{
    if (const size_t colon = path.find(':'); colon != std::string_view::npos)
        path.remove_prefix(colon + 1u);
    if (const size_t version = path.find(';'); version != std::string_view::npos)
        path = path.substr(0u, version);
    std::string out;
    for (const char c : path)
    {
        const char lower = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower == '/' && (out.empty() || out.back() == '/'))
            continue;
        out.push_back(lower);
    }
    while (!out.empty() && (out.back() == '/' || out.back() == '.' || out.back() == ' '))
        out.pop_back();
    return out;
}

bool PS2DiscImage::read(uint64_t offset, void *destination, size_t size)
{
    return m_layer ? m_layer->read(offset, destination, size) : readImage(offset, destination, size);
}

bool PS2DiscImage::readImage(uint64_t offset, void *destination, size_t size)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (offset > m_size || size > m_size - offset)
        return false;
    m_file.clear();
    m_file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    return static_cast<bool>(m_file.read(static_cast<char *>(destination), static_cast<std::streamsize>(size)));
}

bool PS2DiscImage::open(const std::filesystem::path &path)
{
    m_entries.clear();
    m_file.open(path, std::ios::binary);
    std::error_code error;
    m_size = std::filesystem::file_size(path, error);
    if (!m_file || error)
        return false;
    std::vector<uint8_t> volume(kSectorSize);
    if (!read(16u * kSectorSize, volume.data(), volume.size()) || volume[0] != 1u || std::memcmp(volume.data() + 1, "CD001", 5) != 0)
        return false;
    return walk(le32(volume.data() + 158), le32(volume.data() + 166), "", 0);
}

bool PS2DiscImage::walk(uint32_t lsn, uint32_t size, const std::string &prefix, int depth)
{
    if (depth > 8 || size > 16u * 1024u * 1024u)
        return false;
    std::vector<uint8_t> bytes(size);
    if (!read(static_cast<uint64_t>(lsn) * kSectorSize, bytes.data(), bytes.size()))
        return false;
    for (size_t at = 0u; at < bytes.size();)
    {
        const size_t length = bytes[at];
        if (length == 0u) // the rest of this sector is empty
        {
            at = (at / kSectorSize + 1u) * kSectorSize;
            continue;
        }
        if (length < 34u || at + length > bytes.size() || 33u + bytes[at + 32u] > length)
            return false;
        const std::string_view name(reinterpret_cast<const char *>(bytes.data() + at + 33u), bytes[at + 32u]);
        const Entry entry{le32(bytes.data() + at + 2u), le32(bytes.data() + at + 10u), (bytes[at + 25u] & 2u) != 0u};
        at += length;
        if (name.size() == 1u && (name[0] == '\0' || name[0] == '\1')) // this directory and its parent
            continue;
        const std::string full = prefix + key(name);
        m_entries[full] = entry;
        if (entry.directory && !walk(entry.lsn, entry.size, full + "/", depth + 1))
            return false;
    }
    return true;
}

bool PS2DiscImage::find(std::string_view path, Entry &entry) const
{
    const auto found = m_entries.find(key(path));
    if (found == m_entries.end())
        return false;
    entry = found->second;
    if (m_layer)
        m_layer->place(found->first, entry);
    return true;
}

std::vector<uint8_t> PS2DiscImage::readFile(const Entry &entry)
{
    std::vector<uint8_t> bytes(entry.size);
    if (!read(static_cast<uint64_t>(entry.lsn) * kSectorSize, bytes.data(), bytes.size()))
        bytes.clear();
    return bytes;
}

PS2DiscImage *PS2DiscImage::current()
{
    const std::filesystem::path &path = PS2Runtime::getIoPaths().cdImage;
    if (path.empty())
        return nullptr;
    std::lock_guard<std::mutex> lock(g_currentMutex);
    if (!g_current || g_currentPath != path)
    {
        g_currentPath = path;
        g_current = std::make_unique<PS2DiscImage>();
        if (!g_current->open(path))
            g_current.reset();
        else if (g_onOpen)
            g_onOpen(*g_current);
    }
    return g_current.get();
}

void PS2DiscImage::onOpen(std::function<void(PS2DiscImage &)> hook)
{
    std::lock_guard<std::mutex> lock(g_currentMutex);
    g_onOpen = std::move(hook);
}

void PS2DiscImage::close()
{
    std::lock_guard<std::mutex> lock(g_currentMutex);
    g_current.reset();
}
