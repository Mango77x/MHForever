#pragma once

// The words of the Gathering Hall's Felyne when it is a smith (hall_smithy.cpp): its own, then a page of ours.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::mhfu {

struct TalkPage {
    std::uint32_t type = 0; // 2 another page follows, 0 the last one
    std::string text;       // UTF-8, lines of at most 22 letters, 7 of them
};
inline constexpr std::uint32_t kTalkMore = 2, kTalkLast = 0;

// In the order of the game's languages: Japanese, English, German, French, Spanish, Italian.
inline constexpr std::array<std::string_view, 6> kHallSmithyWords{
    "今では鍛冶屋に\nなったニャ。\nご用は何かニャ？",
    "I'm a blacksmith now,\nnya! How can I help\nyou?",
    "Ich bin jetzt Schmied,\nmiau! Wie kann ich dir\nhelfen?",
    "Désormais, je suis\ndevenu forgeron.\nComment puis-je vous\naider ? Nya !",
    "¡Ahora soy herrero,\nnya! ¿En qué puedo\nayudarte?",
    "Adesso sono un fabbro,\nnya! Come posso\naiutarti?",
};

// A conversation as the game stores one: per page {u32 type, u32 offset of its text}, then the texts, each ended by a 0.
// Offsets are from the start. `own` is what the Felyne says anyway; our page comes after it, alone when it is empty.
inline std::vector<std::uint8_t> hall_smithy_talk(std::span<const TalkPage> own, std::string_view words) {
    std::vector<std::uint8_t> out(8 * (own.size() + 1));
    const auto put = [&](std::size_t at, std::uint32_t value) {
        for (std::size_t i = 0; i < 4; ++i) out[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
    };
    for (std::size_t page = 0; page <= own.size(); ++page) {
        const std::string_view text = page < own.size() ? std::string_view(own[page].text) : words;
        put(8 * page, page < own.size() ? kTalkMore : kTalkLast);
        put(8 * page + 4, static_cast<std::uint32_t>(out.size()));
        out.insert(out.end(), text.begin(), text.end());
        out.push_back(0);
    }
    return out;
}

} // namespace mhf::mhfu
