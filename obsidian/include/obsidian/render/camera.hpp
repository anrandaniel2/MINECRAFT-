// Camera, projection and frustum culling.
//
// Reversed-Z with an infinite far plane: depth precision stays usable at Bedrock's 32-chunk view
// distance and the projection matrix needs no far plane, which is what mobile drivers like. The
// near plane is clamped to the swapchain's depth range support.
#pragma once

#include <array>

#include "obsidian/gpu/types.hpp"
#include "obsidian/math/geom.hpp"
#include "obsidian/math/mat.hpp"
#include "obsidian/math/vec.hpp"

namespace obsidian::render {

struct CameraSettings {
    float field_of_view_degrees = 70.0f;
    float near_plane = 0.05f;
    float view_distance_blocks = 256.0f;
    float aspect = 16.0f / 9.0f;
};

class Camera {
public:
    void set_transform(math::Vec3 position, float yaw_degrees, float pitch_degrees);
    void set_aspect(float aspect) noexcept;
    void set_field_of_view(float degrees) noexcept;
    void set_view_distance(float blocks) noexcept;

    [[nodiscard]] math::Vec3 position() const noexcept { return position_; }
    [[nodiscard]] math::Vec3 forward() const noexcept { return forward_; }
    [[nodiscard]] math::Vec3 right() const noexcept { return right_; }
    [[nodiscard]] math::Vec3 up() const noexcept { return up_; }

    [[nodiscard]] const math::Mat4& view() const noexcept { return view_; }
    [[nodiscard]] const math::Mat4& projection() const noexcept { return projection_; }
    [[nodiscard]] const math::Mat4& view_projection() const noexcept { return view_projection_; }
    [[nodiscard]] float near_plane() const noexcept { return near_; }
    [[nodiscard]] float view_distance() const noexcept { return view_distance_; }
    [[nodiscard]] float aspect() const noexcept { return aspect_; }
    [[nodiscard]] float field_of_view() const noexcept { return field_of_view_; }

    // AABB visibility against the six frustum planes extracted from the view-projection.
    [[nodiscard]] bool visible(const math::Aabb& bounds) const noexcept;
    // Spherical approximation for cheap distance-based culling of small objects.
    [[nodiscard]] bool visible_sphere(math::Vec3 centre, float radius) const noexcept;

    void rebuild();

private:
    math::Vec3 position_{};
    math::Vec3 forward_{0.0f, 0.0f, -1.0f};
    math::Vec3 right_{1.0f, 0.0f, 0.0f};
    math::Vec3 up_{0.0f, 1.0f, 0.0f};
    math::Mat4 view_{};
    math::Mat4 projection_{};
    math::Mat4 view_projection_{};
    // Plane equations (a, b, c, d) with normals pointing inward.
    std::array<math::Vec4, 6> planes_{};
    float near_ = 0.05f;
    float aspect_ = 16.0f / 9.0f;
    float field_of_view_ = 70.0f;
    float view_distance_ = 256.0f;
};

}  // namespace obsidian::render
