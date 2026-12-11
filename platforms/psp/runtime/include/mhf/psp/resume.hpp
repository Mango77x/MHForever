#pragma once

// Non-local returns (longjmp) into a recompiled function with many calls (docs/04-recompiler.md section 5). Its own header,
// not part of abi.hpp: only the generated files that need it depend on it.

#include "mhf/psp/abi.hpp"

#include <cstdint>
#include <span>

namespace mhf::psp::abi {

// A call came back with $ra somewhere else than after the call. When that address is one of `continuations` (the
// addresses after this function's calls, sorted), the interpreter runs the function from there until it returns to
// `caller` (its $ra at entry), with the stack it was called with (`caller_sp`). Otherwise the return is for a frame
// further out, and this one is left.
void resume(Runtime &rt, Context &ctx, std::span<const std::uint32_t> continuations, std::uint32_t caller, std::uint32_t caller_sp);

} // namespace mhf::psp::abi
