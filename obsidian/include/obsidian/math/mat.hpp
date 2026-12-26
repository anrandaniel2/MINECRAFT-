// Column-major 4x4 and 3x3 matrices, matching GLSL and Vulkan conventions.
//
// `Mat4::elements[column][row]` means the same memory layout a `mat4` uniform expects, so
// matrices upload to the GPU without a transpose.
#pragma once

#include <cmath>
#include <cstring>

#include "obsidian/math/vec.hpp"

namespace obsidian::math {

struct Mat3 {
    float m[3][3]{};

    [[nodiscard]] static constexpr Mat3 identity() noexcept {
        Mat3 result;
        result.m[0][0] = 1.0f;
        result.m[1][1] = 1.0f;
        result.m[2][2] = 1.0f;
        return result;
    }

    [[nodiscard]] static Mat3 rotation_x(float radians) noexcept;
    [[nodiscard]] static Mat3 rotation_y(float radians) noexcept;
    [[nodiscard]] static Mat3 rotation_z(float radians) noexcept;

    [[nodiscard]] Mat3 operator*(const Mat3& rhs) const noexcept {
        Mat3 result;
        for (int column = 0; column < 3; ++column) {
            for (int row = 0; row < 3; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    sum += m[k][row] * rhs.m[column][k];
                }
                result.m[column][row] = sum;
            }
        }
        return result;
    }

    [[nodiscard]] Vec3 operator*(Vec3 v) const noexcept {
        return {m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z,
                m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z,
                m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z};
    }
};

struct Mat4 {
    // Column-major: m[column][row].
    float m[4][4]{};

    [[nodiscard]] static constexpr Mat4 identity() noexcept {
        Mat4 result;
        result.m[0][0] = 1.0f;
        result.m[1][1] = 1.0f;
        result.m[2][2] = 1.0f;
        result.m[3][3] = 1.0f;
        return result;
    }

    [[nodiscard]] static constexpr Mat4 translation(Vec3 offset) noexcept {
        Mat4 result = identity();
        result.m[3][0] = offset.x;
        result.m[3][1] = offset.y;
        result.m[3][2] = offset.z;
        return result;
    }

    [[nodiscard]] static constexpr Mat4 scale(Vec3 factor) noexcept {
        Mat4 result;
        result.m[0][0] = factor.x;
        result.m[1][1] = factor.y;
        result.m[2][2] = factor.z;
        result.m[3][3] = 1.0f;
        return result;
    }

    // Right-handed perspective with a Vulkan-style [0, 1] depth range. `fov_y_degrees` is the
    // vertical field of view the game setting exposes.
    [[nodiscard]] static Mat4 perspective(float fov_y_degrees, float aspect, float near_plane,
                                          float far_plane) noexcept;

    // Reversed-Z perspective for the deep far plane (render distance up to 512 chunks). Paired
    // with a GREATER depth test this keeps depth precision uniform across the view.
    [[nodiscard]] static Mat4 perspective_reversed_z(float fov_y_degrees, float aspect,
                                                     float near_plane) noexcept;

    // Right-handed orthographic projection with a [0, 1] depth range; used by UI and shadows.
    [[nodiscard]] static Mat4 orthographic(float left, float right, float bottom, float top,
                                           float near_plane, float far_plane) noexcept;

    [[nodiscard]] static Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up) noexcept;

    [[nodiscard]] static Mat4 from_mat3(Mat3 rotation) noexcept {
        Mat4 result = identity();
        for (int column = 0; column < 3; ++column) {
            for (int row = 0; row < 3; ++row) {
                result.m[column][row] = rotation.m[column][row];
            }
        }
        return result;
    }

    [[nodiscard]] Mat4 operator*(const Mat4& rhs) const noexcept {
        Mat4 result;
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    sum += m[k][row] * rhs.m[column][k];
                }
                result.m[column][row] = sum;
            }
        }
        return result;
    }

    [[nodiscard]] Vec4 operator*(Vec4 v) const noexcept {
        return {m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z + m[3][0] * v.w,
                m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z + m[3][1] * v.w,
                m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z + m[3][2] * v.w,
                m[0][3] * v.x + m[1][3] * v.y + m[2][3] * v.z + m[3][3] * v.w};
    }

    // Transforms a position with the perspective divide skipped (points at infinity).
    [[nodiscard]] Vec3 transform_point(Vec3 point) const noexcept {
        const Vec4 result = (*this) * Vec4{point, 1.0f};
        return {result.x, result.y, result.z};
    }

    [[nodiscard]] Vec3 transform_direction(Vec3 direction) const noexcept {
        const Vec4 result = (*this) * Vec4{direction, 0.0f};
        return {result.x, result.y, result.z};
    }

    [[nodiscard]] Vec3 translation_of() const noexcept { return {m[3][0], m[3][1], m[3][2]}; }

    // General inverse; returns identity for a singular matrix instead of NaN, because a camera
    // that produced a degenerate projection should not fill the frame with garbage.
    [[nodiscard]] Mat4 inverse() const noexcept;

    [[nodiscard]] Mat4 transposed() const noexcept {
        Mat4 result;
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                result.m[column][row] = m[row][column];
            }
        }
        return result;
    }
};

// A translation, rotation (degrees, Bedrock order Y then X then Z) and scale applied to a model.
[[nodiscard]] Mat4 compose_trs(Vec3 translation, Vec3 rotation_degrees, Vec3 scale) noexcept;

// Copy helper that keeps the upload path readable.
inline void copy_matrix(const Mat4& source, float destination[16]) noexcept {
    std::memcpy(destination, source.m, sizeof(float) * 16u);
}

}  // namespace obsidian::math
