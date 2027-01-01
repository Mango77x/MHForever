#pragma once

#include "json.hpp"
#include "source.hpp"
#include "../../mh4u/wiki/wiki.hpp"

namespace mhf::mh3u::wiki {

using mh4u::wiki::Result;
inline constexpr int kSchemaVersion = 3; // 2: the icons; 3: monster weaknesses

void write_items(Json &json, Source &source);
void write_equipment(Json &json, Source &source);
void write_quests(Json &json, Source &source);

// Only the European cartridge is mapped. Qualify calls: Input is shared with MH4U.
std::optional<Result> extract(const Input &input, std::uint32_t text_size);

} // namespace mhf::mh3u::wiki
