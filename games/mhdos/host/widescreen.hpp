#pragma once

// The wide view (widescreen.cpp).

namespace mhf::mhdos {

// How much wider than 4:3 the picture is shown: 1 is the game's own view. Any thread, at any time.
void set_wide(float stretch);

} // namespace mhf::mhdos
