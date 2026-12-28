// fs:USER (docs/15-mh4u-plan.md, M2): the title's archives and files. Its own RomFS is read from the image as one file
// it parses itself; save data, extra data and the SD card are folders under the runtime's data directory. Files and
// directories are sessions of their own, as on the console.

#include "process.hpp"
#include "romfs_layer.hpp"

#include "ctr_image.hpp"
#include "host/disc_reads.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kSelfNcch = 3;
constexpr std::uint32_t kSaveData = 4;
constexpr std::uint32_t kExtSaveData = 6;
constexpr std::uint32_t kSharedExtSaveData = 7;
constexpr std::uint32_t kSdmc = 9;

constexpr std::uint32_t kFileNotFound = 0xC8804470;
constexpr std::uint32_t kPathNotFound = 0xC8804471;
constexpr std::uint32_t kExtDataMissing = 0xC8A04478;
constexpr std::uint32_t kNotFormatted = 0xC8A04554;
constexpr std::uint32_t kFileExists = 0xC82044B4;
constexpr std::uint32_t kDirectoryExists = 0xC82044B9;
constexpr std::uint32_t kInvalidPath = 0xE0E046BE;
constexpr std::uint32_t kNotMounted = 0xC8A0445A;

// What a title opens of itself (the first word of the path in the self NCCH archive).
constexpr std::uint32_t kSelfRomFs = 0;
constexpr std::uint32_t kSelfUpdateRomFs = 5;

constexpr std::uint32_t kPlayCoins = 0xF000000B; // the shared extra data every console has

// fs paths: 1 empty, 2 binary, 3 ASCII, 4 UTF-16.
constexpr std::uint32_t kPathBinary = 2;
constexpr std::uint32_t kPathAscii = 3;
constexpr std::uint32_t kPathUtf16 = 4;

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

} // namespace

