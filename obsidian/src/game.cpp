#include "obsidian/game.hpp"

#include "obsidian/json.hpp"

#include <cmath>
#include <limits>

namespace obsidian::game {

// ---- Inventory --------------------------------------------------------------

void Inventory::set(int slot, ItemStack stack) {
    if (slot < 0 || slot >= kTotalSlots) return;
    slots_[size_t(slot)] = stack;
}

int Inventory::add(int itemId, int count, int damage) {
    int remaining = count;
    for (auto& slot : slots_) {
        if (remaining <= 0) break;
        if (slot.itemId == itemId && slot.damage == damage && slot.count > 0 && slot.count < 64) {
            int moved = std::min(remaining, 64 - slot.count);
            slot.count += moved;
            remaining -= moved;
        }
    }
    for (auto& slot : slots_) {
        if (remaining <= 0) break;
        if (slot.empty()) {
            int moved = std::min(remaining, 64);
            slot = {itemId, moved, damage};
            remaining -= moved;
        }
    }
    return remaining;
}

bool Inventory::removeOne(int slot) {
    if (slot < 0 || slot >= kTotalSlots || slots_[size_t(slot)].empty()) return false;
    if (--slots_[size_t(slot)].count <= 0) slots_[size_t(slot)] = {};
    return true;
}

// ---- Raycast ----------------------------------------------------------------

std::optional<RayHit> raycast(const world::World& world, const world::BlockRegistry& registry,
                              Vec3 origin, Vec3 direction, float maxDistance) {
    float len = length(direction);
    if (len <= 1e-9F) return std::nullopt;
    Vec3 dir = direction * (1.0F / len);
    int x = int(std::floor(origin.x));
    int y = int(std::floor(origin.y));
    int z = int(std::floor(origin.z));
    auto step = [&](float d) { return d > 0 ? 1 : -1; };
    int stepX = step(dir.x), stepY = step(dir.y), stepZ = step(dir.z);
    auto tDelta = [&](float d) { return d != 0.0F ? std::abs(1.0F / d) : std::numeric_limits<float>::infinity(); };
    float tMaxX = tDelta(dir.x) * (dir.x > 0 ? (float(x + 1) - origin.x) : (origin.x - float(x)));
    float tMaxY = tDelta(dir.y) * (dir.y > 0 ? (float(y + 1) - origin.y) : (origin.y - float(y)));
    float tMaxZ = tDelta(dir.z) * (dir.z > 0 ? (float(z + 1) - origin.z) : (origin.z - float(z)));
    float t = 0.0F;
    int nx = 0, ny = 0, nz = 0;
    for (int i = 0; i < 256; ++i) {
        uint32_t id = world.block(x, y, z);
        const world::BlockDef& def = registry.at(id);
        if (id != 0 && def.solid && !def.liquid) {
            RayHit hit;
            hit.x = x; hit.y = y; hit.z = z;
            hit.nx = nx; hit.ny = ny; hit.nz = nz;
            hit.distance = t;
            hit.blockId = id;
            return hit;
        }
        if (tMaxX < tMaxY && tMaxX < tMaxZ) {
            x += stepX; t = tMaxX; tMaxX += tDelta(dir.x);
            nx = -stepX; ny = 0; nz = 0;
        } else if (tMaxY < tMaxZ) {
            y += stepY; t = tMaxY; tMaxY += tDelta(dir.y);
            nx = 0; ny = -stepY; nz = 0;
        } else {
            z += stepZ; t = tMaxZ; tMaxZ += tDelta(dir.z);
            nx = 0; ny = 0; nz = -stepZ;
        }
        if (t > maxDistance) return std::nullopt;
    }
    return std::nullopt;
}

// ---- Camera -----------------------------------------------------------------

Mat4 Camera::viewMatrix() const {
    Vec3 target = position + forward();
    return Mat4::lookAt(position, target, {0, 1, 0});
}

Mat4 Camera::projectionMatrix(float aspect) const {
    return Mat4::perspective(fovRad, aspect, nearPlane, farPlane);
}

// ---- Runtime ----------------------------------------------------------------

bool Runtime::WorldCollision::solid(int x, int y, int z) const {
    uint32_t id = world->block(x, y, z);
    return registry->at(id).solid && !registry->at(id).liquid;
}

bool Runtime::WorldCollision::liquid(int x, int y, int z) const {
    return registry->at(world->block(x, y, z)).liquid;
}

bool Runtime::WorldCollision::climbable(int x, int y, int z) const {
    const auto& def = registry->at(world->block(x, y, z));
    return def.name == "minecraft:ladder" || def.name == "minecraft:vine" || def.name == "minecraft:scaffolding";
}

Runtime::Runtime() : Runtime(world::BlockRegistry{}) {
    registry_.ensureDefaults();
}

Runtime::Runtime(world::BlockRegistry registry) : registry_(std::move(registry)) {
    if (registry_.size() == 0) registry_.ensureDefaults();
    player_.body.position = {0.5, 66.0, 0.5};
}

void Runtime::advance(double deltaSeconds, const InputFrame& input) {
    accumulator_ = std::min(accumulator_ + deltaSeconds, 0.25); // avoid spiral of death
    while (accumulator_ >= sim::kTickSeconds) {
        tick(input);
        accumulator_ -= sim::kTickSeconds;
    }
}

void Runtime::tick(const InputFrame& input) {
    ++tickCount_;
    if (input.hotbarSelect >= 0) inventory_.select(input.hotbarSelect);
    if (input.sprint && input.forward > 0.0F) player_.sprinting = true;
    if (input.forward <= 0.0F) player_.sprinting = false;

    sim::Input simInput;
    simInput.forward = input.forward;
    simInput.strafe = input.strafe;
    simInput.yawRad = player_.yawRad;
    simInput.jump = input.jump;
    simInput.sprint = player_.sprinting;
    simInput.sneak = input.sneak;
    simInput.flying = player_.flying;

    WorldCollision collision{&world_, &registry_};
    (void)simulator_.tick(player_.body, simInput, collision);

    ++worldTime_;
    dayTime_ = float((worldTime_ % 24000) + 24000) / 24000.0F;

    if (input.attack) (void)breakBlock();
    if (input.useItem) (void)placeBlock();
}

Camera Runtime::camera() const {
    Camera cam;
    cam.position = player_.eyePosition();
    cam.yawRad = player_.yawRad;
    cam.pitchRad = player_.pitchRad;
    if (player_.flying) cam.fovRad = degToRad(75.0F);
    return cam;
}

std::optional<RayHit> Runtime::targetBlock() const {
    return raycast(world_, registry_, player_.eyePosition(), player_.lookDirection(), 6.0F);
}

bool Runtime::breakBlock() {
    auto hit = targetBlock();
    if (!hit) return false;
    const auto& def = registry_.at(hit->blockId);
    if (def.name == "minecraft:bedrock" && !player_.flying) return false;
    bool changed = world_.setBlock(hit->x, hit->y, hit->z, 0, 0);
    if (changed) {
        // Simple loot: mined blocks drop one unit into inventory (the
        // server-authoritative inventory packets later reconcile counts).
        inventory_.add(int(hit->blockId), 1);
    }
    return changed;
}

bool Runtime::placeBlock() {
    auto hit = targetBlock();
    if (!hit) return false;
    ItemStack held = inventory_.selectedStack();
    if (held.empty()) return false;
    int x = hit->x + hit->nx, y = hit->y + hit->ny, z = hit->z + hit->nz;
    // Never place inside the player body.
    const auto& body = player_.body;
    int px = int(std::floor(body.position.x)), pz = int(std::floor(body.position.z));
    int py = int(std::floor(body.position.y));
    if (x == px && z == pz && (y == py || y == py + 1)) return false;
    if (world_.block(x, y, z) != 0) return false;
    if (!world_.setBlock(x, y, z, uint32_t(held.itemId), 0)) return false;
    inventory_.removeOne(inventory_.selected());
    return true;
}

// ---- Session pump -----------------------------------------------------------

void Runtime::attachSession(std::unique_ptr<bridge::FramedStream> stream) {
    session_ = std::move(stream);
    sessionState_ = SessionState::Connecting;
}

size_t Runtime::pollSession() {
    if (!session_) return 0;
    size_t handled = 0;
    std::vector<uint8_t> frame;
    // Drain whatever is already buffered: poll via short timeouts is owned
    // by the platform loop; here we attempt blocking reads only when the
    // queue has work or the stream reports data through readFrame errors.
    // To stay non-blocking on POSIX sockets, set a tiny receive timeout.
    session_->setTimeoutMillis(1, 1000);
    while (session_->isOpen()) {
        if (!session_->readFrame(frame, bridge::kMaxFrameLen)) break;
        ++stats_.framesRead;
        ++handled;
        std::string error;
        auto message = bridge::parseSessionFrame(frame, error);
        if (!message) {
            ++stats_.decodeErrors;
            continue;
        }
        if (std::holds_alternative<bridge::HandoffMessage>(*message)) {
            sessionState_ = SessionState::Handoff;
            const auto& handoff = std::get<bridge::HandoffMessage>(*message);
            for (const auto& packet : handoff.startupPackets) handlePacket(packet);
            sessionState_ = SessionState::Playing;
        } else if (std::holds_alternative<bridge::BatchMessage>(*message)) {
            ++stats_.batches;
            for (const auto& packet : std::get<bridge::BatchMessage>(*message).packets) handlePacket(packet);
        } else if (std::holds_alternative<bridge::PackDataMessage>(*message)) {
            const auto& pack = std::get<bridge::PackDataMessage>(*message);
            ++stats_.packsReceived;
            stats_.packBytes += pack.bytes.size();
            receivedPacks_.push_back(pack.bytes);
        } else if (std::holds_alternative<bridge::TransferMessage>(*message)) {
            sessionState_ = SessionState::Transferred;
            disconnectReason_ = std::get<bridge::TransferMessage>(*message).json;
            session_->close();
            break;
        } else if (std::holds_alternative<bridge::DisconnectMessage>(*message)) {
            sessionState_ = SessionState::Disconnected;
            disconnectReason_ = std::get<bridge::DisconnectMessage>(*message).json;
            session_->close();
            break;
        }
    }
    return handled;
}

void Runtime::handlePacket(std::span<const uint8_t> encoded) {
    auto id = wire::packetId(encoded);
    if (!id) { ++stats_.decodeErrors; return; }
    wire::Reader body(wire::packetBody(encoded));
    bool handled = true;
    if (*id == packetIds_.levelChunk) handled = handleLevelChunk(body);
    else if (*id == packetIds_.updateBlock) handled = handleUpdateBlock(body);
    else if (*id == packetIds_.movePlayer) handled = handleMovePlayer(body);
    else if (*id == packetIds_.addActor) handled = handleAddActor(body, false);
    else if (*id == packetIds_.addPlayer) handled = handleAddActor(body, true);
    else if (*id == packetIds_.moveActorAbsolute) handled = handleMoveActor(body, true);
    else if (*id == packetIds_.moveActorDelta) handled = handleMoveActor(body, false);
    else if (*id == packetIds_.removeActor) {
        uint64_t actorId = body.readVarU32();
        entities_.erase(actorId);
    } else if (*id == packetIds_.setHealth) {
        uint64_t actorId = body.readVarU32();
        int32_t health = body.readVarI32();
        auto it = entities_.find(actorId);
        if (it != entities_.end()) it->second.health = health;
        if (int64_t(actorId) == localPlayerId_) player_.health = health;
    } else if (*id == packetIds_.setTime) {
        worldTime_ = body.readVarI32();
    } else if (*id == packetIds_.startGame) {
        // Startup packets end with StartGame; the session is playable once
        // the handoff drain completes. Identity fields are parsed by the
        // login layer from the handoff metadata JSON.
        if (body.remaining() >= 8) (void)body.readLE64();
    } else {
        handled = false;
    }
    if (handled && body.ok()) {
        ++stats_.packetsDecoded;
    } else if (handled) {
        ++stats_.decodeErrors;
    } else {
        ++stats_.packetsUnknown;
    }
}

bool Runtime::handleLevelChunk(const wire::Reader& bodyConst) {
    wire::Reader body = bodyConst;
    (void)body.readVarI32(); // dimension
    int32_t chunkX = int32_t(body.readLE32());
    int32_t chunkZ = int32_t(body.readLE32());
    uint32_t subCount = body.readVarU32();
    bool cacheEnabled = body.readBool();
    if (!body.ok() || subCount > 24) return false;
    auto payload = body.readRest();
    world::BlockIdResolver resolver;
    resolver.air = 0;
    for (uint32_t i = 0; i < subCount; ++i) {
        if (cacheEnabled) {
            // Blob-cache hashes precede sub-chunk payloads; the hash bytes
            // are consumed by the cache layer in the reference client. Our
            // decoder skips them when present in the fixture encoding.
            if (payload.size() < 8) return false;
            payload = payload.subspan(8);
        }
        auto [subChunk, consumed] = world::SubChunk::decodePrefix(payload, resolver);
        if (consumed == 0) return false;
        payload = payload.subspan(consumed);
        int subY = world::kMinChunkY / 16 + int(i);
        world_.applySubChunk(chunkX, chunkZ, subY, std::move(subChunk));
        ++stats_.chunksApplied;
    }
    return body.ok();
}

bool Runtime::handleUpdateBlock(wire::Reader& body) {
    int32_t x = body.readVarI32();
    int32_t y = body.readVarI32();
    int32_t z = body.readVarI32();
    uint32_t layer = body.readVarU32();
    uint32_t blockId = body.readVarU32();
    if (!body.ok()) return false;
    if (world_.setBlock(x, y, z, blockId, 0, layer)) ++stats_.blockUpdates;
    return body.ok();
}

bool Runtime::handleMovePlayer(wire::Reader& body) {
    uint64_t actorId = body.readVarU32();
    float x = body.readF32(), y = body.readF32(), z = body.readF32();
    float yaw = body.readF32(), pitch = body.readF32();
    if (!body.ok()) return false;
    if (int64_t(actorId) == localPlayerId_ || localPlayerId_ == 0) {
        player_.body.position = {x, y, z};
        player_.yawRad = yaw;
        player_.pitchRad = pitch;
        if (localPlayerId_ == 0) localPlayerId_ = int64_t(actorId);
    } else {
        auto& entity = entities_[actorId];
        entity.id = actorId;
        entity.position = {x, y, z};
        entity.yawRad = yaw;
        entity.pitchRad = pitch;
    }
    return body.ok();
}

bool Runtime::handleAddActor(wire::Reader& body, bool isPlayer) {
    uint64_t actorId = body.readVarU32();
    uint64_t uniqueId = body.readVarU32();
    (void)uniqueId;
    float x = body.readF32(), y = body.readF32(), z = body.readF32();
    if (!body.ok()) return false;
    EntityRecord record;
    record.id = actorId;
    record.type = isPlayer ? "player" : "actor";
    record.position = {x, y, z};
    entities_[actorId] = record;
    if (localPlayerId_ == 0) localPlayerId_ = int64_t(actorId);
    return body.ok();
}

bool Runtime::handleMoveActor(wire::Reader& body, bool absolute) {
    uint64_t actorId = body.readVarU32();
    auto it = entities_.find(actorId);
    if (it == entities_.end()) return false;
    if (absolute) {
        float x = body.readF32(), y = body.readF32(), z = body.readF32();
        it->second.position = {x, y, z};
    } else {
        float dx = body.readF32(), dy = body.readF32(), dz = body.readF32();
        it->second.position.x += dx;
        it->second.position.y += dy;
        it->second.position.z += dz;
    }
    return body.ok();
}

std::vector<std::vector<uint8_t>> Runtime::buildOutboundPackets() const {
    std::vector<std::vector<uint8_t>> packets;
    // 1) Inventory snapshot for the selected hotbar (fact order preserved
    //    from the reference pump: inventory before movement input).
    {
        wire::Writer w;
        const ItemStack& held = inventory_.selectedStack();
        w.varI32(inventory_.selected());
        w.varU32(uint32_t(held.itemId));
        w.varI32(held.count);
        packets.push_back(wire::encodePacket(packetIds_.inventorySlot, w.data()));
    }
    // 2) Movement/input facts for this tick.
    {
        wire::Writer w;
        const sim::Body& body = player_.body;
        w.f32(float(body.position.x));
        w.f32(float(body.position.y));
        w.f32(float(body.position.z));
        w.f32(player_.yawRad);
        w.f32(player_.pitchRad);
        w.boolean(body.onGround);
        packets.push_back(wire::encodePacket(packetIds_.playerInput, w.data()));
    }
    return packets;
}

bool Runtime::flushOutbound() {
    if (!session_) return false;
    auto packets = buildOutboundPackets();
    auto frame = bridge::buildBatchFrame(packets);
    if (!session_->writeFrame(frame)) return false;
    return true;
}

} // namespace obsidian::game
