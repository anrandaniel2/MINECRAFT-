#include "obsidian/world/light.hpp"

#include <algorithm>
#include <array>
#include <thread>

#include "obsidian/base/log.hpp"

#include "obsidian/world/world.hpp"

namespace obsidian::world {
namespace {

constexpr std::array<math::Vec3i, 6> kNeighbours{{{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                                 {0, -1, 0}, {0, 0, 1},  {0, 0, -1}}};

std::uint8_t light_of(const World& world, math::Vec3i position, LightChannel channel) {
    return channel == LightChannel::Sky ? world.sky_light(position) : world.block_light(position);
}

void store(World& world, math::Vec3i position, LightChannel channel, std::uint8_t value) {
    if (channel == LightChannel::Sky) {
        world.set_sky_light(position, value);
    } else {
        world.set_block_light(position, value);
    }
}

}  // namespace

LightEngine::LightEngine() : owner_(std::this_thread::get_id()) {}

void LightEngine::assert_owner_thread(const char* entry) const {
#if !defined(NDEBUG)
    if (owner_ != std::this_thread::get_id()) {
        OBS_ERROR("world", "LightEngine::%s called off the owning thread", entry);
        OBS_DEBUG_BREAK();
    }
#else
    (void)entry;
#endif
}

void LightEngine::clear() {
    assert_owner_thread("clear");
    add_queue_.clear();
    remove_queue_.clear();
    dirty_columns_.clear();
}

void LightEngine::mark_dirty(math::Vec3i position) {
    const auto chunk_x = static_cast<std::uint32_t>(math::floor_div(position.x, kSectionSize));
    const auto chunk_z = static_cast<std::uint32_t>(math::floor_div(position.z, kSectionSize));
    dirty_columns_.insert((static_cast<std::uint64_t>(chunk_x) << 32u) | chunk_z);
}

std::vector<math::Vec3i> LightEngine::take_dirty_columns() {
    assert_owner_thread("take_dirty_columns");
    std::vector<math::Vec3i> columns;
    columns.reserve(dirty_columns_.size());
    for (const std::uint64_t key : dirty_columns_) {
        columns.push_back(math::Vec3i{static_cast<std::int32_t>(key >> 32u), 0,
                                      static_cast<std::int32_t>(key & 0xffffffffu)});
    }
    std::sort(columns.begin(), columns.end(), [](const math::Vec3i& a, const math::Vec3i& b) {
        return a.x != b.x ? a.x < b.x : a.z < b.z;
    });
    dirty_columns_.clear();
    return columns;
}

void LightEngine::seed(World& world, math::Vec3i position, LightChannel channel,
                       std::uint8_t level) {
    assert_owner_thread("seed");
    if (light_of(world, position, channel) >= level) {
        return;
    }
    store(world, position, channel, level);
    mark_dirty(position);
    add_queue_.push_back(Node{position, level, channel});
}

void LightEngine::initialize_column(World& world, ChunkColumn& column) {
    assert_owner_thread("initialize_column");
    const math::Vec3i base = column.position();
    // Lowest y that received open-sky light, per (x, z); kMaxWorldY + 1 when the column is covered
    // from the top. This is the height map the frontier below is derived from.
    std::array<std::int32_t, kSectionSize * kSectionSize> sky_top{};
    sky_top.fill(kMaxWorldY + 1);

    // Full skylight above the surface, then let propagation darken what the overhangs shade.
    for (std::int32_t x = 0; x < kSectionSize; ++x) {
        for (std::int32_t z = 0; z < kSectionSize; ++z) {
            std::int32_t y = kMaxWorldY;
            std::uint8_t level = 15;
            for (; y >= kMinWorldY; --y) {
                const BlockState state = column.get(x, y, z);
                if (world.registry().is_opaque(state)) {
                    break;
                }
                column.set_sky_light(x, y, z, level);
                // Light travelling straight down through open air does not fade (that is what
                // makes a roof cast a sharp shadow); it only loses the block's own attenuation.
                // Decrementing every step turned the whole sky into level 1, so every face the
                // mesher saw was lit at 1/15 and the terrain rendered almost black.
                const std::uint8_t attenuation = world.registry().find(state.id).light_attenuation;
                if (attenuation >= 15) {
                    break;
                }
                sky_top[static_cast<std::size_t>(z * kSectionSize + x)] = y;
                level = level > attenuation ? static_cast<std::uint8_t>(level - attenuation) : 0;
            }
            // Emitters inside the column seed the block channel.
            for (y = kMinWorldY; y <= kMaxWorldY; ++y) {
                const BlockState state = column.get(x, y, z);
                const std::uint8_t emission = world.registry().find(state.id).light_emission;
                if (emission > 0) {
                    // column.position() is already a block coordinate (ensure_column multiplies by
                    // kSectionSize), so adding the local offset gives the world position. Scaling
                    // it again queued every emitter and sky seed sixteen chunks away.
                    const math::Vec3i world_pos{base.x + x, y, base.z + z};
                    if (column.block_light(x, y, z) < emission) {
                        column.set_block_light(x, y, z, emission);
                        add_queue_.push_back(Node{world_pos, emission, LightChannel::Block});
                    }
                }
            }
        }
    }

    // Queue only the frontier. Every open-air cell already holds its final level, so queueing all
    // of them put the whole air volume (~64k nodes for one column, ~28 ms) through propagation; the
    // per-tick budget could never drain that, columns were meshed before their light arrived, and
    // the terrain rendered almost black. What still needs work is the boundary between lit and
    // shaded cells: the shaded pockets next to open sky, which the frontier below finds from the
    // per-column sky_top height map instead of comparing every cell.
    const auto queue_sky_band = [&](std::int32_t x, std::int32_t z, std::int32_t y_begin,
                                    std::int32_t y_end) {
        for (std::int32_t y = y_begin; y < y_end; ++y) {
            const std::uint8_t level = column.sky_light(x, y, z);
            if (level > 1) {
                add_queue_.push_back(
                    Node{math::Vec3i{base.x + x, y, base.z + z}, level, LightChannel::Sky});
            }
        }
    };
    for (std::int32_t x = 0; x < kSectionSize; ++x) {
        for (std::int32_t z = 0; z < kSectionSize; ++z) {
            const auto index = static_cast<std::size_t>(z * kSectionSize + x);
            const std::int32_t own = sky_top[index];
            // A neighbour whose sky starts higher is covered by a roof, so the cells between the
            // two heights on the open side are the ones that can light it.
            if (x + 1 < kSectionSize) {
                const std::int32_t other = sky_top[index + 1u];
                if (other > own) {
                    queue_sky_band(x, z, own, other);
                } else if (own > other) {
                    queue_sky_band(x + 1, z, other, own);
                }
            }
            if (z + 1 < kSectionSize) {
                const std::int32_t other = sky_top[index + kSectionSize];
                if (other > own) {
                    queue_sky_band(x, z, own, other);
                } else if (own > other) {
                    queue_sky_band(x, z + 1, other, own);
                }
            }
            // Translucent blocks (water, leaves) and ceilings of the same column: the lowest lit
            // cell of a run is the only one that can push light further down.
            if (own <= kMaxWorldY && own - 1 >= kMinWorldY &&
                !world.registry().is_opaque(column.get(x, own - 1, z)) &&
                column.sky_light(x, own - 1, z) < column.sky_light(x, own, z)) {
                queue_sky_band(x, z, own, own + 1);
            }
            // Across the column border the height map does not apply: ask the world, which knows
            // the neighbour's light (and reports open sky for a column that is not loaded yet).
            if (x == 0 || x == kSectionSize - 1 || z == 0 || z == kSectionSize - 1) {
                const std::int32_t begin = own <= kMaxWorldY ? own : kMinWorldY;
                for (std::int32_t y = begin; y <= kMaxWorldY; ++y) {
                    const std::uint8_t level = column.sky_light(x, y, z);
                    if (level <= 1) {
                        continue;
                    }
                    const math::Vec3i world_pos{base.x + x, y, base.z + z};
                    bool needed = false;
                    if (x == 0) {
                        needed = world.sky_light(world_pos + math::Vec3i{-1, 0, 0}) < level;
                    }
                    if (!needed && x == kSectionSize - 1) {
                        needed = world.sky_light(world_pos + math::Vec3i{1, 0, 0}) < level;
                    }
                    if (!needed && z == 0) {
                        needed = world.sky_light(world_pos + math::Vec3i{0, 0, -1}) < level;
                    }
                    if (!needed && z == kSectionSize - 1) {
                        needed = world.sky_light(world_pos + math::Vec3i{0, 0, 1}) < level;
                    }
                    if (needed) {
                        add_queue_.push_back(Node{world_pos, level, LightChannel::Sky});
                    }
                }
            }
        }
    }
    column.bump_version();
}

void LightEngine::remove_light(World& world, math::Vec3i position, LightChannel channel) {
    assert_owner_thread("remove_light");
    const std::uint8_t current = light_of(world, position, channel);
    if (current == 0) {
        return;
    }
    store(world, position, channel, 0);
    mark_dirty(position);
    remove_queue_.push_back(Node{position, current, channel});
}

void LightEngine::on_block_changed(World& world, math::Vec3i position) {
    assert_owner_thread("on_block_changed");
    const BlockState state = world.block(position);
    const BlockDefinition& definition = world.registry().find(state.id);

    // Sky channel: an opaque block casts an opaque shadow down its column, a transparent one lets
    // the neighbours' light back in.
    if (definition.opaque) {
        std::int32_t y = position.y;
        while (y >= kMinWorldY && world.sky_light(math::Vec3i{position.x, y, position.z}) > 0) {
            remove_light(world, math::Vec3i{position.x, y, position.z}, LightChannel::Sky);
            if (y - 1 >= kMinWorldY &&
                world.registry().is_opaque(world.block(math::Vec3i{position.x, y - 1, position.z}))) {
                break;
            }
            --y;
        }
    }
    for (const math::Vec3i& offset : kNeighbours) {
        const math::Vec3i neighbour = position + offset;
        const std::uint8_t sky = light_of(world, neighbour, LightChannel::Sky);
        if (sky > 1) {
            add_queue_.push_back(Node{neighbour, sky, LightChannel::Sky});
        }
        const std::uint8_t block_light = light_of(world, neighbour, LightChannel::Block);
        if (block_light > 1) {
            add_queue_.push_back(Node{neighbour, block_light, LightChannel::Block});
        }
    }
    if (definition.light_emission > 0) {
        seed(world, position, LightChannel::Block, definition.light_emission);
    }
    if (definition.opaque) {
        remove_light(world, position, LightChannel::Block);
    }
    // The changed block can also be lit by its own column's sky if it became transparent.
    if (!definition.opaque) {
        const std::uint8_t above = light_of(world, math::Vec3i{position.x, position.y + 1,
                                                              position.z},
                                            LightChannel::Sky);
        if (above > 1) {
            add_queue_.push_back(
                Node{position, static_cast<std::uint8_t>(above - 1), LightChannel::Sky});
        }
    }
}

void LightEngine::spread(World& world, std::uint32_t max_nodes) {
    assert_owner_thread("spread");
    std::uint32_t processed = 0;
    // Removal pass: darken the region before re-lighting it.
    while (!remove_queue_.empty() && processed < max_nodes) {
        const Node node = remove_queue_.back();
        remove_queue_.pop_back();
        ++processed;
        for (const math::Vec3i& offset : kNeighbours) {
            const math::Vec3i neighbour = node.position + offset;
            if (neighbour.y < kMinWorldY || neighbour.y > kMaxWorldY) {
                continue;
            }
            const std::uint8_t level = light_of(world, neighbour, node.channel);
            if (level == 0) {
                continue;
            }
            if (level < node.level) {
                store(world, neighbour, node.channel, 0);
                mark_dirty(neighbour);
                remove_queue_.push_back(Node{neighbour, level, node.channel});
            } else if (level >= node.level) {
                add_queue_.push_back(Node{neighbour, level, node.channel});
            }
        }
    }

    // Addition pass: brighten neighbours that can still gain light.
    while (!add_queue_.empty() && processed < max_nodes) {
        const Node node = add_queue_.back();
        add_queue_.pop_back();
        ++processed;
        if (node.level <= 1) {
            continue;
        }
        for (const math::Vec3i& offset : kNeighbours) {
            const math::Vec3i neighbour = node.position + offset;
            if (neighbour.y < kMinWorldY || neighbour.y > kMaxWorldY) {
                continue;
            }
            const BlockState state = world.block(neighbour);
            const BlockDefinition& definition = world.registry().find(state.id);
            if (definition.opaque && definition.light_attenuation >= 15) {
                continue;
            }
            // Skylight travelling straight down keeps its level; every other step loses one.
            const std::uint8_t attenuation =
                node.channel == LightChannel::Sky && offset == math::Vec3i{0, -1, 0} &&
                        definition.light_attenuation >= 15
                    ? 1
                    : (definition.light_attenuation >= 15 ? 1 : definition.light_attenuation);
            const std::uint8_t candidate =
                static_cast<std::uint8_t>(node.level - attenuation);
            if (light_of(world, neighbour, node.channel) >= candidate) {
                continue;
            }
            store(world, neighbour, node.channel, candidate);
            mark_dirty(neighbour);
            add_queue_.push_back(Node{neighbour, candidate, node.channel});
        }
    }
    processed_ += processed;
}

void LightEngine::process(World& world, std::uint32_t max_nodes) {
    assert_owner_thread("process");
    spread(world, max_nodes);
}

}  // namespace obsidian::world
