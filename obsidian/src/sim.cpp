#include "obsidian/sim.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace obsidian::sim {
namespace {

double sane(double v) {
    if (std::isnan(v)) return 0.0;
    return std::clamp(v, double(std::numeric_limits<float>::min()),
                      double(std::numeric_limits<float>::max()));
}

int cellOf(double v) { return int(std::floor(v)); }

// AABB of the body at a candidate feet position.
struct Bounds { double minX, minY, minZ, maxX, maxY, maxZ; };

Bounds boundsAt(const Body& body, DVec3 pos) {
    double half = body.width * 0.5;
    return {pos.x - half, pos.y, pos.z - half, pos.x + half, pos.y + body.height, pos.z + half};
}

bool overlapsSolid(const CollisionWorld& world, const Bounds& b) {
    int x0 = cellOf(b.minX), x1 = cellOf(b.maxX - 1e-9);
    int y0 = cellOf(b.minY), y1 = cellOf(b.maxY - 1e-9);
    int z0 = cellOf(b.minZ), z1 = cellOf(b.maxZ - 1e-9);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
            for (int z = z0; z <= z1; ++z)
                if (world.solid(x, y, z)) return true;
    return false;
}

// Moves along one axis, clamping against solid cells. Returns true on hit.
bool moveAxis(Body& body, const CollisionWorld& world, int axis, double amount, bool& outGrounded) {
    if (amount == 0.0) return false;
    DVec3 next = body.position;
    if (axis == 0) next.x += amount;
    else if (axis == 1) next.y += amount;
    else next.z += amount;
    if (!overlapsSolid(world, boundsAt(body, next))) {
        body.position = next;
        return false;
    }
    // Binary-refine the step so we stop flush against the blocking cell.
    double lo = 0.0, hi = 1.0;
    for (int i = 0; i < 24; ++i) {
        double mid = (lo + hi) * 0.5;
        DVec3 probe = body.position;
        if (axis == 0) probe.x += amount * mid;
        else if (axis == 1) probe.y += amount * mid;
        else probe.z += amount * mid;
        if (overlapsSolid(world, boundsAt(body, probe))) hi = mid;
        else lo = mid;
    }
    DVec3 rest = body.position;
    if (axis == 0) rest.x += amount * lo;
    else if (axis == 1) rest.y += amount * lo;
    else rest.z += amount * lo;
    body.position = rest;
    if (axis == 1 && amount < 0.0) outGrounded = true;
    return true;
}

bool tryStepUp(Body& body, const CollisionWorld& world, int axis, double amount) {
    // Auto-step: lift by up to step height, move, then settle back down.
    DVec3 saved = body.position;
    body.position.y += kStepHeight;
    if (overlapsSolid(world, boundsAt(body, body.position))) {
        body.position = saved;
        return false;
    }
    bool dummy = false;
    bool hit = moveAxis(body, world, axis, amount, dummy);
    // Settle: drop until contact (bounded).
    for (int i = 0; i < 32; ++i) {
        DVec3 probe = body.position;
        probe.y -= 0.05;
        if (overlapsSolid(world, boundsAt(body, probe))) {
            body.position.y = probe.y + 0.05;
            break;
        }
        if (i == 31) { body.position = saved; return false; }
        body.position.y -= 0.05;
    }
    return !hit;
}

} // namespace

bool Simulator::inLiquid(const Body& body, const CollisionWorld& world) const {
    int x = cellOf(body.position.x), y = cellOf(body.position.y + 0.4), z = cellOf(body.position.z);
    return world.liquid(x, y, z);
}

bool Simulator::headInLiquid(const Body& body, const CollisionWorld& world) const {
    int x = cellOf(body.position.x), y = cellOf(body.position.y + body.height * 0.9), z = cellOf(body.position.z);
    return world.liquid(x, y, z);
}

