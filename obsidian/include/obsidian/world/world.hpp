// World storage and block/light access.
//
// The world owns columns, answers block queries across column boundaries, and keeps the light
// engine fed. It deliberately has no rendering or networking knowledge: the streamer feeds it,
// the mesher reads it, and the renderer copies meshes out of it.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "obsidian/math/geom.hpp"
#include "obsidian/math/vec.hpp"
#include "obsidian/world/block.hpp"
#include "obsidian/world/chunk.hpp"
#include "obsidian/world/light.hpp"

namespace obsidian::world {

// Packs a column coordinate into a map key. Chunk coordinates fit in 26 bits each in practice.
[[nodiscard]] constexpr std::uint64_t column_key(std::int32_t x, std::int32_t z) noexcept {
    const auto ux = static_cast<std::uint64_t>(static_cast<std::uint32_t>(x));
    const auto uz = static_cast<std::uint64_t>(static_cast<std::uint32_t>(z));
    return (ux << 32u) | uz;
}

class World {
public:
    explicit World(const BlockRegistry& registry);

    [[nodiscard]] const BlockRegistry& registry() const noexcept { return registry_; }

    [[nodiscard]] ChunkColumn* column(std::int32_t x, std::int32_t z) noexcept;
    [[nodiscard]] const ChunkColumn* column(std::int32_t x, std::int32_t z) const noexcept;
    ChunkColumn& ensure_column(std::int32_t x, std::int32_t z);
    bool remove_column(std::int32_t x, std::int32_t z);
    [[nodiscard]] std::size_t column_count() const noexcept { return columns_.size(); }
    [[nodiscard]] bool has_column(std::int32_t x, std::int32_t z) const noexcept;

    template <typename Fn>
    void for_each_column(Fn&& fn) {
        for (auto& [key, column] : columns_) {
            (void)key;
            fn(*column);
        }
    }

    [[nodiscard]] BlockState block(math::Vec3i position) const noexcept;
    // Writes a block and schedules the light and mesh work it invalidates. Returns true when the
    // stored state changed.
    bool set_block(math::Vec3i position, BlockState state);
    // Writes without touching lighting; the streamer uses it while decoding a column that will be
    // lit as a whole afterwards.
    bool set_block_raw(math::Vec3i position, BlockState state);

    [[nodiscard]] std::uint8_t sky_light(math::Vec3i position) const noexcept;
    [[nodiscard]] std::uint8_t block_light(math::Vec3i position) const noexcept;
    void set_sky_light(math::Vec3i position, std::uint8_t value);
    void set_block_light(math::Vec3i position, std::uint8_t value);

    [[nodiscard]] bool is_solid(math::Vec3i position) const noexcept;
    [[nodiscard]] bool is_opaque(math::Vec3i position) const noexcept;
    [[nodiscard]] bool is_air(math::Vec3i position) const noexcept;

    // Highest non-air block in a column, or kMinWorldY - 1 when empty.
    [[nodiscard]] std::int32_t highest_block(std::int32_t x, std::int32_t z) const noexcept;

    [[nodiscard]] LightEngine& light() noexcept { return light_; }
    [[nodiscard]] const LightEngine& light() const noexcept { return light_; }

    // Bumped by every block write; the renderer uses it to invalidate cached meshes.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    // Column positions ordered by distance from a centre, used by the streamer's request order.
    [[nodiscard]] std::vector<math::Vec3i> columns_by_distance(std::int32_t centre_x,
                                                              std::int32_t centre_z,
                                                              std::int32_t radius) const;

private:
    const BlockRegistry& registry_;
    std::unordered_map<std::uint64_t, std::unique_ptr<ChunkColumn>> columns_;
    LightEngine light_;
    std::uint64_t revision_ = 1;
};

// Deterministic local terrain. This is Obsidian's own generator for local worlds, benchmarks and
// golden terrain captures; it is not vanilla world generation and makes no parity claim.
class TerrainGenerator {
public:
    explicit TerrainGenerator(std::uint64_t seed) : seed_(seed) {}

    // Fills one column with terrain. The streamer calls this on a worker thread, so it must touch
    // nothing but `column`: shared world state, lighting included, belongs to the owning thread.
    void populate(ChunkColumn& column) const;
    // Adds trees and other features that cross column borders; called once neighbours exist.
    // Writes blocks, so it has to run on the world's owning thread (lighting lives there).
    void decorate(World& world, ChunkColumn& column) const;

private:
    [[nodiscard]] float height_at(std::int32_t world_x, std::int32_t world_z) const;
    [[nodiscard]] float hash2(std::int32_t x, std::int32_t z) const;

    std::uint64_t seed_;
};

}  // namespace obsidian::world
