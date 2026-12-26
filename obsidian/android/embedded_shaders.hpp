#pragma once

#include <cstdint>
#include <vector>

namespace obsidian::render {

// Generated at build time from the same SPIR-V modules used by desktop tests.
// Android does not need an external shader directory or APK asset lookup.
const std::vector<std::uint8_t>& embedded_terrain_vertex_shader();
const std::vector<std::uint8_t>& embedded_terrain_fragment_shader();

}  // namespace obsidian::render
