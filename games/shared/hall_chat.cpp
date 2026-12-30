#include "hall_chat.hpp"

#if defined(MHF_HAS_FRONTEND)
#include "psp_frontend.hpp"
#endif

namespace mhf::shared {

std::string hunter_name(psp::Runtime &rt, std::uint32_t game_sys, std::uint32_t offset) {
    std::string name;
    auto &m = rt.memory();
    if (game_sys == 0 || !m.contains(game_sys, 4)) return name;
    const std::uint32_t at = m.load32(game_sys) + offset;
    if (!m.contains(at, 16)) return name;
    for (std::uint32_t i = 0; i < 8; ++i) {
        const std::uint32_t c = m.load16(at + i * 2);
        if (c == 0) break;
        if (c < 0x20 || (c >= 0xD800 && c < 0xE000)) return {}; // not a name
        if (c < 0x80) {
            name.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            name.push_back(static_cast<char>(0xC0 | (c >> 6)));
            name.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            name.push_back(static_cast<char>(0xE0 | (c >> 12)));
            name.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            name.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return name;
}

#if defined(MHF_HAS_FRONTEND)
void offer_hall_chat(psp::Frontend &frontend, bool on) {
    frontend.offer_hall_chat(on);
    frontend.add_enhancement("Village and hall", {"hallChat", "Hall chat",
                             "Write to the hunters of your online hall with the T key, or from the Online tab. Their messages show in the corner.",
                             false, on ? 1 : 0, 0, 1, 1, "", [&frontend](int v) { frontend.offer_hall_chat(v != 0); }});
}
#endif

} // namespace mhf::shared
