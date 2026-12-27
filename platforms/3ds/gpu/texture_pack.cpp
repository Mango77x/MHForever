#include "texture_pack.hpp"

#include "host/cores.hpp"
#include "host/disc_reads.hpp"

#include <cityhash.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <stb_image.h>
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace mhf::ctr {

namespace {

// Just enough JSON for pack.json: objects, arrays, strings, booleans; numbers and null are skipped.
struct Json {
    enum class Kind { Null, Bool, String, Array, Object } kind = Kind::Null;
    bool boolean{};
    std::string text;
    std::vector<Json> items;
    // An object's members, as two lists: a vector may hold the type it is part of, a pair may not (libstdc++ refuses it).
    std::vector<std::string> keys;
    std::vector<Json> values;

    [[nodiscard]] const Json* find(const std::string& key) const {
        for (std::size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == key) return &values[i];
        }
        return nullptr;
    }
};

class JsonReader {
public:
    explicit JsonReader(const std::string& s) : s_(s) {}
    bool read(Json& out) {
        skip();
        if (at_ >= s_.size()) return false;
        const char c = s_[at_];
        if (c == '{') {
            out.kind = Json::Kind::Object;
            ++at_;
            skip();
            if (peek('}')) return ++at_, true;
            while (true) {
                Json key;
                skip();
                if (!string(key.text)) return false;
                skip();
                if (!peek(':')) return false;
                ++at_;
                Json value;
                if (!read(value)) return false;
                out.keys.push_back(key.text);
                out.values.push_back(std::move(value));
                skip();
                if (peek(',')) { ++at_; continue; }
                if (peek('}')) { ++at_; return true; }
                return false;
            }
        }
        if (c == '[') {
            out.kind = Json::Kind::Array;
            ++at_;
            skip();
            if (peek(']')) return ++at_, true;
            while (true) {
                Json value;
                if (!read(value)) return false;
                out.items.push_back(std::move(value));
                skip();
                if (peek(',')) { ++at_; continue; }
                if (peek(']')) { ++at_; return true; }
                return false;
            }
        }
        if (c == '"') {
            out.kind = Json::Kind::String;
            return string(out.text);
        }
        if (s_.compare(at_, 4, "true") == 0) { out.kind = Json::Kind::Bool; out.boolean = true; at_ += 4; return true; }
        if (s_.compare(at_, 5, "false") == 0) { out.kind = Json::Kind::Bool; at_ += 5; return true; }
        if (s_.compare(at_, 4, "null") == 0) { at_ += 4; return true; }
        while (at_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[at_])) || std::strchr("+-.eE", s_[at_]) != nullptr)) ++at_;
        return true;
    }

private:
    bool peek(char c) const { return at_ < s_.size() && s_[at_] == c; }
    void skip() {
        while (at_ < s_.size()) {
            if (std::isspace(static_cast<unsigned char>(s_[at_]))) {
                ++at_;
            } else if (s_.compare(at_, 2, "//") == 0) { // nlohmann's parse in Azahar allows comments
                while (at_ < s_.size() && s_[at_] != '\n') ++at_;
            } else {
                break;
            }
        }
    }
    bool string(std::string& out) {
        if (!peek('"')) return false;
        ++at_;
        while (at_ < s_.size() && s_[at_] != '"') {
            if (s_[at_] == '\\' && at_ + 1 < s_.size()) ++at_;
            out += s_[at_++];
        }
        if (!peek('"')) return false;
        ++at_;
        return true;
    }
    const std::string& s_;
    std::size_t at_{};
};

bool hex(const std::string& s, std::uint64_t& out) {
    if (s.empty() || s.size() > 16) return false;
    out = 0;
    for (const char c : s) {
        const int v = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (std::tolower(static_cast<unsigned char>(c)) >= 'a' && std::tolower(static_cast<unsigned char>(c)) <= 'f') ? std::tolower(static_cast<unsigned char>(c)) - 'a' + 10 : -1;
        if (v < 0) return false;
        out = out << 4 | static_cast<std::uint64_t>(v);
    }
    return true;
}

