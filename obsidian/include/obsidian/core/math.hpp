#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace obsidian::core {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kNearPlane = 0.025f; // Shared with the reference render-api contract.

struct Vec2 {
  float x = 0.0f;
  float y = 0.0f;
  constexpr Vec2() = default;
  constexpr Vec2(float x_value, float y_value) : x(x_value), y(y_value) {}
  constexpr float& operator[](std::size_t i) { return i == 0 ? x : y; }
  constexpr const float& operator[](std::size_t i) const { return i == 0 ? x : y; }
};

struct Vec3 {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
  constexpr Vec3() = default;
  constexpr Vec3(float x_value, float y_value, float z_value)
      : x(x_value), y(y_value), z(z_value) {}
  constexpr float& operator[](std::size_t i) {
    return i == 0 ? x : (i == 1 ? y : z);
  }
  constexpr const float& operator[](std::size_t i) const {
    return i == 0 ? x : (i == 1 ? y : z);
  }
};

struct Vec4 {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
  float w = 0.0f;
  constexpr Vec4() = default;
  constexpr Vec4(float x_value, float y_value, float z_value, float w_value)
      : x(x_value), y(y_value), z(z_value), w(w_value) {}
};

constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
constexpr Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3 operator*(float s, Vec3 a) { return a * s; }
constexpr Vec3 operator/(Vec3 a, float s) { return {a.x / s, a.y / s, a.z / s}; }
constexpr Vec3& operator+=(Vec3& a, Vec3 b) { a = a + b; return a; }
constexpr Vec3& operator-=(Vec3& a, Vec3 b) { a = a - b; return a; }
constexpr Vec3& operator*=(Vec3& a, float s) { a = a * s; return a; }
constexpr bool operator==(Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
constexpr bool operator!=(Vec3 a, Vec3 b) { return !(a == b); }
constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
constexpr Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
constexpr Vec4 operator+(Vec4 a, Vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
constexpr Vec4 operator-(Vec4 a, Vec4 b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }

inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length_squared(Vec3 v) { return dot(v, v); }
inline float length(Vec3 v) { return std::sqrt(length_squared(v)); }
inline Vec3 normalize(Vec3 v) {
  const float len = length(v);
  return len > std::numeric_limits<float>::epsilon() ? v / len : Vec3{};
}
inline float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline float clamp(float value, float low, float high) {
  return std::max(low, std::min(value, high));
}
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
inline float radians(float degrees) { return degrees * (kPi / 180.0f); }
inline float degrees(float radians_value) { return radians_value * (180.0f / kPi); }
inline float wrap_degrees(float value) {
  value = std::fmod(value, 360.0f);
  if (value >= 180.0f) value -= 360.0f;
  if (value < -180.0f) value += 360.0f;
  return value;
}

struct Aabb {
  Vec3 min;
  Vec3 max;
  constexpr Aabb() = default;
  constexpr Aabb(Vec3 minimum, Vec3 maximum) : min(minimum), max(maximum) {}
  bool intersects(const Aabb& other) const {
    return min.x < other.max.x && max.x > other.min.x &&
           min.y < other.max.y && max.y > other.min.y &&
           min.z < other.max.z && max.z > other.min.z;
  }
  bool contains(Vec3 p) const {
    return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y &&
           p.z >= min.z && p.z <= max.z;
  }
  Aabb translated(Vec3 offset) const { return {min + offset, max + offset}; }
  Aabb expanded(Vec3 amount) const { return {min - amount, max + amount}; }
  Vec3 center() const { return (min + max) * 0.5f; }
  Vec3 size() const { return max - min; }
};

// Column-major 4x4 matrix, matching Vulkan's expected uniform layout.
struct Mat4 {
  std::array<float, 16> m{};
  constexpr Mat4() = default;
  static constexpr Mat4 identity() {
    Mat4 result;
    result.m = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    return result;
  }
  float& at(std::size_t column, std::size_t row) { return m[column * 4 + row]; }
  float at(std::size_t column, std::size_t row) const { return m[column * 4 + row]; }
};

Mat4 operator*(const Mat4& a, const Mat4& b);
Mat4 perspective(float vertical_fov_radians, float aspect, float near_plane, float far_plane);
Mat4 orthographic(float left, float right, float bottom, float top, float near_plane, float far_plane);
Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up = {0.0f, 1.0f, 0.0f});
Mat4 translation(Vec3 offset);
Mat4 scaling(Vec3 scale);
Mat4 rotation_x(float angle);
Mat4 rotation_y(float angle);
Mat4 rotation_z(float angle);
Vec4 transform(const Mat4& matrix, Vec4 vector);
Vec3 transform_point(const Mat4& matrix, Vec3 point);
Vec3 transform_direction(const Mat4& matrix, Vec3 direction);

}  // namespace obsidian::core
