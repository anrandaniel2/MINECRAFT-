// Voxel collision for the local player and other moving boxes.
//
// Resolution is axis-separated (Y first, then X and Z), which is what makes a player slide along a
// wall instead of stopping dead, and what makes stepping onto a single block work. Movement is
// substepped so a fast fall cannot tunnel through a floor.
#pragma once

#include <cstdint>
#include <vector>

#include "obsidian/math/geom.hpp"
#include "obsidian/math/vec.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::sim {

// Dimensions Bedrock uses for the local player's collision shape.
inline constexpr float kPlayerWidth = 0.6f;
inline constexpr float kPlayerHeight = 1.8f;
inline constexpr float kPlayerSneakHeight = 1.5f;
inline constexpr float kPlayerEyeHeight = 1.62f;
inline constexpr float kPlayerSneakEyeHeight = 1.32f;

// Solid block boxes overlapping `area`, inflated by `inflate` on every axis.
[[nodiscard]] std::vector<math::Aabb> solid_boxes(const world::World& world, const math::Aabb& area,
                                                  float inflate = 0.0f);

struct MoveResult {
    math::Vec3 position;
    bool hit_x = false;
    bool hit_y = false;
    bool hit_z = false;
    bool on_ground = false;
    bool step_blocked = false;
};

// Moves a player box (min corner, `kPlayerWidth` square and `height` tall) by `delta`.
[[nodiscard]] MoveResult move_box(const world::World& world, math::Vec3 min_corner, math::Vec3 delta,
                                  float height = kPlayerHeight);

[[nodiscard]] bool collides(const world::World& world, math::Vec3 min_corner, float width,
                            float height);

}  // namespace obsidian::sim