// A DDS's first level, as Azahar's DecodeDDS takes it (dds-ktx's first sub-image, unflipped): RGBA8, BC1, BC3, BC5 or
// BC7, from the old four-character codes or the DX10 header.
bool read_dds(const std::vector<std::uint8_t>& file, TexturePack::Image& out) {
    const auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        if (at + 4 <= file.size()) std::memcpy(&v, file.data() + at, 4);
        return v;
    };
    if (file.size() < 128 || std::memcmp(file.data(), "DDS ", 4) != 0) return false;
    const std::uint32_t height = u32(12);
    const std::uint32_t width = u32(16);
    const std::uint32_t pf_flags = u32(80);
    const std::uint32_t four_cc = u32(84);
    const std::uint32_t bits = u32(88);
    const std::uint32_t red_mask = u32(92);
    std::size_t data = 128;
    constexpr std::uint32_t kDxt1 = 0x31545844, kDxt5 = 0x35545844, kAti2 = 0x32495441, kBc5u = 0x55354342, kDx10 = 0x30315844;
    enum { Rgba, Bgra, Bc1, Bc3, Bc5, Bc7, Unknown } kind = Unknown;
    if ((pf_flags & 4) != 0) { // a four-character code
        if (four_cc == kDxt1) kind = Bc1;
        else if (four_cc == kDxt5) kind = Bc3;
        else if (four_cc == kAti2 || four_cc == kBc5u) kind = Bc5;
        else if (four_cc == kDx10) {
            data += 20;
            switch (u32(128)) {
            case 28: case 29: kind = Rgba; break;
            case 87: case 91: kind = Bgra; break;
            case 71: case 72: kind = Bc1; break;
            case 77: case 78: kind = Bc3; break;
            case 83: case 84: kind = Bc5; break;
            case 98: case 99: kind = Bc7; break;
            default: break;
            }
        }
    } else if ((pf_flags & 0x40) != 0 && bits == 32) { // uncompressed RGB(A)
        kind = red_mask == 0x000000FF ? Rgba : Bgra;
    }
    if (kind == Unknown || width == 0 || height == 0) return false;
    const std::size_t blocks = static_cast<std::size_t>(std::max(1u, (width + 3) / 4)) * std::max(1u, (height + 3) / 4);
    const std::size_t size = kind == Rgba || kind == Bgra ? static_cast<std::size_t>(width) * height * 4 : blocks * (kind == Bc1 ? 8 : 16);
    if (data + size > file.size()) return false;
    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(file.begin() + static_cast<std::ptrdiff_t>(data), file.begin() + static_cast<std::ptrdiff_t>(data + size));
    if (kind == Bgra) {
        for (std::size_t i = 0; i < size; i += 4) std::swap(out.rgba[i], out.rgba[i + 2]);
    }
    // OpenGL's compressed formats: S3TC DXT1 and DXT5, RGTC2, BPTC.
    out.compressed = kind == Bc1 ? 0x83F1 : kind == Bc3 ? 0x83F3 : kind == Bc5 ? 0x8DBD : kind == Bc7 ? 0x8E8C : 0;
    return true;
}

void flip_rows(std::vector<std::uint8_t>& rgba, int width, int height) {
    const std::size_t row = static_cast<std::size_t>(width) * 4;
    std::vector<std::uint8_t> keep(row);
    for (int y = 0; y < height / 2; ++y) {
        std::uint8_t* a = rgba.data() + static_cast<std::size_t>(y) * row;
        std::uint8_t* b = rgba.data() + static_cast<std::size_t>(height - 1 - y) * row;
        std::memcpy(keep.data(), a, row);
        std::memcpy(a, b, row);
        std::memcpy(b, keep.data(), row);
    }
}

} // namespace

std::uint64_t TexturePack::hash(const std::uint8_t* data, std::size_t bytes) {
    return Common::CityHash64(reinterpret_cast<const char*>(data), bytes);
}

std::uint64_t TexturePack::old_hash(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba) {
    static constexpr std::uint32_t kBytes[5] = {4, 3, 2, 2, 2}; // RGBA8, RGB8, RGB5A1, RGB565, RGBA4
    if (format < 5) {
        // Azahar's decode without conversion: each pixel's own bytes, out of the 8 x 8 tiles, the bottom row first.
        static constexpr std::uint32_t xs[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
        static constexpr std::uint32_t ys[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
        const std::uint32_t bpp = kBytes[format];
        std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * height * bpp);
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint32_t ty = height - 1 - y;
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint32_t at = ((ty / 8) * (width / 8) + x / 8) * 64 + xs[x & 7] + ys[ty & 7];
                std::memcpy(out.data() + (static_cast<std::size_t>(y) * width + x) * bpp, data + static_cast<std::size_t>(at) * bpp, bpp);
            }
        }
        return Common::CityHash64(reinterpret_cast<const char*>(out.data()), out.size());
    }
    const std::size_t size = static_cast<std::size_t>(width) * height * 4;
    if (format != 6) return Common::CityHash64(reinterpret_cast<const char*>(rgba), size);
    // HILO8: Azahar reads it as (first byte's partner, first byte, 0, 255) where the GPU here has (0, ..., ...).
    std::vector<std::uint8_t> out(rgba, rgba + size);
    for (std::size_t i = 0; i < size; i += 4) {
        out[i] = rgba[i + 1];
        out[i + 1] = rgba[i + 2];
        out[i + 2] = 0;
    }
    return Common::CityHash64(reinterpret_cast<const char*>(out.data()), out.size());
}

