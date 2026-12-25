#include "obsidian/sim/interaction.hpp"

#include <cmath>

#include "obsidian/sim/collision.hpp"

namespace obsidian::sim {

RayHit raycast(const world::World& world, math::Vec3 origin, math::Vec3 direction,
               float max_distance) {
    RayHit result;
    const float length = math::length(direction);
    if (length <= 0.0f || max_distance <= 0.0f) {
        return result;
    }
    const math::Vec3 dir = direction / length;

    std::int32_t voxel_x = static_cast<std::int32_t>(std::floor(origin.x));
    std::int32_t voxel_y = static_cast<std::int32_t>(std::floor(origin.y));
    std::int32_t voxel_z = static_cast<std::int32_t>(std::floor(origin.z));
    const std::int32_t step_x = dir.x > 0.0f ? 1 : (dir.x < 0.0f ? -1 : 0);
    const std::int32_t step_y = dir.y > 0.0f ? 1 : (dir.y < 0.0f ? -1 : 0);
    const std::int32_t step_z = dir.z > 0.0f ? 1 : (dir.z < 0.0f ? -1 : 0);

    // Distance along the ray to the next voxel boundary on each axis, and the per-voxel stride.
    constexpr float kInfinity = 1e30f;
    auto boundary = [](float start, float step) {
        if (step == 0.0f) {
            return kInfinity;
        }
        const float cell = std::floor(start) + (step > 0.0f ? 1.0f : 0.0f);
        return (cell - start) / step;
    };
    float t_max_x = boundary(origin.x, dir.x);
    float t_max_y = boundary(origin.y, dir.y);
    float t_max_z = boundary(origin.z, dir.z);
    const float t_delta_x = dir.x == 0.0f ? kInfinity : std::abs(1.0f / dir.x);
    const float t_delta_y = dir.y == 0.0f ? kInfinity : std::abs(1.0f / dir.y);
    const float t_delta_z = dir.z == 0.0f ? kInfinity : std::abs(1.0f / dir.z);

    float distance = 0.0f;
    // A ray that starts inside a block hits it immediately (vanilla behaviour for liquids is
    // handled by the block query below).
    for (int guard = 0; guard < 512; ++guard) {
        const math::Vec3i cell{voxel_x, voxel_y, voxel_z};
        const world::BlockState state = world.block(cell);
        const world::BlockDefinition& definition = world.registry().find(state.id);
        if (state.id != world::kAirBlock && !definition.liquid) {
            result.hit = true;
            result.block = cell;
            result.distance = distance;
            // Entering face is the opposite of the axis that just advanced; the initial hit uses
            // the dominant ray axis.
            if (distance == 0.0f) {
                const float ax = std::abs(dir.x);
                const float ay = std::abs(dir.y);
                const float az = std::abs(dir.z);
                if (ay >= ax && ay >= az) {
                    result.face = dir.y > 0.0f ? world::kFaceNegativeY : world::kFacePositiveY;
                } else if (ax >= az) {
                    result.face = dir.x > 0.0f ? world::kFaceNegativeX : world::kFacePositiveX;
                } else {
                    result.face = dir.z > 0.0f ? world::kFaceNegativeZ : world::kFacePositiveZ;
                }
            }
            return result;
        }
        if (t_max_x < t_max_y && t_max_x < t_max_z) {
            distance = t_max_x;
            t_max_x += t_delta_x;
            voxel_x += step_x;
            result.face = step_x > 0 ? world::kFaceNegativeX : world::kFacePositiveX;
        } else if (t_max_y < t_max_z) {
            distance = t_max_y;
            t_max_y += t_delta_y;
            voxel_y += step_y;
            result.face = step_y > 0 ? world::kFaceNegativeY : world::kFacePositiveY;
        } else {
            distance = t_max_z;
            t_max_z += t_delta_z;
            voxel_z += step_z;
            result.face = step_z > 0 ? world::kFaceNegativeZ : world::kFacePositiveZ;
        }
        if (distance > max_distance) {
            return RayHit{};
        }
    }
    return RayHit{};
}

InteractionResult place_block(world::World& world, const RayHit& hit, world::BlockState state,
                              math::Vec3 player_position, float player_height) {
    if (!hit.hit) {
        return InteractionResult{};
    }
    const math::Vec3i target = hit.block + world::face_normal(hit.face);
    if (world.block(target).id != world::kAirBlock) {
        return InteractionResult{};
    }
    const math::Aabb player_box{player_position, player_position + math::Vec3{kPlayerWidth,
                                                                             player_height,
                                                                             kPlayerWidth}};
    if (!world.registry().is_solid(state)) {
        // Non-solid blocks cannot trap the player, so only the occupancy check applies.
    } else if (player_box.intersects(math::Aabb::from_block(target.x, target.y, target.z))) {
        return InteractionResult{};
    }
    const world::BlockState previous = world.block(target);
    if (!world.set_block(target, state)) {
        return InteractionResult{};
    }
    return InteractionResult{true, target, previous, state};
}

InteractionResult break_block(world::World& world, const RayHit& hit) {
    if (!hit.hit) {
        return InteractionResult{};
    }
    const world::BlockState previous = world.block(hit.block);
    if (previous.id == world::kAirBlock || previous.id == world::kBedrockBlock) {
        return InteractionResult{};
    }
    const world::BlockState next{world::kAirBlock, 0};
    if (!world.set_block(hit.block, next)) {
        return InteractionResult{};
    }
    return InteractionResult{true, hit.block, previous, next};
}

}  // namespace obsidian::sim
