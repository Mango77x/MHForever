#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The graphics cards of a PC with more than one, and which of them the games get. OpenGL cannot choose on Windows: it draws
// with the card the system gives the program. The games ask for the faster one (core/host/sdl_host.cpp); what the player
// chooses instead goes to Windows' own setting for each program (Settings > System > Display > Graphics).
namespace mhf::launcher::graphics {

// The names, the faster first, as Windows orders them. Empty anywhere but Windows, and where Windows cannot tell.
// MHF_GRAPHICS_CARDS="one|other" stands for them, to try this on a PC with one card.
const std::vector<std::string> &cards();

// The launcher's graphicsCard setting: "auto" (nothing is written), "high" or "low".
inline constexpr std::string_view kChoices[] = {"auto", "high", "low"};

// What Windows keeps for a program ("SwapEffectUpgradeEnable=1;GpuPreference=2;") with this choice in it; the rest stays.
std::string with_choice(std::string_view kept, std::string_view choice);
// The choice in such a text: "auto" when it holds none.
std::string choice_in(std::string_view kept);

// Gives `program` this choice. "auto" leaves alone what the player may have set in Windows. False when it cannot be written.
bool apply(const std::filesystem::path &program, std::string_view choice);
// The player went from `before` to "auto": takes away what apply() wrote for the programs in `folder`.
void take_back(const std::filesystem::path &folder, std::string_view before);

// Which of `known` a game's log says it drew with; empty when it names none of them.
std::string card_in_log(std::string_view log, const std::vector<std::string> &known);

} // namespace mhf::launcher::graphics