std::unique_ptr<TexturePack> TexturePack::open(const std::filesystem::path& folder, std::string& message) {
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
        message = "no texture pack at " + folder.string();
        return nullptr;
    }
    std::unique_ptr<TexturePack> pack(new TexturePack());
    // Azahar's defaults without a pack.json are the old hash, which this runtime does not take yet.
    bool new_hash = false;
    bool has_config = false;
    std::map<std::string, std::vector<std::uint64_t>> named; // pack.json's "textures": file name -> hashes
    if (std::ifstream in(folder / "pack.json"); in) {
        std::stringstream text;
        text << in.rdbuf();
        const std::string s = text.str();
        Json json;
        if (JsonReader(s).read(json) && json.kind == Json::Kind::Object) {
            has_config = true;
            if (const Json* options = json.find("options")) {
                if (const Json* v = options->find("use_new_hash")) new_hash = v->boolean;
                if (const Json* v = options->find("flip_png_files")) pack->flip_ = v->kind != Json::Kind::Bool || v->boolean;
                if (const Json* v = options->find("skip_mipmap")) pack->skip_mipmap_ = v->boolean;
            }
            if (const Json* textures = json.find("textures")) {
                for (std::size_t m = 0; m < textures->keys.size(); ++m) {
                    const std::string& key = textures->keys[m];
                    const Json& value = textures->values[m];
                    std::uint64_t h = 0;
                    if (!hex(key, h)) continue;
                    if (value.kind == Json::Kind::String) {
                        named[std::filesystem::path(value.text).filename().string()].push_back(h);
                    }
                    for (const Json& item : value.items) {
                        if (item.kind == Json::Kind::String) named[std::filesystem::path(item.text).filename().string()].push_back(h);
                    }
                }
            }
        }
    }
    pack->new_hash_ = new_hash;
    if (!has_config) pack->skip_mipmap_ = true; // Azahar's defaults without one
    std::size_t skipped = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        const std::filesystem::path& path = it->path();
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".ktx") {
            ++skipped; // KTX comes later
            continue;
        }
        if (ext != ".png" && ext != ".dds") continue;
        const std::string name = path.filename().string();
        if (name.find(".norm.") != std::string::npos) continue; // normal maps: not drawn here
        std::vector<std::uint64_t> hashes;
        if (const auto found = named.find(name); found != named.end()) hashes = found->second;
        unsigned width = 0;
        unsigned height = 0;
        unsigned long long h = 0;
        unsigned format = 0;
        if (std::sscanf(name.c_str(), "tex1_%ux%u_%llX_%u", &width, &height, &h, &format) == 4 &&
            std::find(hashes.begin(), hashes.end(), h) == hashes.end()) {
            hashes.push_back(h);
        }
        for (const std::uint64_t one : hashes) pack->files_.emplace(one, path);
    }
    if (pack->files_.empty()) {
        message = "no texture in the pack at " + folder.string() + (skipped != 0 ? " (its KTX images are not read yet)" : "");
        return nullptr;
    }
    message = "texture pack: " + std::to_string(pack->files_.size()) + " textures from " + folder.string() + (new_hash ? "" : " (old hashes)") +
              (skipped != 0 ? ", " + std::to_string(skipped) + " KTX images left out" : "");
    pack->folder_ = folder;
    pack->start();
    return pack;
}

TexturePack::~TexturePack() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    for (std::thread& worker : workers_) worker.join();
}

// An area's images are asked for all at once: most of the processor, behind the game's threads.
void TexturePack::start() {
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
#if defined(MHF_GLES)
    const unsigned threads = std::clamp(cores / 3u, 1u, 3u);
#else
    const unsigned threads = std::clamp(cores * 2u / 3u, 1u, 8u);
#endif
    for (unsigned i = 0; i < threads; ++i) workers_.emplace_back([this] { work(); });
}

void TexturePack::learn(const std::filesystem::path& file) {
    const std::u8string folder = folder_.u8string();
    use_ = std::make_unique<host::TextureUse>(file, std::to_string(files_.size()) + ' ' + std::string(folder.begin(), folder.end()));
    host::disc_reads().listen(true);
}

void TexturePack::drawn(std::uint64_t hash) {
    if (!use_) return;
    char name[17];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(hash));
    use_->drawn(name);
}

void TexturePack::begin_list(const std::function<bool(std::uint64_t)>& have) {
    if (!use_) return;
    const auto now = std::chrono::steady_clock::now();
    for (const std::uint32_t sector : host::disc_reads().take()) {
        for (const std::string& name : use_->reading(sector, now)) {
            const std::uint64_t hash = std::strtoull(name.c_str(), nullptr, 16);
            if (!has(hash) || have(hash)) continue;
            std::lock_guard lock(mutex_);
            auto [it, fresh] = entries_.try_emplace(hash);
            if (!fresh) continue;
            it->second.expected = true;
            later_.push_back(hash);
            wake_.notify_one();
        }
    }
    use_->tick(now);
}

