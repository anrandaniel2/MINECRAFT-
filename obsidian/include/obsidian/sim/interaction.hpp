// Block targeting: what the crosshair points at, and what breaking or placing does to it.
//
// The pick is a voxel DDA (Amanatides & Woo) so it costs the same whether the target is one block
// or twenty away, and it reports the face that was entered, which is what placement offsets.
#pragma once

#include <cstdint>

#include "obsidian/math/vec.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::sim {

struct RayHit {
    bool hit = false;
    math::Vec3i block{};
    world::Face face = world::kFacePositiveY;
    float distance = 0.0f;
};

// Casts a ray from `origin` along `direction` (normalised) up to `max_distance`. Liquids and air
// are passed through; anything else stops the ray.
[[nodiscard]] RayHit raycast(const world::World& world, math::Vec3 origin, math::Vec3 direction,
                             float max_distance);

struct InteractionResult {
    bool changed = false;
    math::Vec3i position{};
    world::BlockState previous{};
    world::BlockState current{};
};

// Places `state` on the face of the hit block. Refuses when the target cell is occupied or would
// intersect the player's box, which is what stops a player from sealing themselves in.
[[nodiscard]] InteractionResult place_block(world::World& world, const RayHit& hit,
                                            world::BlockState state, math::Vec3 player_position,
                                            float player_height);

// Breaks the hit block. Returns the previous state so the caller can drop an item or play a sound.
[[nodiscard]] InteractionResult break_block(world::World& world, const RayHit& hit);

}  // namespace obsidian::sim