bool Process::handle_fs(const Object& session, std::uint16_t id) {
    const std::uint32_t buffer = current_->ctx.tls + layout::kIpcBuffer;
    const auto u64 = [&](std::uint32_t index) { return command(index) | static_cast<std::uint64_t>(command(index + 1)) << 32; };

    // A path from the request: the text of an ASCII or UTF-16 one (kept inside its archive), the bytes of a binary one.
    const auto text_path = [&](std::uint32_t type, std::uint32_t size, std::uint32_t pointer) -> std::optional<std::string> {
        std::string out;
        if (type == kPathAscii) {
            out = memory_.read_string(pointer, size);
        } else if (type == kPathUtf16) {
            for (std::uint32_t i = 0; i + 1 < size; i += 2) {
                const std::uint16_t c = memory_.read16(pointer + i);
                if (c == 0) {
                    break;
                }
                out.push_back(c < 0x80 ? static_cast<char>(c) : '_');
            }
        } else {
            return std::nullopt;
        }
        std::string clean;
        for (std::size_t start = 0; start <= out.size();) {
            const std::size_t end = std::min(out.find('/', start), out.size());
            const std::string part = out.substr(start, end - start);
            if (part == "..") {
                return std::nullopt;
            }
            if (!part.empty() && part != ".") {
                clean += (clean.empty() ? "" : "/") + part;
            }
            start = end + 1;
        }
        return clean;
    };
    const auto binary_words = [&](std::uint32_t size, std::uint32_t pointer) {
        std::vector<std::uint32_t> words;
        for (std::uint32_t i = 0; i + 4 <= size; i += 4) {
            words.push_back(memory_.read32(pointer + i));
        }
        return words;
    };
    // The host folder of an archive, or none for archives that are not folders.
    const auto archive_folder = [&](std::uint32_t archive, const std::vector<std::uint32_t>& path) -> std::filesystem::path {
        char id_text[32];
        switch (archive) {
        case kSaveData:
            std::snprintf(id_text, sizeof id_text, "%016llX", static_cast<unsigned long long>(program_id_));
            return data_dir_ / "savedata" / id_text;
        case kExtSaveData:
        case kSharedExtSaveData:
            std::snprintf(id_text, sizeof id_text, "%08X%08X", path.size() > 2 ? path[2] : 0, path.size() > 1 ? path[1] : 0);
            return data_dir_ / (archive == kExtSaveData ? "extdata" : "shared_extdata") / id_text;
        case kSdmc: return data_dir_ / "sdmc";
        default: return {};
        }
    };
    // Opens an archive: whether it exists the way the console would say.
    const auto open_archive = [&](std::uint32_t archive, const std::vector<std::uint32_t>& path, std::uint32_t& result) {
        result = 0;
        if (archive == kSelfNcch) {
            return FsArchive{archive, {}};
        }
        const auto folder = archive_folder(archive, path);
        std::error_code ec;
        if (archive == kSharedExtSaveData && path.size() > 1 && path[1] == kPlayCoins && !std::filesystem::exists(folder, ec)) {
            // The play coins as a console that never walked has them: a magic, 42 coins and nothing else.
            std::filesystem::create_directories(folder, ec);
            const std::uint8_t coins[20] = {0x00, 0x4F, 0, 0, 42, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xDE, 0x07, 12, 29};
            std::ofstream(folder / "gamecoin.dat", std::ios::binary).write(reinterpret_cast<const char*>(coins), sizeof coins);
        }
        if (archive == kSdmc) {
            std::filesystem::create_directories(folder, ec);
        }
        if (folder.empty()) {
            result = kNotMounted;
        } else if (!std::filesystem::exists(folder, ec)) {
            result = archive == kSaveData ? kNotFormatted : kExtDataMissing;
        }
        return FsArchive{archive, folder};
    };
    const auto file_reply = [&](std::uint32_t result, FsFile file, const std::string& what) {
        trace(format("fs: open %s -> 0x%08X", what.c_str(), result));
        if (result != 0) {
            reply_error(id, result);
            return;
        }
        const std::uint32_t handle = new_handle(Object::Type::Session, "fs file " + what);
        handles_[handle]->address = handle;
        fs_files_[handle] = std::move(file);
        reply_with_handle(id, handle);
    };
    // Opens a file in an archive: the RomFS itself, or a host file with the open flags (1 read, 2 write, 4 create).
    const auto open_file = [&](const FsArchive& archive, std::uint32_t type, std::uint32_t size, std::uint32_t pointer,
                               std::uint32_t flags) {
        if (archive.id == kSelfNcch) {
            const auto words = binary_words(size, pointer);
            // The game's own RomFS, or its update's: an updated game mounts both, looks in the update's first, and stops
            // if there is none. A copy that already carries its update has the update's files in the game's own.
            CtrImage* const source = type != kPathBinary || words.empty() ? nullptr
                                     : words[0] == kSelfRomFs             ? &image_
                                     : words[0] == kSelfUpdateRomFs       ? (update_ != nullptr ? update_ : &image_)
                                                                          : nullptr;
            if (RomFsLayer* const layer = source == nullptr ? nullptr : source == update_ ? update_layer_ : layer_; layer != nullptr) {
                file_reply(0, FsFile{{}, 0, layer->size(), nullptr, layer}, "romfs:/ with mods' files");
                return;
            }
            if (source == nullptr || source->romfs_level3_size() == 0) {
                file_reply(kFileNotFound, {}, format("self NCCH (type %u)", words.empty() ? ~0u : words[0]));
                return;
            }
            file_reply(0, FsFile{{}, source->romfs_level3(), source->romfs_level3_size(), source, nullptr},
                       words[0] == kSelfUpdateRomFs ? "the update's romfs:/" : "romfs:/");
            return;
        }
        const auto path = text_path(type, size, pointer);
        if (!path) {
            file_reply(kInvalidPath, {}, "an invalid path");
            return;
        }
        const auto host = archive.host / *path;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(host, ec)) {
            if ((flags & 4) == 0) {
                file_reply(std::filesystem::exists(host.parent_path(), ec) ? kFileNotFound : kPathNotFound, {}, *path);
                return;
            }
            std::ofstream(host, std::ios::binary);
        }
        file_reply(0, FsFile{host, 0, std::filesystem::file_size(host, ec), nullptr}, *path);
    };

    // A file session.
    if (const auto f = fs_files_.find(session.address); session.address != 0 && f != fs_files_.end()) {
        FsFile& file = f->second;
        switch (id) {
        case 0x0802: { // Read(offset, size) -> bytes read, into the caller's buffer
            const std::uint64_t offset = u64(1);
            const std::uint32_t size = command(3);
            const std::uint32_t pointer = command(5);
            std::uint64_t length = 0;
            if (file.host.empty()) {
                length = offset < file.size ? std::min<std::uint64_t>(size, file.size - offset) : 0;
                if (length != 0) {
                    // For the texture pack: the update's files, and those with mods' files over them, are told apart by bits
                    // no image reaches.
                    const bool own = file.layer != nullptr ? file.layer == layer_ : file.image == &image_;
                    mhf::host::disc_reads().note(file.base + offset + (own ? 0 : std::uint64_t{1} << 42) +
                                                     (file.layer != nullptr ? std::uint64_t{1} << 41 : 0),
                                                 length);
                    const auto bytes = file.layer != nullptr ? file.layer->read_bytes(offset, static_cast<std::size_t>(length))
                                                          : file.image->read_bytes(file.base + offset, static_cast<std::size_t>(length));
                    memory_.write(pointer, bytes.data(), bytes.size());
                }
            } else {
                std::ifstream in(file.host, std::ios::binary);
                in.seekg(static_cast<std::streamoff>(offset));
                std::vector<char> bytes(size);
                in.read(bytes.data(), size);
                length = static_cast<std::uint64_t>(std::max<std::streamsize>(in.gcount(), 0));
                memory_.write(pointer, bytes.data(), static_cast<std::size_t>(length));
            }
            memory_.write32(buffer, header(id, 2, 2));
            memory_.write32(buffer + 4, 0);
            memory_.write32(buffer + 8, static_cast<std::uint32_t>(length));
            memory_.write32(buffer + 12, command(4));
            memory_.write32(buffer + 16, pointer);
            return true;
        }
        case 0x0803: { // Write(offset, size, flush) -> bytes written
            if (file.host.empty()) {
                reply_error(id, kInvalidPath);
                return true;
            }
            const std::uint64_t offset = u64(1);
            const std::uint32_t size = command(3);
            const std::uint32_t pointer = command(6);
            std::vector<char> bytes(size);
            memory_.read(pointer, bytes.data(), size);
            {
                std::fstream out(file.host, std::ios::binary | std::ios::in | std::ios::out);
                out.seekp(static_cast<std::streamoff>(offset));
                out.write(bytes.data(), size);
            }
            file.size = std::max<std::uint64_t>(file.size, offset + size);
            memory_.write32(buffer, header(id, 2, 2));
            memory_.write32(buffer + 4, 0);
            memory_.write32(buffer + 8, size);
            memory_.write32(buffer + 12, command(5));
            memory_.write32(buffer + 16, pointer);
            return true;
        }
        case 0x0804: // GetSize -> 64 bits
            reply(id, {static_cast<std::uint32_t>(file.size), static_cast<std::uint32_t>(file.size >> 32)});
            return true;
        case 0x0805: { // SetSize(64 bits)
            if (!file.host.empty()) {
                std::error_code ec;
                std::filesystem::resize_file(file.host, u64(1), ec);
                file.size = u64(1);
            }
            reply(id, {});
            return true;
        }
        case 0x0808: // Close
            fs_files_.erase(f);
            reply(id, {});
            return true;
        case 0x0809: // Flush
            reply(id, {});
            return true;
        default:
            return false;
        }
    }
    // A directory session.
    if (const auto d = fs_directories_.find(session.address); session.address != 0 && d != fs_directories_.end()) {
        if (id == 0x0801) { // Read(count) -> entries of 0x228 bytes: UTF-16 name, short name, attributes, size
            const std::uint32_t count = command(1);
            const std::uint32_t pointer = command(3);
            std::uint32_t read = 0;
            for (; read < count && d->second.next < d->second.entries.size(); ++read, ++d->second.next) {
                const auto& entry = d->second.entries[d->second.next];
                std::vector<std::uint8_t> out(0x228, 0);
                const std::string name = entry.path().filename().string();
                for (std::size_t i = 0; i < name.size() && i < 0x105; ++i) {
                    out[i * 2] = static_cast<std::uint8_t>(name[i]);
                }
                out[0x21C] = entry.is_directory() ? 1 : 0;
                std::error_code ec;
                const std::uint64_t size = entry.is_directory() ? 0 : entry.file_size(ec);
                std::memcpy(out.data() + 0x220, &size, 8);
                memory_.write(pointer + read * 0x228, out.data(), out.size());
            }
            memory_.write32(buffer, header(id, 2, 2));
            memory_.write32(buffer + 4, 0);
            memory_.write32(buffer + 8, read);
            memory_.write32(buffer + 12, command(2));
            memory_.write32(buffer + 16, pointer);
            return true;
        }
        if (id == 0x0802) { // Close
            fs_directories_.erase(d);
            reply(id, {});
            return true;
        }
        return false;
    }

    // fs:USER itself.
    switch (id) {
    case 0x0801: // Initialize
    case 0x0861: // InitializeWithSdkVersion
        reply(id, {});
        return true;
    case 0x080C: { // OpenArchive(id, path type, path size, path) -> 64-bit archive handle
        const std::uint32_t archive = command(1);
        std::uint32_t result = 0;
        const FsArchive opened = open_archive(archive, binary_words(command(3), command(5)), result);
        trace(format("fs: OpenArchive(0x%X) -> 0x%08X", archive, result));
        if (result != 0) {
            reply_error(id, result);
            return true;
        }
        const std::uint64_t handle = fs_next_archive_++;
        fs_archives_[handle] = opened;
        reply(id, {static_cast<std::uint32_t>(handle), static_cast<std::uint32_t>(handle >> 32)});
        return true;
    }
    case 0x080E: // CloseArchive(handle)
        fs_archives_.erase(u64(1));
        reply(id, {});
        return true;
    case 0x0802: { // OpenFile(transaction, archive, path type, path size, flags, attributes, path) -> file
        const auto a = fs_archives_.find(u64(2));
        if (a == fs_archives_.end()) {
            reply_error(id, kNotMounted);
            return true;
        }
        open_file(a->second, command(4), command(5), command(9), command(6));
        return true;
    }
    case 0x0803: { // OpenFileDirectly(transaction, archive id, archive path..., file path..., flags) -> file
        std::uint32_t result = 0;
        const FsArchive archive = open_archive(command(2), binary_words(command(4), command(10)), result);
        if (result != 0) {
            file_reply(result, {}, format("in archive 0x%X", command(2)));
            return true;
        }
        open_file(archive, command(5), command(6), command(12), command(7));
        return true;
    }
    case 0x0804: { // DeleteFile(transaction, archive, path type, path size, path)
        const auto a = fs_archives_.find(u64(2));
        const auto path = text_path(command(4), command(5), command(7));
        std::error_code ec;
        const bool removed = a != fs_archives_.end() && path && std::filesystem::remove(a->second.host / *path, ec);
        trace(format("fs: delete %s -> %s", path ? path->c_str() : "?", removed ? "done" : "not found"));
        removed ? reply(id, {}) : reply_error(id, kFileNotFound);
        return true;
    }
    case 0x0808: { // CreateFile(transaction, archive, path type, path size, attributes, size, path)
        const auto a = fs_archives_.find(u64(2));
        const auto path = text_path(command(4), command(5), command(10));
        if (a == fs_archives_.end() || !path || a->second.host.empty()) {
            reply_error(id, kInvalidPath);
            return true;
        }
        const auto host = a->second.host / *path;
        std::error_code ec;
        std::uint32_t result = 0;
        if (std::filesystem::exists(host, ec)) {
            result = kFileExists;
        } else if (!std::filesystem::is_directory(host.parent_path(), ec)) {
            result = kPathNotFound;
        } else {
            std::ofstream(host, std::ios::binary);
            std::filesystem::resize_file(host, u64(7), ec);
        }
        trace(format("fs: create %s (%llu bytes) -> 0x%08X", path->c_str(), static_cast<unsigned long long>(u64(7)), result));
        result != 0 ? reply_error(id, result) : reply(id, {});
        return true;
    }
    case 0x0809: { // CreateDirectory(transaction, archive, path type, path size, attributes, path)
        const auto a = fs_archives_.find(u64(2));
        const auto path = text_path(command(4), command(5), command(8));
        if (a == fs_archives_.end() || !path || a->second.host.empty()) {
            reply_error(id, kInvalidPath);
            return true;
        }
        std::error_code ec;
        const bool made = std::filesystem::create_directory(a->second.host / *path, ec);
        trace(format("fs: create directory %s -> %s", path->c_str(), made ? "done" : "exists"));
        made ? reply(id, {}) : reply_error(id, kDirectoryExists);
        return true;
    }
    case 0x080B: { // OpenDirectory(archive, path type, path size, path) -> directory
        const auto a = fs_archives_.find(u64(1));
        const auto path = text_path(command(3), command(4), command(6));
        std::error_code ec;
        if (a == fs_archives_.end() || !path || !std::filesystem::is_directory(a->second.host / *path, ec)) {
            reply_error(id, kPathNotFound);
            return true;
        }
        FsDirectory dir;
        for (const auto& entry : std::filesystem::directory_iterator(a->second.host / *path, ec)) {
            dir.entries.push_back(entry);
        }
        const std::uint32_t handle = new_handle(Object::Type::Session, "fs directory " + *path);
        handles_[handle]->address = handle;
        fs_directories_[handle] = std::move(dir);
        reply_with_handle(id, handle);
        return true;
    }
    case 0x080D: { // ControlArchive(archive, action, sizes, buffers): committing save data, which host files need not
        const std::uint32_t descriptors[4] = {command(6), command(7), command(8), command(9)};
        memory_.write32(buffer, header(id, 1, 4));
        memory_.write32(buffer + 4, 0);
        for (std::uint32_t i = 0; i < 4; ++i) {
            memory_.write32(buffer + 8 + i * 4, descriptors[i]);
        }
        return true;
    }
    case 0x084C: { // FormatSaveData(archive id, path..., sizes...): the title's own save data, fresh and empty
        if (command(1) != kSaveData) {
            reply_error(id, kInvalidPath);
            return true;
        }
        std::error_code ec;
        const auto folder = archive_folder(kSaveData, {});
        std::filesystem::remove_all(folder, ec);
        std::filesystem::create_directories(folder, ec);
        trace("fs: FormatSaveData");
        reply(id, {});
        return true;
    }
    case 0x080F: { // FormatThisUserSaveData(sizes...): a fresh, empty save archive
        std::error_code ec;
        const auto folder = archive_folder(kSaveData, {});
        std::filesystem::remove_all(folder, ec);
        std::filesystem::create_directories(folder, ec);
        trace("fs: FormatThisUserSaveData");
        reply(id, {});
        return true;
    }
    case 0x0830:   // CreateExtSaveData(media type, id, icon size, folders, files, icon), of titles made with an older SDK
    case 0x0835: { // DeleteExtSaveData(media type, id), the same
        std::error_code ec;
        const std::filesystem::path folder = archive_folder(kExtSaveData, {command(1), command(2), 0});
        id == 0x0830 ? static_cast<void>(std::filesystem::create_directories(folder, ec)) : static_cast<void>(std::filesystem::remove_all(folder, ec));
        trace(format("fs: %sExtSaveData(%08X), older form", id == 0x0830 ? "Create" : "Delete", command(2)));
        reply(id, {});
        return true;
    }
    case 0x0851: { // CreateExtSaveData(info: media type, id, ...)
        std::error_code ec;
        const std::vector<std::uint32_t> path = {command(1), command(2), command(3)};
        std::filesystem::create_directories(archive_folder(kExtSaveData, path), ec);
        trace(format("fs: CreateExtSaveData(%08X%08X)", command(3), command(2)));
        reply(id, {});
        return true;
    }
    case 0x0852: { // DeleteExtSaveData(media type, id, ...)
        std::error_code ec;
        std::filesystem::remove_all(archive_folder(kExtSaveData, {command(1), command(2), command(3)}), ec);
        trace(format("fs: DeleteExtSaveData(%08X%08X)", command(3), command(2)));
        reply(id, {});
        return true;
    }
    case 0x0805:   // RenameFile(transaction, source archive, type, size, destination archive, type, size, paths)
    case 0x080A: { // RenameDirectory
        const auto a = fs_archives_.find(u64(2));
        const auto from = text_path(command(4), command(5), command(11));
        const auto to = text_path(command(8), command(9), command(13));
        std::error_code ec;
        if (a == fs_archives_.end() || !from || !to) {
            reply_error(id, kInvalidPath);
            return true;
        }
        std::filesystem::rename(a->second.host / *from, a->second.host / *to, ec);
        trace(format("fs: rename %s to %s -> %s", from->c_str(), to->c_str(), ec ? "failed" : "done"));
        ec ? reply_error(id, kFileNotFound) : reply(id, {});
        return true;
    }
    case 0x0806:   // DeleteDirectory(transaction, archive, path type, path size, path)
    case 0x0807: { // DeleteDirectoryRecursively
        const auto a = fs_archives_.find(u64(2));
        const auto path = text_path(command(4), command(5), command(7));
        std::error_code ec;
        if (a == fs_archives_.end() || !path) {
            reply_error(id, kInvalidPath);
            return true;
        }
        std::filesystem::remove_all(a->second.host / *path, ec);
        reply(id, {});
        return true;
    }
    case 0x086E: // SetThisSaveDataSecureValue(slot, value)
        trace("fs: SetThisSaveDataSecureValue");
        reply(id, {});
        return true;
    case 0x086F: // GetThisSaveDataSecureValue(slot) -> exists, a value, and that it need not match
        reply(id, {0, 1, 0, 0});
        return true;
    case 0x0812: { // GetFreeBytes(archive) -> plenty
        const std::uint64_t free = 512ull << 20;
        reply(id, {static_cast<std::uint32_t>(free), static_cast<std::uint32_t>(free >> 32)});
        return true;
    }
    case 0x0817: // IsSdmcDetected
    case 0x0818: // IsSdmcWritable
    case 0x0821: // CardSlotIsInserted
    case 0x083D: // CheckAuthorityToAccessExtSaveData
        reply(id, {1});
        return true;
    case 0x0840: // AbnegateAccessRight
    case 0x085A: // SetArchivePriority
    case 0x085D: // SetFsCompatibilityInfo
    case 0x0862: // SetPriority
        reply(id, {});
        return true;
    case 0x0863: // GetPriority
        reply(id, {0});
        return true;
    default:
        return false;
    }
}

} // namespace mhf::ctr
