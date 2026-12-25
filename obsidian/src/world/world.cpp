#include "obsidian/world/world.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::world {

World::World(const BlockRegistry& registry) : registry_(registry) {}

ChunkColumn* World::column(std::int32_t x, std::int32_t z) noexcept {
    const auto found = columns_.find(column_key(x, z));
    return found == columns_.end() ? nullptr : found->second.get();
}

const ChunkColumn* World::column(std::int32_t x, std::int32_t z) const noexcept {
    const auto found = columns_.find(column_key(x, z));
    return found == columns_.end() ? nullptr : found->second.get();
}

bool World::has_column(std::int32_t x, std::int32_t z) const noexcept {
    return columns_.find(column_key(x, z)) != columns_.end();
}

ChunkColumn& World::ensure_column(std::int32_t x, std::int32_t z) {
    const std::uint64_t key = column_key(x, z);
    const auto found = columns_.find(key);
    if (found != columns_.end()) {
        return *found->second;
    }
    auto column = std::make_unique<ChunkColumn>(math::Vec3i{x * kSectionSize, 0, z * kSectionSize});
    ChunkColumn& reference = *column;
    columns_.emplace(key, std::move(column));
    ++revision_;
    return reference;
}

bool World::remove_column(std::int32_t x, std::int32_t z) {
    const auto erased = columns_.erase(column_key(x, z));
    if (erased > 0) {
        ++revision_;
        return true;
    }
    return false;
}

BlockState World::block(math::Vec3i position) const noexcept {
    if (position.y < kMinWorldY || position.y > kMaxWorldY) {
        return BlockState{};
    }
    const std::int32_t column_x = math::floor_div(position.x, kSectionSize);
    const std::int32_t column_z = math::floor_div(position.z, kSectionSize);
    const ChunkColumn* target = column(column_x, column_z);
    if (target == nullptr) {
        return BlockState{};
    }
    return target->get(math::floor_mod(position.x, kSectionSize), position.y,
                       math::floor_mod(position.z, kSectionSize));
}

bool World::set_block(math::Vec3i position, BlockState state) {
    if (!set_block_raw(position, state)) {
        return false;
    }
    light_.on_block_changed(*this, position);
    return true;
}

bool World::set_block_raw(math::Vec3i position, BlockState state) {
    if (position.y < kMinWorldY || position.y > kMaxWorldY) {
        return false;
    }
    const std::int32_t column_x = math::floor_div(position.x, kSectionSize);
    const std::int32_t column_z = math::floor_div(position.z, kSectionSize);
    ChunkColumn& target = ensure_column(column_x, column_z);
    const bool changed = target.set(math::floor_mod(position.x, kSectionSize), position.y,
                                    math::floor_mod(position.z, kSectionSize), state);
    if (changed) {
        ++revision_;
    }
    return changed;
}

std::uint8_t World::sky_light(math::Vec3i position) const noexcept {
    if (position.y > kMaxWorldY) {
        return 15;
    }
    if (position.y < kMinWorldY) {
        return 0;
    }
    const ChunkColumn* target = column(math::floor_div(position.x, kSectionSize),
                                       math::floor_div(position.z, kSectionSize));
    if (target == nullptr) {
        return 15;
    }
    return target->sky_light(math::floor_mod(position.x, kSectionSize), position.y,
                             math::floor_mod(position.z, kSectionSize));
}

std::uint8_t World::block_light(math::Vec3i position) const noexcept {
    if (position.y < kMinWorldY || position.y > kMaxWorldY) {
        return 0;
    }
    const ChunkColumn* target = column(math::floor_div(position.x, kSectionSize),
                                       math::floor_div(position.z, kSectionSize));
    if (target == nullptr) {
        return 0;
    }
    return target->block_light(math::floor_mod(position.x, kSectionSize), position.y,
                               math::floor_mod(position.z, kSectionSize));
}

void World::set_sky_light(math::Vec3i position, std::uint8_t value) {
    // Light for a column that is not loaded is dropped rather than creating it: a column that only
    // ever held light reads as resident to the streamer, so it would never be produced and the
    // terrain there stayed a hole. The column is seeded again when it actually arrives.
    ChunkColumn* target =
        column(math::floor_div(position.x, kSectionSize), math::floor_div(position.z, kSectionSize));
    if (target == nullptr) {
        return;
    }
    target->set_sky_light(math::floor_mod(position.x, kSectionSize), position.y,
                          math::floor_mod(position.z, kSectionSize), value);
}

void World::set_block_light(math::Vec3i position, std::uint8_t value) {
    // Same rule as set_sky_light: never invent a column for a light write.
    ChunkColumn* target =
        column(math::floor_div(position.x, kSectionSize), math::floor_div(position.z, kSectionSize));
    if (target == nullptr) {
        return;
    }
    target->set_block_light(math::floor_mod(position.x, kSectionSize), position.y,
                            math::floor_mod(position.z, kSectionSize), value);
}

bool World::is_solid(math::Vec3i position) const noexcept {
    return registry_.is_solid(block(position));
}

bool World::is_opaque(math::Vec3i position) const noexcept {
    return registry_.is_opaque(block(position));
}

bool World::is_air(math::Vec3i position) const noexcept {
    return block(position).id == kAirBlock;
}

std::int32_t World::highest_block(std::int32_t x, std::int32_t z) const noexcept {
    const ChunkColumn* target = column(math::floor_div(x, kSectionSize),
                                       math::floor_div(z, kSectionSize));
    if (target == nullptr) {
        return kMinWorldY - 1;
    }
    const std::int32_t local_x = math::floor_mod(x, kSectionSize);
    const std::int32_t local_z = math::floor_mod(z, kSectionSize);
    for (std::int32_t y = kMaxWorldY; y >= kMinWorldY; --y) {
        if (target->get(local_x, y, local_z).id != kAirBlock) {
            return y;
        }
    }
    return kMinWorldY - 1;
}

