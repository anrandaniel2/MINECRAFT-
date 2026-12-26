#include "obsidian/render/camera.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::render {

void Camera::set_transform(math::Vec3 position, float yaw_degrees, float pitch_degrees) {
    position_ = position;
    forward_ = math::normalize(math::direction_from_angles(yaw_degrees, pitch_degrees));
    right_ = math::normalize(math::cross(forward_, math::Vec3{0.0f, 1.0f, 0.0f}));
    up_ = math::cross(right_, forward_);
    rebuild();
}

void Camera::set_aspect(float aspect) noexcept {
    aspect_ = aspect > 0.0f ? aspect : 1.0f;
    rebuild();
}

void Camera::set_field_of_view(float degrees) noexcept {
    field_of_view_ = std::clamp(degrees, 30.0f, 110.0f);
    rebuild();
}

void Camera::set_view_distance(float blocks) noexcept {
    view_distance_ = std::max(blocks, 16.0f);
    rebuild();
}

void Camera::rebuild() {
    const math::Vec3 target = position_ + forward_;
    view_ = math::Mat4::look_at(position_, target, up_);
    projection_ = math::Mat4::perspective_reversed_z(field_of_view_, aspect_, near_);
    view_projection_ = projection_ * view_;

    // Extract frustum planes from the reversed-Z projection. Clip space is -w<=x<=w, -w<=y<=w and
    // 0<=z<=w; the plane normals below come from the row combinations of the view-projection.
    const math::Mat4& m = view_projection_;
    auto row = [&m](int index) {
        return math::Vec4{m.m[0][index], m.m[1][index], m.m[2][index], m.m[3][index]};
    };
    const math::Vec4 row0 = row(0);
    const math::Vec4 row1 = row(1);
    const math::Vec4 row2 = row(2);
    const math::Vec4 row3 = row(3);
    auto combine = [](math::Vec4 a, math::Vec4 b, float b_scale) {
        return math::Vec4{a.x + b.x * b_scale, a.y + b.y * b_scale, a.z + b.z * b_scale,
                          a.w + b.w * b_scale};
    };
    planes_[0] = combine(row3, row0, 1.0f);   // left
    planes_[1] = combine(row3, row0, -1.0f);  // right
    planes_[2] = combine(row3, row1, 1.0f);   // bottom
    planes_[3] = combine(row3, row1, -1.0f);  // top
    planes_[4] = row2;                        // near (z >= 0)
    planes_[5] = combine(row3, row2, -1.0f);  // far  (z <= w)
    for (math::Vec4& plane : planes_) {
        const float length = std::sqrt(plane.x * plane.x + plane.y * plane.y + plane.z * plane.z);
        if (length > 0.0f) {
            plane.x /= length;
            plane.y /= length;
            plane.z /= length;
            plane.w /= length;
        }
    }
}

bool Camera::visible(const math::Aabb& bounds) const noexcept {
    if (bounds.is_empty()) {
        return false;
    }
    // Distance cull first: it rejects most distant columns without the six plane tests.
    const math::Vec3 centre = (bounds.min + bounds.max) * 0.5f;
    const math::Vec3 extent = (bounds.max - bounds.min) * 0.5f;
    if (math::length(centre - position_) - math::length(extent) > view_distance_) {
        return false;
    }
    for (const math::Vec4& plane : planes_) {
        // Positive-vertex test: the farthest corner along the plane normal.
        const math::Vec3 positive{plane.x >= 0.0f ? bounds.max.x : bounds.min.x,
                                  plane.y >= 0.0f ? bounds.max.y : bounds.min.y,
                                  plane.z >= 0.0f ? bounds.max.z : bounds.min.z};
        const float distance = plane.x * positive.x + plane.y * positive.y + plane.z * positive.z +
                               plane.w;
        if (distance < 0.0f) {
            return false;
        }
    }
    return true;
}

bool Camera::visible_sphere(math::Vec3 centre, float radius) const noexcept {
    if (math::length(centre - position_) - radius > view_distance_) {
        return false;
    }
    for (const math::Vec4& plane : planes_) {
        const float distance =
            plane.x * centre.x + plane.y * centre.y + plane.z * centre.z + plane.w;
        if (distance < -radius) {
            return false;
        }
    }
    return true;
}

}  // namespace obsidian::render
