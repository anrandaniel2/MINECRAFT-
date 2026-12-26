#include "obsidian/sim/collision.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::sim {
namespace {

constexpr float kEpsilon = 1e-4f;
// Largest per-substep distance; keeps the swept tests correct at high speed.
constexpr float kMaxSubstep = 0.4f;

}  // namespace

std::vector<math::Aabb> solid_boxes(const world::World& world, const math::Aabb& area,
                                   float inflate) {
    std::vector<math::Aabb> boxes;
    if (area.is_empty()) {
        return boxes;
    }
    const math::Aabb expanded{area.min - math::Vec3{inflate}, area.max + math::Vec3{inflate}};
    const auto min_x = static_cast<std::int32_t>(std::floor(expanded.min.x));
    const auto min_y = static_cast<std::int32_t>(std::floor(expanded.min.y));
    const auto min_z = static_cast<std::int32_t>(std::floor(expanded.min.z));
    const auto max_x = static_cast<std::int32_t>(std::floor(expanded.max.x));
    const auto max_y = static_cast<std::int32_t>(std::floor(expanded.max.y));
    const auto max_z = static_cast<std::int32_t>(std::floor(expanded.max.z));
    for (std::int32_t y = min_y; y <= max_y; ++y) {
        for (std::int32_t z = min_z; z <= max_z; ++z) {
            for (std::int32_t x = min_x; x <= max_x; ++x) {
                const math::Vec3i position{x, y, z};
                const world::BlockState state = world.block(position);
                if (!world.registry().is_solid(state)) {
                    continue;
                }
                const float height = world.registry().find(state.id).collision_height;
                math::Aabb box = math::Aabb::from_block(x, y, z);
                box.max.y = box.min.y + height;
                if (box.intersects(expanded)) {
                    boxes.push_back(box);
                }
            }
        }
    }
    return boxes;
}

bool collides(const world::World& world, math::Vec3 min_corner, float width, float height) {
    const math::Aabb box{min_corner, min_corner + math::Vec3{width, height, width}};
    for (const math::Aabb& solid : solid_boxes(world, box)) {
        if (solid.intersects(box)) {
            return true;
        }
    }
    return false;
}

MoveResult move_box(const world::World& world, math::Vec3 min_corner, math::Vec3 delta,
                    float height) {
    MoveResult result;
    result.position = min_corner;

    const float distance = math::length(delta);
    int steps = 1;
    if (distance > kMaxSubstep) {
        steps = static_cast<int>(std::ceil(distance / kMaxSubstep));
    }
    const math::Vec3 step_delta = delta / static_cast<float>(steps);

    for (int step = 0; step < steps; ++step) {
        // Vertical first: gravity and jumping resolve before horizontal movement so a player on a
        // block edge still moves that tick.
        if (step_delta.y != 0.0f) {
            const math::Aabb box{result.position,
                                 result.position + math::Vec3{kPlayerWidth, height, kPlayerWidth}};
            const auto boxes = solid_boxes(world, box, std::abs(step_delta.y) + kEpsilon);
            float allowed = step_delta.y;
            for (const math::Aabb& solid : boxes) {
                const auto sweep = math::sweep_aabb(box, math::Vec3{0.0f, allowed, 0.0f}, solid);
                if (!sweep.hit) {
                    continue;
                }
                if (allowed < 0.0f && sweep.axis.y > 0.0f) {
                    allowed = std::max(allowed, solid.max.y - box.min.y);
                    result.on_ground = true;
                } else if (allowed > 0.0f && sweep.axis.y < 0.0f) {
                    allowed = std::min(allowed, solid.min.y - box.max.y - kEpsilon);
                }
                result.hit_y = true;
            }
            result.position.y += allowed;
        }

        for (int axis = 0; axis < 2; ++axis) {
            const bool is_x = axis == 0;
            const float move = is_x ? step_delta.x : step_delta.z;
            if (move == 0.0f) {
                continue;
            }
            const math::Aabb box{result.position,
                                 result.position + math::Vec3{kPlayerWidth, height, kPlayerWidth}};
            const auto boxes = solid_boxes(world, box, std::abs(move) + kEpsilon);
            float allowed = move;
            for (const math::Aabb& solid : boxes) {
                const math::Vec3 sweep_delta =
                    is_x ? math::Vec3{allowed, 0.0f, 0.0f} : math::Vec3{0.0f, 0.0f, allowed};
                const auto sweep = math::sweep_aabb(box, sweep_delta, solid);
                if (!sweep.hit) {
                    continue;
                }
                if (is_x) {
                    allowed = move > 0.0f ? std::min(allowed, solid.min.x - box.max.x - kEpsilon)
                                          : std::max(allowed, solid.max.x - box.min.x + kEpsilon);
                    result.hit_x = true;
                } else {
                    allowed = move > 0.0f ? std::min(allowed, solid.min.z - box.max.z - kEpsilon)
                                          : std::max(allowed, solid.max.z - box.min.z + kEpsilon);
                    result.hit_z = true;
                }
            }
            if (is_x) {
                result.position.x += allowed;
            } else {
                result.position.z += allowed;
            }
        }
    }

    if (result.on_ground && delta.y < 0.0f) {
        result.step_blocked = result.hit_x || result.hit_z;
    }
    return result;
}

}  // namespace obsidian::sim
