// Game runtime: fixed-tick player simulation glue, voxel interaction,
// inventory, camera, entities and the session pump that consumes Go-core
// bridge frames and applies them to the committed world in wire order.
#pragma once

#include "obsidian/bridge.hpp"
#include "obsidian/core.hpp"
#include "obsidian/sim.hpp"
#include "obsidian/wire.hpp"
#include "obsidian/world.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace obsidian::game {

struct ItemStack {
    int itemId = 0;
    int count = 0;
    int damage = 0;
    [[nodiscard]] bool empty() const { return itemId == 0 || count <= 0; }
};

class Inventory {
public:
    static constexpr int kHotbarSlots = 9;
    static constexpr int kMainSlots = 27;
    static constexpr int kTotalSlots = kHotbarSlots + kMainSlots;

    [[nodiscard]] const ItemStack& at(int slot) const { return slots_[size_t(clampv(slot, 0, kTotalSlots - 1))]; }
    void set(int slot, ItemStack stack);
    // Adds up to `count` of itemId; returns the unplaced remainder.
    int add(int itemId, int count, int damage = 0);
    bool removeOne(int slot);
    [[nodiscard]] int selected() const { return selected_; }
    void select(int slot) { selected_ = clampv(slot, 0, kHotbarSlots - 1); }
    [[nodiscard]] const ItemStack& selectedStack() const { return slots_[size_t(selected_)]; }

private:
    std::array<ItemStack, kTotalSlots> slots_{};
    int selected_ = 0;
};

inline constexpr float kPlayerEyeHeight = 1.62F;

struct Player {
    sim::Body body;
    float yawRad = 0.0F;
    float pitchRad = 0.0F;
    int health = 20;
    int hunger = 20;
    bool flying = false;
    bool sprinting = false;
    [[nodiscard]] Vec3 eyePosition() const {
        Vec3 p = body.position.toFloat();
        return {p.x, p.y + kPlayerEyeHeight, p.z};
    }
    [[nodiscard]] Vec3 lookDirection() const {
        float cp = std::cos(pitchRad);
        return normalize({-std::sin(yawRad) * cp, std::sin(pitchRad), -std::cos(yawRad) * cp});
    }
};

struct RayHit {
    int x = 0, y = 0, z = 0;       // block cell
    int nx = 0, ny = 0, nz = 0;    // face normal
    float distance = 0.0F;
    uint32_t blockId = 0;
};

// Amanatides & Woo voxel traversal.
[[nodiscard]] std::optional<RayHit> raycast(const world::World& world, const world::BlockRegistry& registry,
                                            Vec3 origin, Vec3 direction, float maxDistance);

struct Camera {
    Vec3 position{};
    float yawRad = 0.0F;
    float pitchRad = 0.0F;
    float fovRad = degToRad(75.0F);
    float nearPlane = 0.08F;
    float farPlane = 1200.0F;
    [[nodiscard]] Mat4 viewMatrix() const;
    [[nodiscard]] Mat4 projectionMatrix(float aspect) const;
    [[nodiscard]] Mat4 viewProjection(float aspect) const { return projectionMatrix(aspect) * viewMatrix(); }
    [[nodiscard]] Vec3 forward() const {
        float cp = std::cos(pitchRad);
        return normalize({-std::sin(yawRad) * cp, std::sin(pitchRad), -std::cos(yawRad) * cp});
    }
    [[nodiscard]] Vec3 right() const { return normalize(cross(forward(), {0, 1, 0})); }
    [[nodiscard]] Vec3 up() const { return cross(right(), forward()); }
};

struct EntityRecord {
    uint64_t id = 0;
    std::string type;
    DVec3 position;
    float yawRad = 0.0F;
    float pitchRad = 0.0F;
    int health = 20;
    bool alive = true;
};

// Packet-id table for the pump. Defaults follow the Bedrock protocol's
// well-known assignments; every id is overridable because the Go core
// forwards raw encodings and the authoritative table is generated from the
// pinned codec contract (see MIGRATION.md).
struct PacketIds {
    uint32_t levelChunk = 58;
    uint32_t updateBlock = 30;
    uint32_t updateSubChunkBlocks = 43;
    uint32_t movePlayer = 19;
    uint32_t setHealth = 22;
    uint32_t addActor = 13;
    uint32_t addPlayer = 12;
    uint32_t moveActorAbsolute = 17;
    uint32_t moveActorDelta = 18;
    uint32_t removeActor = 14;
    uint32_t setActorMotion = 20;
    uint32_t startGame = 11;
    uint32_t text = 9;
    uint32_t setTime = 10;
    uint32_t playerInput = 144;
    uint32_t inventoryContent = 49;
    uint32_t inventorySlot = 50;
    uint32_t requestChunkRadius = 37;
};

