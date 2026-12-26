// Smoke tests: exercise the dependency-free layers (JSON, wire, world
// palette, meshing, fixed-step runtime, render abstraction) without a GPU
// or a server session. Exit code 0 = pass.
#include "obsidian/core.hpp"
#include "obsidian/game.hpp"
#include "obsidian/json.hpp"
#include "obsidian/meshing.hpp"
#include "obsidian/render.hpp"
#include "obsidian/sim.hpp"
#include "obsidian/wire.hpp"
#include "obsidian/world.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

void testJson() {
    using namespace obsidian::json;
    auto value = parse(R"({"a":1,"b":[true,null,"x\n"],"c":{"d":-2.5}})");
    check(value.has_value(), "json parse");
    if (!value) return;
    check(value->getInt("a") == 1, "json int field");
    const Value* b = value->find("b");
    check(b != nullptr && b->type == Value::Type::Array && b->array.size() == 3, "json array");
    check(b != nullptr && b->array[0].boolean, "json bool");
    check(b != nullptr && b->array[2].str == "x\n", "json string escape");
    const Value* c = value->find("c");
    check(c != nullptr && std::fabs(c->getNumber("d") + 2.5) < 1e-9, "json nested number");
    check(!parse("{bad").has_value(), "json rejects malformed");
    check(!parse("{} trailing").has_value(), "json rejects trailing garbage");
    // Round trip.
    auto again = parse(value->dump());
    check(again.has_value() && again->getInt("a") == 1, "json round trip");
}

void testWire() {
    std::vector<uint8_t> buf;
    obsidian::wire::appendVarU32(buf, 0x12345);
    auto read = obsidian::wire::readVarU32(buf);
    check(read.has_value() && read->first == 0x12345 && read->second == buf.size(), "varu32 round trip");
    check(obsidian::wire::zigzagDecode(obsidian::wire::zigzagEncode(-123456)) == -123456, "zigzag round trip");

    const std::array<uint8_t, 3> payload = {9, 8, 7};
    std::vector<uint8_t> packet = obsidian::wire::encodePacket(58 | (3u << 10), payload);
    check(obsidian::wire::packetId(packet) == std::optional<uint32_t>(58), "packet id masks to 10 bits");
    auto body = obsidian::wire::packetBody(packet);
    check(body.size() == 3 && body[0] == 9, "packet body");

    // Batch split: two packets; empty packet rejected.
    std::vector<uint8_t> batch;
    obsidian::wire::appendVarU32(batch, 1);
    batch.push_back(0xAA);
    obsidian::wire::appendVarU32(batch, 1);
    batch.push_back(0xBB);
    auto parts = obsidian::wire::splitBatch(batch);
    check(parts.has_value() && parts->size() == 2, "batch split");
    std::vector<uint8_t> emptyPacket;
    obsidian::wire::appendVarU32(emptyPacket, 0);
    check(!obsidian::wire::splitBatch(emptyPacket).has_value(), "batch rejects empty packet");
}

void testWorldPalette() {
    using namespace obsidian::world;
    // Uniform storage: single block id everywhere.
    PalettedStorage uniform = PalettedStorage::uniform(42);
    check(uniform.bits() == 0, "uniform storage has zero bits");
    check(uniform.runtimeIdAt(0) == 42 && uniform.runtimeIdAt(4095) == 42, "uniform palette read");

    // Packed storage built from a runtime-id layer: three distinct ids.
    std::array<uint32_t, kBlocksPerSubChunk> values{};
    values.fill(7);
    values[0] = 9;
    values[4095] = 11;
    PalettedStorage packed = PalettedStorage::fromRuntimeIds(values);
    check(packed.runtimeIdAt(0) == 9, "packed palette index 0");
    check(packed.runtimeIdAt(1) == 7, "packed palette default entry");
    check(packed.runtimeIdAt(4095) == 11, "packed palette last index");
    check(packed.runtimeId(15, 15, 15) == 11, "packed palette xyz read maps to linear 4095");
    check(packed.runtimeId(1, 1, 1) == 7, "packed palette xyz read interior");

    // World get/set across chunk boundaries, incl. negative coordinates.
    World world;
    check(world.setBlock(-1, 64, -1, 5, 0), "world setBlock negative");
    check(world.block(-1, 64, -1) == 5, "world getBlock negative");
    check(world.block(-1, 64, -2) == 0, "neighbour reads air");
    check(world.columnCount() == 1, "world column count");
}

