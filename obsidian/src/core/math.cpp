#include "obsidian/core/math.hpp"

namespace obsidian::core {

Mat4 operator*(const Mat4& a, const Mat4& b) {
  Mat4 result;
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      float value = 0.0f;
      for (std::size_t k = 0; k < 4; ++k) value += a.at(k, row) * b.at(column, k);
      result.at(column, row) = value;
    }
  }
  return result;
}

Mat4 perspective(float fov, float aspect, float near_plane, float far_plane) {
  // Vulkan depth range is [0, 1], unlike the OpenGL [-1, 1] convention.
  const float f = 1.0f / std::tan(fov * 0.5f);
  Mat4 result;
  result.at(0, 0) = f / aspect;
  result.at(1, 1) = f;
  result.at(2, 2) = far_plane / (near_plane - far_plane);
  result.at(2, 3) = -1.0f;
  result.at(3, 2) = (far_plane * near_plane) / (near_plane - far_plane);
  return result;
}

Mat4 orthographic(float left, float right, float bottom, float top, float near_plane, float far_plane) {
  Mat4 result = Mat4::identity();
  result.at(0, 0) = 2.0f / (right - left);
  result.at(1, 1) = 2.0f / (top - bottom);
  result.at(2, 2) = 1.0f / (near_plane - far_plane);
  result.at(3, 0) = -(right + left) / (right - left);
  result.at(3, 1) = -(top + bottom) / (top - bottom);
  result.at(3, 2) = near_plane / (near_plane - far_plane);
  return result;
}

Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up) {
  const Vec3 f = normalize(target - eye);
  const Vec3 s = normalize(cross(f, up));
  const Vec3 u = cross(s, f);
  Mat4 result = Mat4::identity();
  result.at(0, 0) = s.x;
  result.at(1, 0) = s.y;
  result.at(2, 0) = s.z;
  result.at(0, 1) = u.x;
  result.at(1, 1) = u.y;
  result.at(2, 1) = u.z;
  result.at(0, 2) = -f.x;
  result.at(1, 2) = -f.y;
  result.at(2, 2) = -f.z;
  result.at(3, 0) = -dot(s, eye);
  result.at(3, 1) = -dot(u, eye);
  result.at(3, 2) = dot(f, eye);
  return result;
}

Mat4 translation(Vec3 offset) {
  Mat4 result = Mat4::identity();
  result.at(3, 0) = offset.x;
  result.at(3, 1) = offset.y;
  result.at(3, 2) = offset.z;
  return result;
}

Mat4 scaling(Vec3 scale_value) {
  Mat4 result;
  result.at(0, 0) = scale_value.x;
  result.at(1, 1) = scale_value.y;
  result.at(2, 2) = scale_value.z;
  result.at(3, 3) = 1.0f;
  return result;
}

Mat4 rotation_x(float angle) {
  Mat4 result = Mat4::identity();
  const float c = std::cos(angle), s = std::sin(angle);
  result.at(1, 1) = c;
  result.at(1, 2) = s;
  result.at(2, 1) = -s;
  result.at(2, 2) = c;
  return result;
}

Mat4 rotation_y(float angle) {
  Mat4 result = Mat4::identity();
  const float c = std::cos(angle), s = std::sin(angle);
  result.at(0, 0) = c;
  result.at(0, 2) = -s;
  result.at(2, 0) = s;
  result.at(2, 2) = c;
  return result;
}

Mat4 rotation_z(float angle) {
  Mat4 result = Mat4::identity();
  const float c = std::cos(angle), s = std::sin(angle);
  result.at(0, 0) = c;
  result.at(0, 1) = s;
  result.at(1, 0) = -s;
  result.at(1, 1) = c;
  return result;
}

Vec4 transform(const Mat4& matrix, Vec4 vector) {
  const std::array<float, 4> input{vector.x, vector.y, vector.z, vector.w};
  std::array<float, 4> output{};
  for (std::size_t row = 0; row < 4; ++row) {
    for (std::size_t column = 0; column < 4; ++column) output[row] += matrix.at(column, row) * input[column];
  }
  return {output[0], output[1], output[2], output[3]};
}

Vec3 transform_point(const Mat4& matrix, Vec3 point) {
  const Vec4 result = transform(matrix, {point.x, point.y, point.z, 1.0f});
  if (std::abs(result.w) <= std::numeric_limits<float>::epsilon()) return result.x == 0.0f ? Vec3{} : Vec3{result.x, result.y, result.z};
  return {result.x / result.w, result.y / result.w, result.z / result.w};
}

Vec3 transform_direction(const Mat4& matrix, Vec3 direction) {
  const Vec4 result = transform(matrix, {direction.x, direction.y, direction.z, 0.0f});
  return {result.x, result.y, result.z};
}

}  // namespace obsidian::core