TickResult Simulator::tick(Body& body, const Input& input, const CollisionWorld& world) const {
    TickResult result;
    body.velocity.x = sane(body.velocity.x);
    body.velocity.y = sane(body.velocity.y);
    body.velocity.z = sane(body.velocity.z);

    const bool wasGrounded = body.onGround;
    const bool wet = inLiquid(body, world);
    const double fallBefore = body.velocity.y;

    // Wish direction from yaw-relative input.
    double sinYaw = std::sin(input.yawRad), cosYaw = std::cos(input.yawRad);
    double wishX = input.strafe * cosYaw - input.forward * sinYaw;
    double wishZ = input.strafe * (-sinYaw) - input.forward * cosYaw;
    // Note: forward=-1 (W key mapped by caller to forward=+1) is normalised
    // by the caller; here forward>0 means "away from camera" along -Z at
    // yaw 0. wishZ uses -forward*cos to keep yaw=0 W = -Z travel.
    double wishLen = std::sqrt(wishX * wishX + wishZ * wishZ);
    if (wishLen > 1.0) { wishX /= wishLen; wishZ /= wishLen; }

    double speed = kWalkSpeed;
    if (input.sprint && !input.sneak && !wet) speed *= kSprintMultiplier;
    if (input.sneak) speed *= kSneakMultiplier;
    if (wet) speed *= 0.5;

    if (!input.flying) {
        if (wet) {
            // Buoyant swim: reduced gravity, strong drag, jump pulses up.
            body.velocity.y -= kGravity * 0.25;
            if (input.jump) body.velocity.y += 0.04;
            body.velocity.x *= kWaterDrag;
            body.velocity.z *= kWaterDrag;
            body.velocity.y *= 0.8;
        } else {
            body.velocity.y -= kGravity;
            body.velocity.y *= kAirDragY;
        }
    } else {
        double vertical = (input.jump ? 0.42 * 0.5 : 0.0) + (input.sneak ? -0.42 * 0.5 : 0.0);
        body.velocity.y = vertical;
    }

    if (body.jumpDelay > 0) --body.jumpDelay;
    bool climbing = false;
    {
        int x = cellOf(body.position.x), y = cellOf(body.position.y + 0.5), z = cellOf(body.position.z);
        climbing = world.climbable(x, y, z);
    }
    if (climbing && !wet && !input.flying) {
        if (input.jump) body.velocity.y = 0.2;
        double climbInput = input.forward;
        if (climbInput > 0.0) body.velocity.y = std::max(body.velocity.y, 0.2 * climbInput);
    }

    const bool wantsJump = input.jump && !wet && !input.flying && !climbing;
    if (wantsJump && wasGrounded && body.jumpDelay == 0) {
        body.velocity.y = kJumpVelocity;
        if (input.sprint) {
            body.velocity.x += -sinYaw * 0.2;
            body.velocity.z += -cosYaw * 0.2;
        }
        body.jumpDelay = kJumpDelayTicks;
        result.jumped = true;
    }
    if (!input.jump) body.jumpDelay = std::min(body.jumpDelay, uint8_t(0));

    // Horizontal acceleration: ground uses slipperiness-derived friction,
    // air uses the small impulse the reference simulator exposes.
    int groundX = cellOf(body.position.x), groundY = cellOf(body.position.y - 0.5), groundZ = cellOf(body.position.z);
    float slip = wasGrounded ? world.slipperiness(groundX, groundY, groundZ) : 0.6F;
    double accel = wasGrounded
                       ? std::min(1.0, 0.21600002 / std::pow(double(slip), 3.0))
                       : 0.02 * kInputImpulseMultiplierConst;
    double targetX = wishX * speed;
    double targetZ = wishZ * speed;
    double ax = (targetX - body.velocity.x) * accel;
    double az = (targetZ - body.velocity.z) * accel;
    if (input.flying) { ax = targetX * 0.2 - body.velocity.x * 0.1; az = targetZ * 0.2 - body.velocity.z * 0.1; }
    body.velocity.x += ax;
    body.velocity.z += az;
    if (wasGrounded && !input.flying && wishLen < 0.01) {
        double drag = std::pow(kGroundBaseFriction * double(slip) / 0.6, 1.0) ;
        (void)drag;
        double stop = 1.0 - std::min(1.0, accel);
        body.velocity.x *= stop;
        body.velocity.z *= stop;
    }
    if (!wasGrounded && !wet && !input.flying) {
        body.velocity.x *= kAirFriction;
        body.velocity.z *= kAirFriction;
        // Re-apply the air-control impulse after drag (vanilla order).
        body.velocity.x += wishX * 0.02 * kInputImpulseMultiplierConst;
        body.velocity.z += wishZ * 0.02 * kInputImpulseMultiplierConst;
    }

    // Integrate axis by axis (Y last so landing sets onGround reliably).
    bool groundedNow = false;
    double moveX = body.velocity.x, moveZ = body.velocity.z, moveY = body.velocity.y;
    if (moveAxis(body, world, 0, moveX, groundedNow)) {
        result.hitHorizontal = true;
        if (wasGrounded && !tryStepUp(body, world, 0, moveX)) body.velocity.x = 0.0;
        else if (wasGrounded) { /* stepped */ }
        else body.velocity.x = 0.0;
    }
    if (moveAxis(body, world, 2, moveZ, groundedNow)) {
        result.hitHorizontal = true;
        if (wasGrounded) (void)tryStepUp(body, world, 2, moveZ);
        if (body.velocity.z != 0.0 && result.hitHorizontal) {
            // Keep velocity only when a step succeeded; probe by checking
            // whether we actually advanced along Z.
            (void)0;
        }
        body.velocity.z = 0.0;
    }
    if (moveAxis(body, world, 1, moveY, groundedNow)) {
        if (moveY < 0.0) groundedNow = true;
        body.velocity.y = 0.0;
    }
    // Ground probe: standing exactly on a block counts as grounded.
    if (!groundedNow) {
        DVec3 probe = body.position;
        probe.y -= 0.001;
        groundedNow = overlapsSolid(world, boundsAt(body, probe));
    }
    body.onGround = groundedNow;
    result.moved = moveX != 0.0 || moveY != 0.0 || moveZ != 0.0;
    result.landed = groundedNow && !wasGrounded && fallBefore < -0.05;
    if (!groundedNow) result.fallDistance = std::max(0.0, -body.velocity.y);
    return result;
}

void Simulator::tickN(Body& body, const Input& input, const CollisionWorld& world, int ticks) const {
    for (int i = 0; i < ticks; ++i) (void)tick(body, input, world);
}

} // namespace obsidian::sim
