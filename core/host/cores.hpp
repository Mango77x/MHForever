#pragma once

// Which of the processor's cores a thread runs on, and how fast.

namespace mhf::host {

enum class Cores { Fast, Any, Background };

// Says what the calling thread is: Fast, one a picture waits for (the game's, the drawing one and those that share its work);
// Any, background work. On a phone, threads start with the cores of the one that starts them: background work asks for Any
// back; Background, the same and behind the rest, for several threads that keep the processor busy. Without this, a system may take both for programs that can wait (cores.cpp).
void use_cores(Cores cores);

} // namespace mhf::host