std::vector<math::Vec3i> World::columns_by_distance(std::int32_t centre_x, std::int32_t centre_z,
                                                    std::int32_t radius) const {
    std::vector<math::Vec3i> positions;
    const std::int32_t diameter = radius * 2 + 1;
    positions.reserve(static_cast<std::size_t>(diameter * diameter));
    for (std::int32_t dz = -radius; dz <= radius; ++dz) {
        for (std::int32_t dx = -radius; dx <= radius; ++dx) {
            if (dx * dx + dz * dz > radius * radius + radius) {
                continue;
            }
            positions.push_back(math::Vec3i{centre_x + dx, 0, centre_z + dz});
        }
    }
    std::sort(positions.begin(), positions.end(),
              [](const math::Vec3i& a, const math::Vec3i& b) {
                  return a.x * a.x + a.z * a.z < b.x * b.x + b.z * b.z;
              });
    return positions;
}

// ---------------------------------------------------------------------------------------------
// TerrainGenerator: value-noise hills with dirt/stone strata. Deterministic per seed, cheap enough
// to fill a column on a worker thread, and stable across platforms (no floating point ordering
// differences, only contiguous float maths).
// ---------------------------------------------------------------------------------------------

float TerrainGenerator::hash2(std::int32_t x, std::int32_t z) const {
    std::uint64_t h = seed_ ^ (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) * 0x9e3779b97f4a7c15ull);
    h ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(z)) * 0xc2b2ae3d27d4eb4full;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= h >> 33;
    return static_cast<float>(h & 0xffffu) / 65535.0f;
}

float TerrainGenerator::height_at(std::int32_t world_x, std::int32_t world_z) const {
    // Two octaves of value noise, bilinearly interpolated on a 32-block lattice.
    constexpr float kScale = 1.0f / 32.0f;
    const float fx = static_cast<float>(world_x) * kScale;
    const float fz = static_cast<float>(world_z) * kScale;
    const auto x0 = static_cast<std::int32_t>(std::floor(fx));
    const auto z0 = static_cast<std::int32_t>(std::floor(fz));
    const float tx = fx - static_cast<float>(x0);
    const float tz = fz - static_cast<float>(z0);
    const float smooth_x = tx * tx * (3.0f - 2.0f * tx);
    const float smooth_z = tz * tz * (3.0f - 2.0f * tz);
    const float a = hash2(x0, z0);
    const float b = hash2(x0 + 1, z0);
    const float c = hash2(x0, z0 + 1);
    const float d = hash2(x0 + 1, z0 + 1);
    const float top = a + (b - a) * smooth_x;
    const float bottom = c + (d - c) * smooth_x;
    const float base = top + (bottom - top) * smooth_z;
    const float detail = hash2(world_x / 4, world_z / 4) * 0.25f;
    return 62.0f + base * 22.0f + detail * 6.0f;
}

void TerrainGenerator::populate(ChunkColumn& column) const {
    const math::Vec3i base = column.position();
    for (std::int32_t x = 0; x < kSectionSize; ++x) {
        for (std::int32_t z = 0; z < kSectionSize; ++z) {
            const std::int32_t world_x = base.x + x;
            const std::int32_t world_z = base.z + z;
            const auto surface = static_cast<std::int32_t>(height_at(world_x, world_z));
            for (std::int32_t y = kMinWorldY; y <= surface; ++y) {
                BlockId id = kStoneBlock;
                if (y == surface) {
                    id = surface < 64 ? kSandBlock : kGrassBlock;
                } else if (y > surface - 4) {
                    id = kDirtBlock;
                } else if (y < kMinWorldY + 2) {
                    id = kBedrockBlock;
                }
                column.set(x, y, z, BlockState{id, 0});
            }
            // Fill shallow depressions with water so the terrain exercises the translucent layer.
            for (std::int32_t y = surface + 1; y <= 63; ++y) {
                column.set(x, y, z, BlockState{kWaterBlock, 0});
            }
        }
    }
    column.bump_version();
    // Lighting is seeded by the streamer when it installs the column, on the frame thread: the
    // light engine keeps shared propagation queues, and a worker must not touch them. (Seeding it
    // here was a real crash: concurrent queue growth corrupted the heap and Scudo aborted.)
}

void TerrainGenerator::decorate(World& world, ChunkColumn& column) const {
    const math::Vec3i base = column.position();
    for (std::int32_t x = 0; x < kSectionSize; x += 4) {
        for (std::int32_t z = 0; z < kSectionSize; z += 4) {
            const std::int32_t world_x = base.x + x;
            const std::int32_t world_z = base.z + z;
            if (hash2(world_x * 7 + 3, world_z * 13 + 5) > 0.86f) {
                const auto surface =
                    static_cast<std::int32_t>(height_at(world_x, world_z));
                if (surface < 64) {
                    continue;
                }
                const math::Vec3i trunk{world_x, surface + 1, world_z};
                for (std::int32_t height = 0; height < 4; ++height) {
                    world.set_block(trunk + math::Vec3i{0, height, 0}, BlockState{kLogBlock, 0});
                }
                for (std::int32_t dx = -2; dx <= 2; ++dx) {
                    for (std::int32_t dz = -2; dz <= 2; ++dz) {
                        for (std::int32_t dy = 3; dy <= 5; ++dy) {
                            if (std::abs(dx) == 2 && std::abs(dz) == 2) {
                                continue;
                            }
                            world.set_block(trunk + math::Vec3i{dx, dy - 1, dz},
                                            BlockState{kLeavesBlock, 0});
                        }
                    }
                }
            }
        }
    }
}

}  // namespace obsidian::world
