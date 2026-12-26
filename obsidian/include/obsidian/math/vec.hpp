// Vector and integer-coordinate types used across the client.
//
// Everything is a plain aggregate of floats or 32-bit integers: the renderer packs vertices
// straight from these types, and the world keys chunk lookup by `Vec3i`. Functions are inline
// and constexpr so debug builds do not pay a call for every dot product.
#pragma once

#include <cmath>
#include <cstdint>

namespace obsidian::math {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kDegToRad = kPi / 180.0f;
inline constexpr float kRadToDeg = 180.0f / kPi;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    constexpr Vec2() noexcept = default;
    constexpr Vec2(float x_value, float y_value) noexcept : x(x_value), y(y_value) {}

    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 a, float s) noexcept { return {a.x * s, a.y * s}; }
    friend constexpr Vec2 operator*(float s, Vec2 a) noexcept { return a * s; }
    friend constexpr Vec2 operator/(Vec2 a, float s) noexcept { return {a.x / s, a.y / s}; }
    friend constexpr Vec2 operator-(Vec2 a) noexcept { return {-a.x, -a.y}; }
    friend constexpr bool operator==(Vec2 a, Vec2 b) noexcept { return a.x == b.x && a.y == b.y; }
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    constexpr Vec3() noexcept = default;
    constexpr Vec3(float x_value, float y_value, float z_value) noexcept
        : x(x_value), y(y_value), z(z_value) {}
    explicit constexpr Vec3(float fill) noexcept : x(fill), y(fill), z(fill) {}

    friend constexpr Vec3 operator+(Vec3 a, Vec3 b) noexcept {
        return {a.x + b.x, a.y + b.y, a.z + b.z};
    }
    friend constexpr Vec3 operator-(Vec3 a, Vec3 b) noexcept {
        return {a.x - b.x, a.y - b.y, a.z - b.z};
    }
    friend constexpr Vec3 operator*(Vec3 a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
    friend constexpr Vec3 operator*(float s, Vec3 a) noexcept { return a * s; }
    friend constexpr Vec3 operator/(Vec3 a, float s) noexcept { return {a.x / s, a.y / s, a.z / s}; }
    friend constexpr Vec3 operator-(Vec3 a) noexcept { return {-a.x, -a.y, -a.z}; }
    friend constexpr bool operator==(Vec3 a, Vec3 b) noexcept {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }
    friend constexpr bool operator!=(Vec3 a, Vec3 b) noexcept { return !(a == b); }

    constexpr Vec3& operator+=(Vec3 other) noexcept {
        x += other.x;
        y += other.y;
        z += other.z;
        return *this;
    }
    constexpr Vec3& operator-=(Vec3 other) noexcept {
        x -= other.x;
        y -= other.y;
        z -= other.z;
        return *this;
    }
    constexpr Vec3& operator*=(float scale) noexcept {
        x *= scale;
        y *= scale;
        z *= scale;
        return *this;
    }
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    constexpr Vec4() noexcept = default;
    constexpr Vec4(float x_value, float y_value, float z_value, float w_value) noexcept
        : x(x_value), y(y_value), z(z_value), w(w_value) {}
    constexpr Vec4(Vec3 xyz, float w_value) noexcept : x(xyz.x), y(xyz.y), z(xyz.z), w(w_value) {}

    [[nodiscard]] constexpr Vec3 xyz() const noexcept { return {x, y, z}; }
};

// Integer block coordinate. Block positions index the palette world and key chunk sections.
struct Vec3i {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    constexpr Vec3i() noexcept = default;
    constexpr Vec3i(std::int32_t x_value, std::int32_t y_value, std::int32_t z_value) noexcept
        : x(x_value), y(y_value), z(z_value) {}

    friend constexpr Vec3i operator+(Vec3i a, Vec3i b) noexcept {
        return {a.x + b.x, a.y + b.y, a.z + b.z};
    }
    friend constexpr Vec3i operator-(Vec3i a, Vec3i b) noexcept {
        return {a.x - b.x, a.y - b.y, a.z - b.z};
    }
    friend constexpr bool operator==(Vec3i a, Vec3i b) noexcept {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }
    friend constexpr bool operator!=(Vec3i a, Vec3i b) noexcept { return !(a == b); }