struct PumpStats {
    uint64_t framesRead = 0;
    uint64_t batches = 0;
    uint64_t packetsDecoded = 0;
    uint64_t packetsUnknown = 0;
    uint64_t decodeErrors = 0;
    uint64_t chunksApplied = 0;
    uint64_t blockUpdates = 0;
    uint64_t packsReceived = 0;
    uint64_t packBytes = 0;
};

enum class SessionState : uint8_t { Idle, Connecting, Handoff, Playing, Disconnected, Transferred };

struct InputFrame {
    float forward = 0.0F;
    float strafe = 0.0F;
    bool jump = false;
    bool sprint = false;
    bool sneak = false;
    bool useItem = false;
    bool attack = false;
    int hotbarSelect = -1;
};

class Runtime {
public:
    Runtime();
    explicit Runtime(world::BlockRegistry registry);

    // Fixed-step update: consumes whole 1/20 s ticks from the accumulator.
    void advance(double deltaSeconds, const InputFrame& input);
    // Single fixed tick (used by tests and the accumulator).
    void tick(const InputFrame& input);

    // Interaction. Returns true when a block changed.
    bool breakBlock();
    bool placeBlock();
    [[nodiscard]] std::optional<RayHit> targetBlock() const;

    // Session pump ------------------------------------------------------------
    void attachSession(std::unique_ptr<bridge::FramedStream> stream);
    [[nodiscard]] bool hasSession() const { return session_ != nullptr; }
    // Reads all immediately available frames (non-blocking drain).
    size_t pollSession();
    // Builds the outbound batch payloads in the reference flush order:
    // inventory snapshot first, then movement/input facts.
    [[nodiscard]] std::vector<std::vector<uint8_t>> buildOutboundPackets() const;
    bool flushOutbound();
    void setPacketIds(PacketIds ids) { packetIds_ = ids; }

    [[nodiscard]] world::World& world() { return world_; }
    [[nodiscard]] const world::World& world() const { return world_; }
    [[nodiscard]] const world::BlockRegistry& registry() const { return registry_; }
    [[nodiscard]] Player& player() { return player_; }
    [[nodiscard]] const Player& player() const { return player_; }
    [[nodiscard]] Inventory& inventory() { return inventory_; }
    [[nodiscard]] const Inventory& inventory() const { return inventory_; }
    [[nodiscard]] Camera camera() const;
    [[nodiscard]] SessionState sessionState() const { return sessionState_; }
    [[nodiscard]] const PumpStats& stats() const { return stats_; }
    [[nodiscard]] const std::unordered_map<uint64_t, EntityRecord>& entities() const { return entities_; }
    [[nodiscard]] uint64_t tickCount() const { return tickCount_; }
    [[nodiscard]] int32_t worldTime() const { return worldTime_; }
    [[nodiscard]] float dayTime() const { return dayTime_; } // 0..1 (0 = dawn)
    [[nodiscard]] const std::string& disconnectReason() const { return disconnectReason_; }
    [[nodiscard]] const std::vector<std::vector<uint8_t>>& receivedPacks() const { return receivedPacks_; }

private:
    struct WorldCollision final : sim::CollisionWorld {
        const world::World* world;
        const world::BlockRegistry* registry;
        WorldCollision(const world::World* w, const world::BlockRegistry* r) : world(w), registry(r) {}
        [[nodiscard]] bool solid(int x, int y, int z) const override;
        [[nodiscard]] bool liquid(int x, int y, int z) const override;
        [[nodiscard]] bool climbable(int x, int y, int z) const override;
    };

    void handlePacket(std::span<const uint8_t> encoded);
    bool handleLevelChunk(const wire::Reader& body);
    bool handleUpdateBlock(wire::Reader& body);
    bool handleMovePlayer(wire::Reader& body);
    bool handleAddActor(wire::Reader& body, bool isPlayer);
    bool handleMoveActor(wire::Reader& body, bool absolute);

    world::World world_;
    world::BlockRegistry registry_;
    sim::Simulator simulator_;
    Player player_;
    Inventory inventory_;
    std::unordered_map<uint64_t, EntityRecord> entities_;
    std::unique_ptr<bridge::FramedStream> session_;
    bridge::FrameQueue incoming_;
    PacketIds packetIds_;
    PumpStats stats_;
    SessionState sessionState_ = SessionState::Idle;
    uint64_t tickCount_ = 0;
    double accumulator_ = 0.0;
    int32_t worldTime_ = 6000;
    float dayTime_ = 0.3F;
    std::string disconnectReason_;
    std::vector<std::vector<uint8_t>> receivedPacks_;
    int64_t localPlayerId_ = 0;
};

} // namespace obsidian::game