std::shared_ptr<const TexturePack::Image> TexturePack::take_expected(std::uint64_t& hash) {
    std::lock_guard lock(mutex_);
    while (!expected_.empty()) {
        hash = expected_.front();
        expected_.pop_front();
        const auto it = entries_.find(hash);
        if (it == entries_.end() || !it->second.expected) continue; // drawn since
        const auto image = it->second.image;
        entries_.erase(it);
        return image;
    }
    return nullptr;
}

std::shared_ptr<const TexturePack::Image> TexturePack::get(std::uint64_t hash) {
    if (!has(hash)) return nullptr;
    std::lock_guard lock(mutex_);
    auto [it, fresh] = entries_.try_emplace(hash);
    if (fresh) {
        queue_.push_back(hash);
        wake_.notify_one();
        return nullptr;
    }
    if (it->second.expected) { // now it is drawn
        it->second.expected = false;
        if (const auto job = std::find(later_.begin(), later_.end(), hash); job != later_.end()) {
            later_.erase(job);
            queue_.push_back(hash);
        }
    }
    return it->second.state == State::Ready ? it->second.image : nullptr;
}

void TexturePack::forget(std::uint64_t hash) {
    std::lock_guard lock(mutex_);
    if (const auto it = entries_.find(hash); it != entries_.end() && it->second.state == State::Ready) entries_.erase(it);
}

void TexturePack::work() {
    host::use_cores(host::Cores::Background);
    while (true) {
        std::uint64_t hash = 0;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty() || !later_.empty(); });
            if (stopping_) return;
            std::deque<std::uint64_t>& from = queue_.empty() ? later_ : queue_;
            hash = from.front();
            from.pop_front();
        }
        auto image = std::make_shared<Image>();
        bool ok = false;
        const auto found = files_.find(hash);
        if (found != files_.end()) {
            std::ifstream in(found->second, std::ios::binary);
            const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            int w = 0;
            int h = 0;
            int channels = 0;
            if (bytes.size() >= 4 && std::memcmp(bytes.data(), "DDS ", 4) == 0) {
                ok = read_dds(bytes, *image);
            } else if (stbi_uc* pixels = bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4)) {
                image->width = w;
                image->height = h;
                image->rgba.assign(pixels, pixels + static_cast<std::size_t>(w) * h * 4);
                stbi_image_free(pixels);
                // A PNG is stored top row first; the GPU's textures are decoded bottom row first.
                if (flip_) flip_rows(image->rgba, w, h);
                ok = true;
            }
        }
        std::lock_guard lock(mutex_);
        Entry& entry = entries_[hash];
        entry.state = ok ? State::Ready : State::Failed;
        if (!ok) continue;
        entry.image = std::move(image);
        if (entry.expected) expected_.push_back(hash);
    }
}

TextureDump::TextureDump(std::filesystem::path folder, bool old_hash) : folder_(std::move(folder)), old_hash_(old_hash) {
    std::error_code error;
    std::filesystem::create_directories(folder_, error);
    if (!std::filesystem::exists(folder_ / "pack.json", error)) {
        std::ofstream(folder_ / "pack.json") << "{\n    \"author\": \"\",\n    \"version\": \"1.0.0\",\n    \"description\": \"\",\n    \"options\": {\n"
                                                "        \"skip_mipmap\": false,\n        \"flip_png_files\": true,\n        \"use_new_hash\": "
                                             << (old_hash_ ? "false" : "true") << "\n    }\n}\n";
    }
}

void TextureDump::write(std::uint64_t hash, std::uint32_t width, std::uint32_t height, std::uint32_t format, std::uint32_t level, const std::uint8_t* rgba) {
    // As Azahar: one file per hash, and only sizes in powers of two (others are framebuffers drawn into).
    if (written_.count(hash) != 0 || (width & (width - 1)) != 0 || (height & (height - 1)) != 0) return;
    written_[hash] = true;
    char name[96];
    std::snprintf(name, sizeof name, "tex1_%ux%u_%016llX_%u_mip%u.png", width, height, static_cast<unsigned long long>(hash), format, level);
    std::vector<std::uint8_t> pixels(rgba, rgba + static_cast<std::size_t>(width) * height * 4);
    flip_rows(pixels, static_cast<int>(width), static_cast<int>(height));
    stbi_write_png((folder_ / name).string().c_str(), static_cast<int>(width), static_cast<int>(height), 4, pixels.data(), static_cast<int>(width) * 4);
}

} // namespace mhf::ctr
