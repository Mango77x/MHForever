#include "texture_use.hpp"

#include <algorithm>
#include <charconv>
#include <deque>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

namespace mhf::host {

namespace {

using namespace std::chrono_literals;

constexpr const char *kHeader = "MHForever texture use 1 ";
constexpr auto kNewVisit = 1500ms;      // a read this long after the last one begins another visit
constexpr auto kSettled = 4s;           // the images drawn up to here after the last read belong to it
constexpr auto kLongest = 20s;          // music read from the disc never stops
constexpr unsigned kVisitsKept = 8;     // then the older ones count half
constexpr std::size_t kPlacesAVisit = 96, kImagesAPlace = 1024;
constexpr std::size_t kVisitsInFile = 1500;

std::string visit_line(const std::vector<std::uint32_t> &read, const std::vector<std::uint32_t> &drawn) {
    std::string line = "v";
    for (const std::uint32_t sector : read) line += ' ' + std::to_string(sector);
    line += " ;";
    for (const std::uint32_t image : drawn) line += ' ' + std::to_string(image);
    return line + '\n';
}

} // namespace

TextureUse::TextureUse(std::filesystem::path file, std::string pack) : file_(std::move(file)), pack_(std::move(pack)) { load(); }

std::vector<std::string> TextureUse::reading(std::uint32_t sector, Time now) {
    if (open_ && (now - last_read_ > kNewVisit || now - began_ > kLongest)) learn();
    if (!open_) {
        open_ = true;
        ++visit_;
        began_ = now;
    }
    last_read_ = now;
    if (read_.size() < kPlacesAVisit && std::find(read_.begin(), read_.end(), sector) == read_.end()) read_.push_back(sector);
    std::vector<std::string> images;
    if (const auto place = places_.find(sector); place != places_.end()) {
        for (const auto &[image, times] : place->second.images) {
            if (times * 2 >= place->second.visits) images.push_back(names_[image]);
        }
    }
    return images;
}

void TextureUse::drawn(const std::string &image) {
    if (!open_ || image.find('\n') != std::string::npos) return;
    const auto [it, added] = numbers_.try_emplace(image, static_cast<std::uint32_t>(names_.size()));
    if (added) names_.push_back(image);
    drawn_.insert(it->second);
}

void TextureUse::tick(Time now) {
    if (open_ && (now - last_read_ > kSettled || now - began_ > kLongest)) learn();
}

void TextureUse::learn() {
    open_ = false;
    const std::vector<std::uint32_t> read = std::exchange(read_, {});
    const std::vector<std::uint32_t> drawn(drawn_.begin(), drawn_.end());
    drawn_.clear();
    if (drawn.empty()) return; // a menu, a movie: nothing of the pack
    count(read, drawn);
    if (file_.empty()) return;
    // Only this visit is written, after the others: it is little, and the game is being played.
    std::error_code ec;
    std::string text;
    if (!std::filesystem::exists(file_, ec)) {
        std::filesystem::create_directories(file_.parent_path(), ec);
        names_written_ = 0;
        text = kHeader + pack_ + '\n';
    }
    for (; names_written_ < names_.size(); ++names_written_) text += "i " + names_[names_written_] + '\n';
    text += visit_line(read, drawn);
    std::ofstream(file_, std::ios::binary | std::ios::app) << text;
}

void TextureUse::count(const std::vector<std::uint32_t> &read, const std::vector<std::uint32_t> &drawn) {
    for (const std::uint32_t sector : read) {
        Place &place = places_[sector];
        if (place.visits >= kVisitsKept) {
            place.visits /= 2;
            for (auto &[image, times] : place.images) times /= 2;
            std::erase_if(place.images, [](const auto &image) { return image.second == 0; });
        }
        ++place.visits;
        for (const std::uint32_t image : drawn) {
            if (const auto it = place.images.find(image); it != place.images.end()) ++it->second;
            else if (place.images.size() < kImagesAPlace) place.images.emplace(image, 1u);
        }
    }
}

// The file: the header, then the images ("i <name>", numbered as they come) and the visits ("v <sectors> ; <images>").
void TextureUse::load() {
    if (file_.empty()) return;
    std::deque<std::pair<std::vector<std::uint32_t>, std::vector<std::uint32_t>>> visits;
    std::size_t found = 0;
    bool ours = false;
    {
        std::ifstream in(file_, std::ios::binary);
        std::string line;
        ours = in && std::getline(in, line) && line == kHeader + pack_;
        while (ours && std::getline(in, line)) {
            if (line.starts_with("i ")) {
                numbers_.try_emplace(line.substr(2), static_cast<std::uint32_t>(names_.size()));
                names_.push_back(line.substr(2));
            } else if (line.starts_with("v ")) {
                std::vector<std::uint32_t> read, drawn;
                std::istringstream words(line.substr(2));
                std::string word;
                bool images = false;
                while (words >> word) {
                    if (word == ";") {
                        images = true;
                        continue;
                    }
                    std::uint32_t n = 0;
                    if (std::from_chars(word.data(), word.data() + word.size(), n).ec != std::errc{}) continue;
                    if (!images) read.push_back(n);
                    else if (n < names_.size()) drawn.push_back(n);
                }
                visits.emplace_back(std::move(read), std::move(drawn));
                if (visits.size() > kVisitsInFile) visits.pop_front();
                ++found;
            }
        }
    }
    names_written_ = names_.size();
    for (const auto &[read, drawn] : visits) count(read, drawn);
    std::error_code ec;
    if (!ours) {
        std::filesystem::remove(file_, ec); // another pack's, or damaged: begun again
    } else if (found >= kVisitsInFile * 2) { // the oldest go
        std::filesystem::path temp = file_;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << kHeader << pack_ << '\n';
            for (const std::string &name : names_) out << "i " << name << '\n';
            for (const auto &[read, drawn] : visits) out << visit_line(read, drawn);
            if (!out) return;
        }
        std::filesystem::rename(temp, file_, ec);
    }
}

} // namespace mhf::host
