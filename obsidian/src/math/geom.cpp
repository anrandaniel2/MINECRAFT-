#include "obsidian/math/geom.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::math {

Frustum Frustum::from_view_projection(const Mat4& vp) noexcept {
    Frustum frustum;
    // Rows of the clip matrix. m[column][row], so row r is {m[0][r], m[1][r], m[2][r], m[3][r]}.
    const auto row = [&vp](int index) {
        return Vec4{vp.m[0][index], vp.m[1][index], vp.m[2][index], vp.m[3][index]};
    };
    const Vec4 r0 = row(0);
    const Vec4 r1 = row(1);
    const Vec4 r2 = row(2);
    const Vec4 r3 = row(3);

    const auto plane_from = [](Vec4 coefficients) {
        Plane plane;
        plane.normal = Vec3{coefficients.x, coefficients.y, coefficients.z};
        const float magnitude = length(plane.normal);
        if (magnitude > 0.0f) {
            plane.normal = plane.normal / magnitude;
            plane.distance = coefficients.w / magnitude;
        }
        return plane;
    };

    const auto add = [](Vec4 a, Vec4 b) {
        return Vec4{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w};
    };
    const auto sub = [](Vec4 a, Vec4 b) {
        return Vec4{a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w};
    };

    frustum.planes[0] = plane_from(add(r3, r0));  // left
    frustum.planes[1] = plane_from(sub(r3, r0));  // right
    frustum.planes[2] = plane_from(add(r3, r1));  // bottom
    frustum.planes[3] = plane_from(sub(r3, r1));  // top
    frustum.planes[4] = plane_from(r2);           // near ([0,1] depth)
    frustum.planes[5] = plane_from(sub(r3, r2));  // far
    return frustum;
}

bool Frustum::intersects(const Aabb& box) const noexcept {
    if (box.is_empty()) {
        return false;
    }
    for (const Plane& plane : planes) {
        // The support point farthest along the plane normal decides the test.
        const Vec3 positive{plane.normal.x >= 0.0f ? box.max.x : box.min.x,
                            plane.normal.y >= 0.0f ? box.max.y : box.min.y,
                            plane.normal.z >= 0.0f ? box.max.z : box.min.z};
        if (plane.signed_distance(positive) < 0.0f) {
            return false;
        }
    }
    return true;
}

bool Frustum::contains(Vec3 point) const noexcept {
    for (const Plane& plane : planes) {
        if (plane.signed_distance(point) < 0.0f) {
            return false;
        }
    }
    return true;
}

bool overlaps(const Aabb& a, const Aabb& b) noexcept { return a.intersects(b); }

bool ray_intersects(const Ray& ray, const Aabb& box, float& t_enter) noexcept {
    float t_min = 0.0f;
    float t_max = ray.max_distance;
    for (int axis = 0; axis < 3; ++axis) {
        const float origin = axis == 0 ? ray.origin.x : (axis == 1 ? ray.origin.y : ray.origin.z);
        const float direction =
            axis == 0 ? ray.direction.x : (axis == 1 ? ray.direction.y : ray.direction.z);
        const float low = axis == 0 ? box.min.x : (axis == 1 ? box.min.y : box.min.z);
        const float high = axis == 0 ? box.max.x : (axis == 1 ? box.max.y : box.max.z);

        if (std::abs(direction) < 1e-8f) {
            if (origin < low || origin > high) {
                return false;
            }
            continue;
        }
        float t1 = (low - origin) / direction;
        float t2 = (high - origin) / direction;
        if (t1 > t2) {
            const float swap = t1;
            t1 = t2;
            t2 = swap;
        }
        t_min = t1 > t_min ? t1 : t_min;
        t_max = t2 < t_max ? t2 : t_max;
        if (t_min > t_max) {
            return false;
        }
    }
    t_enter = t_min;
    return true;
}

SweepResult sweep_aabb(const Aabb& moving, Vec3 delta, const Aabb& target) noexcept {
    SweepResult result;
    // Expand the static box by the moving box's half extents (Minkowski sum), then ray-cast the
    // moving box's centre. This is the standard swept-AABB formulation and keeps collision
    // resolution to one slab test per axis.
    const Vec3 half = moving.half_extents();
    const Aabb expanded{target.min - half, target.max + half};
    const Vec3 centre = moving.center();

    if (expanded.contains(centre)) {
        // Already overlapping: report an immediate hit on the smallest penetration axis so the
        // resolver pushes the moving box out instead of tunnelling through.
        const Vec3 distances{centre.x - expanded.min.x, centre.y - expanded.min.y,
                             centre.z - expanded.min.z};
        const Vec3 far_distances{expanded.max.x - centre.x, expanded.max.y - centre.y,
                                 expanded.max.z - centre.z};
        float best = std::numeric_limits<float>::infinity();
        Vec3 axis{0.0f, 1.0f, 0.0f};
        for (int index = 0; index < 3; ++index) {
            const float near_distance = index == 0 ? distances.x : (index == 1 ? distances.y : distances.z);
            const float far_distance =
                index == 0 ? far_distances.x : (index == 1 ? far_distances.y : far_distances.z);
            const float candidate = near_distance < far_distance ? near_distance : far_distance;
            if (candidate < best) {
                best = candidate;
                const float sign = near_distance < far_distance ? -1.0f : 1.0f;
                axis = Vec3{index == 0 ? sign : 0.0f, index == 1 ? sign : 0.0f,
                            index == 2 ? sign : 0.0f};
            }
        }
        result.hit = true;
        result.time = 0.0f;
        result.axis = axis;
        return result;
    }

    Ray ray;
    ray.origin = centre;
    ray.direction = delta;
    const float distance = length(delta);
    if (distance <= 0.0f) {
        return result;
    }
    ray.max_distance = distance;
    // Work in normalized units so `time` is the fraction of the sweep consumed.
    ray.direction = delta / distance;
    float t_enter = 0.0f;
    if (!ray_intersects(ray, expanded, t_enter) || t_enter > distance) {
        return result;
    }
    result.hit = true;
    result.time = t_enter / distance;

    // The blocking face is the axis whose slab contributed the entry distance.
    const Vec3 contact = ray.origin + ray.direction * t_enter;
    const Vec3 to_centre = contact - expanded.center();
    const Vec3 absolute{std::abs(to_centre.x), std::abs(to_centre.y), std::abs(to_centre.z)};
    const Vec3 half_expanded = expanded.half_extents();
    const Vec3 normalized{absolute.x / std::max(half_expanded.x, 1e-6f),
                          absolute.y / std::max(half_expanded.y, 1e-6f),
                          absolute.z / std::max(half_expanded.z, 1e-6f)};
    int dominant = 0;
    if (normalized.y > normalized.x) {
        dominant = 1;
    }
    if ((dominant == 0 ? normalized.x : normalized.y) < normalized.z) {
        dominant = 2;
    }
    const float sign = (dominant == 0 ? delta.x : (dominant == 1 ? delta.y : delta.z)) > 0.0f
                           ? -1.0f
                           : 1.0f;
    result.axis = Vec3{dominant == 0 ? sign : 0.0f, dominant == 1 ? sign : 0.0f,
                       dominant == 2 ? sign : 0.0f};
    return result;
}

}  // namespace obsidian::math