    // Floor division and modulo, which differ from C's truncating operators for negatives and
    // decide which chunk a block belongs to.
    [[nodiscard]] constexpr Vec3i floored_div(std::int32_t divisor) const noexcept;
};

// A block position and the section-local position inside it, both produced from one division.
struct SectionLocalPos {
    Vec3i section;   // section coordinates (block >> 4)
    Vec3i local;     // 0..15 within the section
    std::int32_t section_y = 0;
};

[[nodiscard]] constexpr std::int32_t floor_div(std::int32_t value, std::int32_t divisor) noexcept {
    const std::int32_t quotient = value / divisor;
    const std::int32_t remainder = value % divisor;
    return (remainder != 0 && ((remainder < 0) != (divisor < 0))) ? quotient - 1 : quotient;
}

[[nodiscard]] constexpr std::int32_t floor_mod(std::int32_t value, std::int32_t divisor) noexcept {
    const std::int32_t remainder = value % divisor;
    return (remainder != 0 && ((remainder < 0) != (divisor < 0))) ? remainder + divisor : remainder;
}

constexpr Vec3i Vec3i::floored_div(std::int32_t divisor) const noexcept {
    return {floor_div(x, divisor), floor_div(y, divisor), floor_div(z, divisor)};
}

// ---------------------------------------------------------------------------------------------
// Free functions
// ---------------------------------------------------------------------------------------------

[[nodiscard]] constexpr float dot(Vec2 a, Vec2 b) noexcept { return a.x * b.x + a.y * b.y; }
[[nodiscard]] constexpr float dot(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
[[nodiscard]] constexpr Vec3 cross(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] inline float length(Vec2 v) noexcept { return std::sqrt(dot(v, v)); }
[[nodiscard]] inline float length(Vec3 v) noexcept { return std::sqrt(dot(v, v)); }
[[nodiscard]] constexpr float length_squared(Vec3 v) noexcept { return dot(v, v); }
[[nodiscard]] constexpr float length_squared(Vec2 v) noexcept { return dot(v, v); }

[[nodiscard]] inline Vec3 normalize(Vec3 v) noexcept {
    const float magnitude = length(v);
    return magnitude > 0.0f ? v / magnitude : Vec3{0.0f, 0.0f, 0.0f};
}

[[nodiscard]] inline Vec2 normalize(Vec2 v) noexcept {
    const float magnitude = length(v);
    return magnitude > 0.0f ? v / magnitude : Vec2{0.0f, 0.0f};
}

[[nodiscard]] constexpr Vec3 lerp(Vec3 a, Vec3 b, float t) noexcept { return a + (b - a) * t; }
[[nodiscard]] constexpr float lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }
[[nodiscard]] constexpr float clamp(float value, float low, float high) noexcept {
    return value < low ? low : (value > high ? high : value);
}
[[nodiscard]] constexpr float saturate(float value) noexcept { return clamp(value, 0.0f, 1.0f); }

// Camera-space conversion. Bedrock's camera uses degrees with +yaw turning right; the renderer
// keeps the same convention so camera behavior matches the reference implementation.
[[nodiscard]] inline Vec3 direction_from_angles(float yaw_degrees, float pitch_degrees) noexcept {
    const float yaw = yaw_degrees * kDegToRad;
    const float pitch = pitch_degrees * kDegToRad;
    const float cos_pitch = std::cos(pitch);
    return {-std::sin(yaw) * cos_pitch, -std::sin(pitch), std::cos(yaw) * cos_pitch};
}

[[nodiscard]] constexpr Vec3 to_vec3(Vec3i v) noexcept {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

[[nodiscard]] constexpr Vec3i floor_to_vec3i(Vec3 v) noexcept {
    return {static_cast<std::int32_t>(std::floor(v.x)), static_cast<std::int32_t>(std::floor(v.y)),
            static_cast<std::int32_t>(std::floor(v.z))};
}

}  // namespace obsidian::math
