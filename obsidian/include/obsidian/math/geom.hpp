// Axis-aligned boxes, planes, rays and the view frustum used by culling and physics.
//
// Frustum planes are extracted from a view-projection matrix so the CPU culler, the shadow
// cascade culler and the occlusion pre-pass all test exactly the planes the GPU clips against.
#pragma once

#include <cstdint>
#include <limits>

#include "obsidian/math/mat.hpp"
#include "obsidian/math/vec.hpp"

namespace obsidian::math {

struct Aabb {
    Vec3 min;
    Vec3 max;

    [[nodiscard]] static constexpr Aabb empty() noexcept {
        constexpr float inf = std::numeric_limits<float>::infinity();
        return Aabb{Vec3{inf}, Vec3{-inf}};
    }

    [[nodiscard]] static constexpr Aabb from_center_half_extents(Vec3 center, Vec3 half) noexcept {
        return Aabb{center - half, center + half};
    }

    [[nodiscard]] constexpr bool is_empty() const noexcept {
        return min.x > max.x || min.y > max.y || min.z > max.z;
    }

    [[nodiscard]] constexpr Vec3 center() const noexcept { return (min + max) * 0.5f; }
    [[nodiscard]] constexpr Vec3 half_extents() const noexcept { return (max - min) * 0.5f; }
    [[nodiscard]] constexpr Vec3 extent() const noexcept { return max - min; }

    constexpr void expand(Vec3 point) noexcept {
        min.x = point.x < min.x ? point.x : min.x;
        min.y = point.y < min.y ? point.y : min.y;
        min.z = point.z < min.z ? point.z : min.z;
        max.x = point.x > max.x ? point.x : max.x;
        max.y = point.y > max.y ? point.y : max.y;
        max.z = point.z > max.z ? point.z : max.z;
    }

    constexpr void expand(const Aabb& other) noexcept {
        if (other.is_empty()) {
            return;
        }
        expand(other.min);
        expand(other.max);
    }

    [[nodiscard]] constexpr bool intersects(const Aabb& other) const noexcept {
        return min.x <= other.max.x && max.x >= other.min.x && min.y <= other.max.y &&
               max.y >= other.min.y && min.z <= other.max.z && max.z >= other.min.z;
    }

    [[nodiscard]] constexpr bool contains(Vec3 point) const noexcept {
        return point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y &&
               point.z >= min.z && point.z <= max.z;
    }

    [[nodiscard]] static constexpr Aabb from_block(std::int32_t x, std::int32_t y,
                                                    std::int32_t z) noexcept {
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        const float fz = static_cast<float>(z);
        return Aabb{Vec3{fx, fy, fz}, Vec3{fx + 1.0f, fy + 1.0f, fz + 1.0f}};
    }
};

// Half-space `dot(normal, point) + distance >= 0` is inside.
struct Plane {
    Vec3 normal;
    float distance = 0.0f;

    [[nodiscard]] constexpr float signed_distance(Vec3 point) const noexcept {
        return dot(normal, point) + distance;
    }
};

struct Ray {
    Vec3 origin;
    Vec3 direction;  // Not required to be normalized; `t` is measured in direction lengths.
    float max_distance = std::numeric_limits<float>::infinity();
};

// Six planes in the order left, right, bottom, top, near, far.
struct Frustum {
    Plane planes[6];

    // Extracts the planes from a column-major clip matrix; works for both [0,1] and reversed-Z
    // depth conventions because the near/far rows follow the matrix.
    [[nodiscard]] static Frustum from_view_projection(const Mat4& view_projection) noexcept;

    // Conservative box test: returns false only when the box is certainly outside.
    [[nodiscard]] bool intersects(const Aabb& box) const noexcept;

    [[nodiscard]] bool contains(Vec3 point) const noexcept;
};

// Separating-axis test between two axis-aligned boxes; used by the occlusion pass so a
// conservative "unknown" result is never produced.
[[nodiscard]] bool overlaps(const Aabb& a, const Aabb& b) noexcept;

// Slab test. Returns the entry distance in `t_enter` when the ray hits, up to `max_distance`.
[[nodiscard]] bool ray_intersects(const Ray& ray, const Aabb& box, float& t_enter) noexcept;

// Intersection of a swept box against a static box, used by collision resolution.
struct SweepResult {
    bool hit = false;
    float time = 1.0f;
    Vec3 axis{};  // Axis of the blocking face: one of the six unit vectors.
};

[[nodiscard]] SweepResult sweep_aabb(const Aabb& moving, Vec3 delta, const Aabb& target) noexcept;

}  // namespace obsidian::math