void testMeshing() {
    using namespace obsidian::world;
    BlockRegistry registry;
    registry.ensureDefaults();
    World world;
    for (int x = 0; x < 16; ++x)
        for (int z = 0; z < 16; ++z) world.setBlock(x, 0, z, 1, 0); // stone floor
    obsidian::meshing::MeshContext ctx;
    ctx.registry = &registry;
    ctx.airId = 0;
    ctx.blockAt = [&world](int x, int y, int z) { return world.block(x, y, z); };
    auto streams = obsidian::meshing::meshSubChunk(ctx, 0, 0, 0);
    check(!streams.empty(), "mesher emits ground faces");
    check(streams.opaqueIndices.size() % 6 == 0, "mesher indices are whole quads");
    check(streams.triangleCount() > 0, "mesher triangle count");

    // Single floating block: all six faces visible.
    World single;
    single.setBlock(8, 8, 8, 1, 0);
    ctx.blockAt = [&single](int x, int y, int z) { return single.block(x, y, z); };
    auto one = obsidian::meshing::meshSubChunk(ctx, 0, 0, 0);
    check(one.opaqueIndices.size() == 36, "single block has 6 faces / 12 tris");
}

void testRuntimeFixedStep() {
    obsidian::game::Runtime runtime;
    obsidian::game::InputFrame idle;
    runtime.advance(0.0, idle);
    check(runtime.tickCount() == 0, "no tick for zero dt");
    runtime.advance(obsidian::sim::kTickSeconds * 3.0, idle);
    check(runtime.tickCount() == 3, "fixed-step accumulator ticks");
    runtime.advance(1.0, idle); // clamped: at most 0.25s consumed
    check(runtime.tickCount() <= 3 + 6, "advance clamps spiral of death");
}

void testRenderAbstraction() {
    auto renderer = obsidian::render::createNullRenderer();
    obsidian::render::RendererConfig config;
    config.width = 320;
    config.height = 240;
    config.offscreen = true;
    check(renderer->init(config), "null renderer init");
    obsidian::render::SceneFrame scene;
    obsidian::render::FrameStats stats;
    check(renderer->drawFrame(scene, stats), "null renderer draws");
    check(stats.drawCalls == 0, "empty scene has no draw calls");
    renderer->shutdown();
}

#ifdef OBSIDIAN_HAS_VULKAN
void testVulkanIfPresent() {
    auto renderer = obsidian::render::createVulkanRenderer();
    obsidian::render::RendererConfig config;
    config.width = 320;
    config.height = 240;
    config.offscreen = true;
    if (!renderer->init(config)) {
        std::printf("note: Vulkan unavailable here (%s); skipping GPU frame\n",
                    renderer->capabilities().unavailableReason.c_str());
        return;
    }
    obsidian::render::SceneFrame scene;
    obsidian::render::FrameStats stats;
    check(renderer->drawFrame(scene, stats), "vulkan offscreen frame");
    auto pixels = renderer->readbackFrame();
    check(pixels.size() == 320u * 240u * 4u, "vulkan readback size");
    renderer->shutdown();
}
#endif

} // namespace

int main() {
    testJson();
    testWire();
    testWorldPalette();
    testMeshing();
    testRuntimeFixedStep();
    testRenderAbstraction();
#ifdef OBSIDIAN_HAS_VULKAN
    testVulkanIfPresent();
#endif
    if (failures == 0) {
        std::printf("all obsidian smoke tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
}
