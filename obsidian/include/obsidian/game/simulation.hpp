#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace obsidian::game {

struct Vec3 {
    double x{}, y{}, z{};
    Vec3 operator+(const Vec3& b) const;
    Vec3 operator-(const Vec3& b) const;
    Vec3 operator*(double b) const;
    double& operator[](int axis);
    const double& operator[](int axis) const;
    bool operator==(const Vec3&) const = default;
};
struct Aabb {
    Vec3 min, max;
    [[nodiscard]] bool intersects(const Aabb& other) const;
    [[nodiscard]] Aabb translated(Vec3 amount) const;
    [[nodiscard]] Aabb swept(Vec3 amount) const;
    [[nodiscard]] Aabb expanded(Vec3 amount) const;
};
[[nodiscard]] Vec3 clip(const Aabb& mover, const Aabb& stationary, Vec3 motion);
struct Player {
    Vec3 position, velocity;
    bool grounded{};
};
inline constexpr double kTickSeconds = 0.05;
inline constexpr std::uint64_t kTickHz = 20;
[[nodiscard]] Vec3 rounded(Vec3 value);
[[nodiscard]] double minecraft_sin(double value);
[[nodiscard]] double minecraft_cos(double value);
[[nodiscard]] Vec3 view_direction(float pitch, float yaw);
struct TickClock {
    double accumulator{};
    std::uint64_t ticks{};
    std::uint64_t advance(double seconds);
};
[[nodiscard]] double clamp(double value, double min, double max);
[[nodiscard]] Vec3 move(const Aabb& bounds, Vec3 movement, const std::vector<Aabb>& collision);
void simulate(Player& player, Vec3 input, const std::vector<Aabb>& collision,
              double dt = kTickSeconds);

} // namespace obsidian::game
