#pragma once

#include <obsidian/world/chunk.hpp>
#include <array>
#include <vector>

namespace obsidian::world {

struct Vertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv{};
    std::uint32_t block{};
    float light{};
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
[[nodiscard]] Mesh mesh_section(const World& world, SectionKey section);

} // namespace obsidian::world
