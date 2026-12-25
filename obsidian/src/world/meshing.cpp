#include <obsidian/world/meshing.hpp>
#include <array>

namespace obsidian::world {
namespace {
struct Face {
    int x, y, z;
    std::array<std::array<int, 3>, 4> corners;
};
constexpr Face faces[] = {{1, 0, 0, {{{1, 0, 1}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1}}}},
                          {-1, 0, 0, {{{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}}}},
                          {0, 1, 0, {{{0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}}}},
                          {0, -1, 0, {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}}},
                          {0, 0, 1, {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}}},
                          {0, 0, -1, {{{1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {1, 1, 0}}}}};
} // namespace
Mesh mesh_section(const World& world, SectionKey key) {
    Mesh mesh;
    auto s = world.section(key);
    if (!s)
        return mesh;
    for (int x = 0; x < 16; ++x)
        for (int z = 0; z < 16; ++z)
            for (int y = 0; y < 16; ++y) {
                const auto block = s->palette.at(packed_index(x, y, z));
                if (block == kAir)
                    continue;
                for (const auto& face : faces) {
                    const Position p{key.x * 16 + x + face.x, key.y * 16 + y + face.y,
                                     key.z * 16 + z + face.z};
                    if (auto b = world.at(p); b && *b != kAir)
                        continue;
                    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
                    for (int i = 0; i < 4; ++i) {
                        auto c = face.corners[i];
                        const float l = face.y > 0    ? 1.f
                                        : face.y < 0  ? .65f
                                        : face.x != 0 ? .8f
                                                      : .9f;
                        mesh.vertices.push_back(
                            {{float(x + c[0]), float(y + c[1]), float(z + c[2])},
                             {float(face.x), float(face.y), float(face.z)},
                             {i == 0   ? 0.f
                              : i == 1 ? 1.f
                              : i == 2 ? 1.f
                                       : 0.f,
                              i == 0   ? 0.f
                              : i == 1 ? 0.f
                              : i == 2 ? 1.f
                                       : 1.f},
                             block,
                             l});
                    }
                    mesh.indices.insert(mesh.indices.end(),
                                        {base, base + 1, base + 2, base, base + 2, base + 3});
                }
            }
    return mesh;
}
} // namespace obsidian::world
