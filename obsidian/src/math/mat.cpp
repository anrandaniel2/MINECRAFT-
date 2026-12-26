#include "obsidian/math/mat.hpp"

namespace obsidian::math {

Mat3 Mat3::rotation_x(float radians) noexcept {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    Mat3 result = identity();
    result.m[1][1] = c;
    result.m[1][2] = s;
    result.m[2][1] = -s;
    result.m[2][2] = c;
    return result;
}

Mat3 Mat3::rotation_y(float radians) noexcept {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    Mat3 result = identity();
    result.m[0][0] = c;
    result.m[0][2] = -s;
    result.m[2][0] = s;
    result.m[2][2] = c;
    return result;
}

Mat3 Mat3::rotation_z(float radians) noexcept {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    Mat3 result = identity();
    result.m[0][0] = c;
    result.m[0][1] = s;
    result.m[1][0] = -s;
    result.m[1][1] = c;
    return result;
}

Mat4 Mat4::perspective(float fov_y_degrees, float aspect, float near_plane,
                       float far_plane) noexcept {
    const float focal = 1.0f / std::tan(fov_y_degrees * kDegToRad * 0.5f);
    Mat4 result;
    result.m[0][0] = focal / aspect;
    result.m[1][1] = -focal;  // Vulkan's Y points down in framebuffer space.
    result.m[2][2] = far_plane / (near_plane - far_plane);
    result.m[2][3] = -1.0f;
    result.m[3][2] = (near_plane * far_plane) / (near_plane - far_plane);
    return result;
}

Mat4 Mat4::perspective_reversed_z(float fov_y_degrees, float aspect, float near_plane) noexcept {
    const float focal = 1.0f / std::tan(fov_y_degrees * kDegToRad * 0.5f);
    Mat4 result;
    result.m[0][0] = focal / aspect;
    result.m[1][1] = -focal;
    result.m[2][2] = 0.0f;
    result.m[2][3] = -1.0f;
    result.m[3][2] = near_plane;
    return result;
}

Mat4 Mat4::orthographic(float left, float right, float bottom, float top, float near_plane,
                        float far_plane) noexcept {
    Mat4 result = identity();
    result.m[0][0] = 2.0f / (right - left);
    result.m[1][1] = 2.0f / (top - bottom);
    result.m[2][2] = 1.0f / (near_plane - far_plane);
    result.m[3][0] = -(right + left) / (right - left);
    result.m[3][1] = -(top + bottom) / (top - bottom);
    result.m[3][2] = near_plane / (near_plane - far_plane);
    return result;
}

Mat4 Mat4::look_at(Vec3 eye, Vec3 target, Vec3 up) noexcept {
    const Vec3 forward = normalize(target - eye);
    Vec3 side = cross(forward, up);
    if (length_squared(side) < 1e-8f) {
        // Degenerate up vector: pick an axis that cannot be parallel to the view direction.
        side = cross(forward, std::abs(forward.y) > 0.99f ? Vec3{0.0f, 0.0f, 1.0f}
                                                         : Vec3{0.0f, 1.0f, 0.0f});
    }
    side = normalize(side);
    const Vec3 true_up = cross(side, forward);

    Mat4 result = identity();
    result.m[0][0] = side.x;
    result.m[0][1] = true_up.x;
    result.m[0][2] = -forward.x;
    result.m[1][0] = side.y;
    result.m[1][1] = true_up.y;
    result.m[1][2] = -forward.y;
    result.m[2][0] = side.z;
    result.m[2][1] = true_up.z;
    result.m[2][2] = -forward.z;
    result.m[3][0] = -dot(side, eye);
    result.m[3][1] = -dot(true_up, eye);
    result.m[3][2] = dot(forward, eye);
    return result;
}

Mat4 compose_trs(Vec3 translation, Vec3 rotation_degrees, Vec3 scale) noexcept {
    const Mat3 rotation = Mat3::rotation_y(rotation_degrees.y * kDegToRad) *
                          Mat3::rotation_x(rotation_degrees.x * kDegToRad) *
                          Mat3::rotation_z(rotation_degrees.z * kDegToRad);
    Mat4 result = Mat4::from_mat3(rotation);
    for (int column = 0; column < 3; ++column) {
        result.m[column][0] *= scale.x;
        result.m[column][1] *= scale.y;
        result.m[column][2] *= scale.z;
    }
    result.m[3][0] = translation.x;
    result.m[3][1] = translation.y;
    result.m[3][2] = translation.z;
    return result;
}

Mat4 Mat4::inverse() const noexcept {
    // Cofactor expansion on the column-major layout. Cost is irrelevant here: one inverse per
    // camera per frame.
    const float* a = &m[0][0];
    float inv[16];

    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
             a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
             a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
             a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
              a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
             a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
             a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
             a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
              a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] +
             a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
             a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
              a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
              a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
             a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] +
             a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] -
              a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] +
              a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];

    const float determinant = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (std::abs(determinant) < 1e-20f) {
        return identity();
    }
    const float scale = 1.0f / determinant;
    Mat4 result;
    float* out = &result.m[0][0];
    for (int index = 0; index < 16; ++index) {
        out[index] = inv[index] * scale;
    }
    return result;
}

}  // namespace obsidian::math
