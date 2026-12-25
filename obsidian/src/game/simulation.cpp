#include <obsidian/game/simulation.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace obsidian::game {
Vec3 Vec3::operator+(const Vec3& b) const {
    return {float(x) + float(b.x), float(y) + float(b.y), float(z) + float(b.z)};
}
Vec3 Vec3::operator-(const Vec3& b) const {
    return {float(x) - float(b.x), float(y) - float(b.y), float(z) - float(b.z)};
}
Vec3 Vec3::operator*(double b) const {
    return {float(x) * float(b), float(y) * float(b), float(z) * float(b)};
}
Vec3 rounded(Vec3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
namespace {
constexpr float pi = 3.14159265358979323846f;
std::array<float, 65536> sine_table() {
    std::array<float, 65536> table{};
    for (std::size_t i = 0; i < table.size(); ++i)
        table[i] = std::sin(static_cast<float>(i) / 10430.378f);
    return table;
}
const auto& sine() {
    static const auto table = sine_table();
    return table;
}
} // namespace
double minecraft_sin(double value) {
    return sine()[static_cast<std::uint16_t>(
        static_cast<int>(static_cast<float>(value) * 10430.378f))];
}
double minecraft_cos(double value) {
    return sine()[static_cast<std::uint16_t>(
        static_cast<int>(static_cast<float>(value) * 10430.378f + 16384.f))];
}
Vec3 view_direction(float pitch, float yaw) {
    const auto p = -pitch * (pi / 180.f);
    const auto y = -yaw * (pi / 180.f) - pi;
    const auto horizontal = -static_cast<float>(minecraft_cos(p));
    return {static_cast<float>(minecraft_sin(y)) * horizontal, minecraft_sin(p),
            static_cast<float>(minecraft_cos(y)) * horizontal};
}
std::uint64_t TickClock::advance(double seconds) {
    if (seconds < 0 || !std::isfinite(seconds))
        return 0;
    accumulator += seconds;
    std::uint64_t stepped = 0;
    while (accumulator + 1e-12 >= kTickSeconds) {
        accumulator -= kTickSeconds;
        ++ticks;
        ++stepped;
    }
    return stepped;
}
double clamp(double v, double lo, double hi) {
    return std::max(lo, std::min(hi, v));
}
double& Vec3::operator[](int axis) {
    return axis == 0 ? x : axis == 1 ? y : z;
}
const double& Vec3::operator[](int axis) const {
    return axis == 0 ? x : axis == 1 ? y : z;
}
bool Aabb::intersects(const Aabb& b) const {
    return float(min.x) < float(b.max.x) && float(max.x) > float(b.min.x) &&
           float(min.y) < float(b.max.y) && float(max.y) > float(b.min.y) &&
           float(min.z) < float(b.max.z) && float(max.z) > float(b.min.z);
}
Aabb Aabb::translated(Vec3 v) const {
    return {min + v, max + v};
}
Aabb Aabb::swept(Vec3 v) const {
    const auto end = translated(v);
    return {{std::min(min.x, end.min.x), std::min(min.y, end.min.y), std::min(min.z, end.min.z)},
            {std::max(max.x, end.max.x), std::max(max.y, end.max.y), std::max(max.z, end.max.z)}};
}
Aabb Aabb::expanded(Vec3 v) const {
    return swept(v);
}
Vec3 clip(const Aabb& mover, const Aabb& stationary, Vec3 motion) {
    float penetrations[3]{}, signed_depth[3]{}, direction[3]{};
    int separated = 0, axis = 0;
    for (int i = 0; i < 3; ++i)
        if (float(stationary.min[i]) >= float(stationary.max[i]))
            return motion;
    for (int i = 0; i < 3; ++i) {
        float a = float(mover.max[i]) - float(stationary.min[i]),
              b = float(stationary.max[i]) - float(mover.min[i]);
        if (std::abs(a) <= 1e-6f)
            a = 0;
        if (std::abs(b) <= 1e-6f)
            b = 0;
        const auto ap = std::max(0.f, a), bp = std::max(0.f, b);
        if (ap == 0) {
            signed_depth[i] = a;
            direction[i] = -1;
            ++separated;
            axis = i;
        } else if (bp == 0) {
            signed_depth[i] = b;
            direction[i] = 1;
            ++separated;
            axis = i;
        } else if (ap < bp) {
            penetrations[i] = ap;
            signed_depth[i] = ap;
            direction[i] = -1;
        } else {
            penetrations[i] = bp;
            signed_depth[i] = bp;
            direction[i] = 1;
        }
        if (separated > 1)
            return motion;
    }
    if (!separated) {
        int best = 0;
        for (int i = 1; i < 3; ++i)
            if (penetrations[i] < penetrations[best])
                best = i;
        const float desired = penetrations[best] * direction[best];
        motion[best] = desired > 0 ? std::max(desired, float(motion[best]))
                                   : std::min(desired, float(motion[best]));
        return motion;
    }
    const float swept = signed_depth[axis] - direction[axis] * float(motion[axis]);
    if (swept <= 0)
        return motion;
    motion[axis] = signed_depth[axis] * direction[axis];
    return motion;
}
Vec3 move(const Aabb& bounds, Vec3 movement, const std::vector<Aabb>& collision) {
    auto current = bounds;
    Vec3 out{};
    for (int axis : {1, 0, 2}) {
        Vec3 motion{};
        motion[axis] = movement[axis];
        for (auto it = collision.rbegin(); it != collision.rend(); ++it)
            motion = clip(current, *it, motion);
        current = current.translated(motion);
        out = out + motion;
    }
    return rounded(out);
}
void simulate(Player& player, Vec3 input, const std::vector<Aabb>& collision, double dt) {
    const auto before = player.velocity;
    player.velocity.x = static_cast<float>(input.x);
    player.velocity.z = static_cast<float>(input.z);
    if (player.grounded && input.y > 0)
        player.velocity.y = static_cast<float>(input.y);
    player.velocity.y = static_cast<float>(player.velocity.y - 0.08 * dt / .05);
    const auto d = move({{player.position.x - .3, player.position.y, player.position.z - .3},
                         {player.position.x + .3, player.position.y + 1.8, player.position.z + .3}},
                        player.velocity * dt, collision);
    player.position = player.position + d;
    if (d.y == 0 && before.y < 0) {
        player.grounded = true;
        player.velocity.y = 0;
    } else
        player.grounded = false;
}
} // namespace obsidian::game
