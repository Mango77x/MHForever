// The console's files: the game's own from the .wua, the player's in a folder.
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>

#include "wua_archive.hpp"
#include "guest.hpp"

namespace mhf::wiiu {
namespace fs = std::filesystem;
namespace {
std::unique_ptr<WuaArchive> archive;
std::string content;  // the folder of the archive the game sees as /vol/content
fs::path data_folder;
constexpr int kNotFound = -6, kEnd = -2, kExists = -5;

struct Open {
    const WuaArchive::File* packed = nullptr;
    std::fstream host;
    uint64_t at = 0;
    std::vector<std::pair<std::string, uint32_t>> names;  // a folder's, with sizes (~0: a folder)
};
std::map<uint32_t, Open> opened;
uint32_t next_handle = 0x101;

std::string clean(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    for (size_t at; (at = path.find("//")) != std::string::npos;) path.erase(at, 1);
    while (path.size() > 1 && path.ends_with('/')) path.pop_back();
    return path;
}
// "" when the path is not of the game's own files.
std::string packed_path(const std::string& path) {
    if (path.starts_with("/vol/content")) return content + path.substr(12);
    return path.starts_with("/") ? "" : content + "/" + path;
}
fs::path host_path(const std::string& path) {
    std::string tail;
    for (size_t at = 0; at < path.size();) {  // no step may leave the folder
        const size_t end = std::min(path.find('/', at), path.size());
        const std::string step = path.substr(at, end - at);
        if (!step.empty() && step != "." && step != ".." && step.find(':') == std::string::npos) tail += "/" + step;
        at = end + 1;
    }
    return data_folder / utf8_path(tail.empty() ? "" : tail.substr(1));
}

int open(const std::string& path, const std::string& mode, uint32_t out) {
    Open file;
    const std::string packed = packed_path(path);
    if (!packed.empty()) {
        file.packed = archive->find(packed);
        if (!file.packed) return kNotFound;
    } else {
        const fs::path host = host_path(path);
        auto flags = std::ios::binary | std::ios::in;
        if (mode.starts_with("w")) flags |= std::ios::out | std::ios::trunc;
        else if (mode.starts_with("a") || mode.find('+') != std::string::npos) flags |= std::ios::out;
        if (flags & std::ios::out) fs::create_directories(host.parent_path());
        file.host.open(host, flags);
        if (!file.host) return kNotFound;
    }
    s32(out, next_handle), opened[next_handle++] = std::move(file);
    return 0;
}

void write_stat(uint32_t at, bool folder, uint32_t size) {
    std::memset(P(at), 0, 0x64);
    s32(at, folder ? 0x80000000 : 0x01000000), s32(at + 4, 0x666), s32(at + 0x10, folder ? 0 : size), s32(at + 0x14, folder ? 0 : size);
}
int stat(const std::string& path, uint32_t out) {
    const std::string packed = packed_path(path);
    if (!packed.empty()) {
        if (const auto* f = archive->find(packed)) return write_stat(out, false, static_cast<uint32_t>(f->size)), 0;
        if (archive->is_folder(packed)) return write_stat(out, true, 0), 0;
        return kNotFound;
    }
    std::error_code error;
    const fs::path host = host_path(path);
    if (fs::is_directory(host, error)) return write_stat(out, true, 0), 0;
    const auto size = fs::file_size(host, error);
    if (error) return kNotFound;
    return write_stat(out, false, static_cast<uint32_t>(size)), 0;
}
int read(uint32_t handle, uint32_t into, uint32_t size, uint32_t count, int64_t position) {
    const auto found = opened.find(handle);
    if (found == opened.end()) return -3;
    Open& f = found->second;
    if (position >= 0) f.at = position;
    size_t done = 0;
    const Timed timed(Spent::Files);
    if (f.packed) done = archive->read(*f.packed, f.at, P(into), static_cast<size_t>(size) * count);
    else f.host.clear(), f.host.seekg(static_cast<std::streamoff>(f.at)), f.host.read(reinterpret_cast<char*>(P(into)), static_cast<std::streamsize>(size) * count), done = f.host.gcount();
    f.at += done;
    return size ? static_cast<int>(done / size) : 0;
}
std::string save_path(uint32_t slot, uint32_t path) {
    slot &= 255;
    char folder[32];
    if (slot == 255) std::snprintf(folder, sizeof folder, "/save/common/");
    else std::snprintf(folder, sizeof folder, "/save/800000%02x/", slot);
    return clean(folder + text_at(path));
}
void say(const char* what, const std::string& path, int result) {
    if (options.trace || (result < 0 && result != kNotFound)) std::printf("%s %s: %d\n", what, path.c_str(), result);
}
}  // namespace

void mount(const std::string& wua, const std::string& data) {
    archive = std::make_unique<WuaArchive>(utf8_path(wua));
    data_folder = utf8_path(data);
    const auto* program = archive->find_ending(".rpx");
    if (!program) throw std::runtime_error("no game in the .wua file");
    content = program->name.substr(0, program->name.find('/')) + "/content";
}
std::vector<uint8_t> read_archive_file(const std::string& ending) {
    const auto* f = archive->find_ending(ending);
    if (!f) return {};
    std::vector<uint8_t> out(f->size);
    archive->read(*f, 0, out.data(), out.size());
    return out;
}

WIIU_RETURNS(FSInit, 0)
WIIU_RETURNS(FSShutdown, 0)
WIIU_RETURNS(FSAddClient, 0)
WIIU_RETURNS(FSDelClient, 0)
WIIU_FUNCTION(FSInitCmdBlock) { std::memset(P(c->r[3]), 0, 0xa80); }
WIIU_FUNCTION(FSSetUserData) { s32(c->r[3] + 0xa00, c->r[4]); }
WIIU_FUNCTION(FSGetUserData) { c->r[3] = l32(c->r[3] + 0xa00); }
WIIU_FUNCTION(FSOpenFile) {
    const std::string path = clean(text_at(c->r[5]));
    c->r[3] = static_cast<uint32_t>(open(path, text_at(c->r[6]), c->r[7]));
    say("open", path, static_cast<int>(c->r[3]));
}
WIIU_FUNCTION(FSCloseFile) { opened.erase(c->r[5]), c->r[3] = 0; }
WIIU_FUNCTION(FSReadFile) { c->r[3] = static_cast<uint32_t>(read(c->r[8], c->r[5], c->r[6], c->r[7], -1)); }
WIIU_FUNCTION(FSReadFileWithPos) { c->r[3] = static_cast<uint32_t>(read(c->r[9], c->r[5], c->r[6], c->r[7], c->r[8])); }
WIIU_FUNCTION(FSWriteFile) {
    const auto f = opened.find(c->r[8]);
    if (f == opened.end() || f->second.packed) return void(c->r[3] = static_cast<uint32_t>(-3));
    f->second.host.clear(), f->second.host.seekp(static_cast<std::streamoff>(f->second.at));
    f->second.host.write(reinterpret_cast<const char*>(P(c->r[5])), static_cast<std::streamsize>(c->r[6]) * c->r[7]);
    f->second.at += static_cast<uint64_t>(c->r[6]) * c->r[7];
    c->r[3] = c->r[7];
}
WIIU_FUNCTION(FSSetPosFile) {
    if (const auto f = opened.find(c->r[5]); f != opened.end()) f->second.at = c->r[6];
    c->r[3] = 0;
}
WIIU_FUNCTION(FSGetStatFile) {
    const auto f = opened.find(c->r[5]);
    if (f == opened.end()) return void(c->r[3] = static_cast<uint32_t>(-3));
    uint64_t size = 0;
    if (f->second.packed) size = f->second.packed->size;
    else f->second.host.clear(), f->second.host.seekg(0, std::ios::end), size = f->second.host.tellg();
    write_stat(c->r[6], false, static_cast<uint32_t>(size)), c->r[3] = 0;
}
WIIU_FUNCTION(FSOpenDir) {
    const std::string path = clean(text_at(c->r[5])), packed = packed_path(path);
    Open folder;
    if (!packed.empty()) {
        if (!archive->is_folder(packed)) return void(c->r[3] = static_cast<uint32_t>(kNotFound));
        for (const auto& [name, file] : archive->list(packed)) folder.names.emplace_back(name, file ? static_cast<uint32_t>(file->size) : ~0u);
    } else {
        std::error_code error;
        for (const auto& e : fs::directory_iterator(host_path(path), error)) folder.names.emplace_back(e.path().filename().string(), e.is_directory() ? ~0u : static_cast<uint32_t>(e.file_size()));
        if (error) return void(c->r[3] = static_cast<uint32_t>(kNotFound));
    }
    s32(c->r[6], next_handle), opened[next_handle++] = std::move(folder), c->r[3] = 0;
}
WIIU_FUNCTION(FSReadDir) {
    const auto f = opened.find(c->r[5]);
    if (f == opened.end() || f->second.at >= f->second.names.size()) return void(c->r[3] = static_cast<uint32_t>(kEnd));
    const auto& [name, size] = f->second.names[f->second.at++];
    write_stat(c->r[6], size == ~0u, size);
    std::memset(P(c->r[6] + 0x64), 0, 256), std::memcpy(P(c->r[6] + 0x64), name.data(), std::min<size_t>(name.size(), 255));
    c->r[3] = 0;
}
WIIU_FUNCTION(FSCloseDir) { opened.erase(c->r[5]), c->r[3] = 0; }
WIIU_FUNCTION(FSMakeDir) {
    std::error_code error;
    c->r[3] = fs::create_directories(host_path(clean(text_at(c->r[5]))), error) ? 0 : static_cast<uint32_t>(kExists);
}
WIIU_FUNCTION(FSRemove) {
    std::error_code error;
    c->r[3] = fs::remove_all(host_path(clean(text_at(c->r[5]))), error) ? 0 : static_cast<uint32_t>(kNotFound);
}
WIIU_RETURNS(FSGetLastErrorCodeForViewer, 0)

WIIU_RETURNS(SAVEInit, 0)
WIIU_FUNCTION(SAVEInitSaveDir) {
    std::error_code error;
    fs::create_directories(host_path(save_path(c->r[3], 0)), error);
    c->r[3] = 0;
}
WIIU_FUNCTION(SAVEOpenFile) {
    const std::string path = save_path(c->r[5], c->r[6]);
    c->r[3] = static_cast<uint32_t>(open(path, text_at(c->r[7]), c->r[8]));
    say("open", path, static_cast<int>(c->r[3]));
}
WIIU_FUNCTION(SAVEGetStat) { c->r[3] = static_cast<uint32_t>(stat(save_path(c->r[5], c->r[6]), c->r[7])); }
WIIU_FUNCTION(SAVEMakeDir) {
    std::error_code error;
    c->r[3] = fs::create_directories(host_path(save_path(c->r[5], c->r[6])), error) ? 0 : static_cast<uint32_t>(kExists);
}
WIIU_FUNCTION(SAVERemove) {
    std::error_code error;
    c->r[3] = fs::remove_all(host_path(save_path(c->r[5], c->r[6])), error) ? 0 : static_cast<uint32_t>(kNotFound);
}
WIIU_FUNCTION(SAVEFlushQuota) {
    for (auto& [handle, f] : opened)
        if (!f.packed && f.host.is_open()) f.host.flush();
    c->r[3] = 0;
}
WIIU_FUNCTION(SAVEGetFreeSpaceSize) { s64(c->r[6], 64 << 20), c->r[3] = 0; }
}  // namespace mhf::wiiu
