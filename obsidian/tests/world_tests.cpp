// World residency and lighting.
//
// The streamer produces columns on worker threads and installs them on the frame thread. These
// cases pin that split, because it used to be broken: the generator seeded light from the worker,
// several workers grew one LightEngine queue at the same time, and the heap corruption that caused
// ended the process with Scudo's "invalid chunk state when deallocating".
#include <atomic>
#include <cstdint>

#include "obsidian/base/thread_pool.hpp"
#include "obsidian/world/block.hpp"
#include "obsidian/world/chunk.hpp"
#include "obsidian/world/light.hpp"
#include "obsidian/world/streaming.hpp"
#include "obsidian/world/world.hpp"
#include "test_harness.hpp"

using namespace obsidian;
using namespace obsidian::world;

namespace {

// The wiring the client uses: fill on the worker, light and invalidate on the frame thread.
struct StreamerFixture {
    BlockRegistry registry;
    World world{registry};
    base::ThreadPool pool{4, "world-test-pool"};
    ChunkStreamer streamer{world, pool};
    TerrainGenerator generator{20251225};
    std::atomic<int> published{0};
    std::atomic<int> produced{0};

    StreamerFixture() {
        streamer.set_producer([this](std::int32_t chunk_x, std::int32_t chunk_z,
                                     ChunkColumn& column) {
            (void)chunk_x;
            (void)chunk_z;
            generator.populate(column);
            produced.fetch_add(1, std::memory_order_relaxed);
        });
        streamer.set_publish_callback([this](ChunkColumn& column) {
            world.light().initialize_column(world, column);
            published.fetch_add(1, std::memory_order_relaxed);
        });
    }
};

}  // namespace

OBS_TEST(streaming_installs_columns_with_light) {
    StreamerFixture fixture;
    fixture.streamer.set_view(0, 0, 2);
    fixture.streamer.drain();

    CHECK(fixture.world.column_count() > 0);
    CHECK_EQ(fixture.produced.load(), static_cast<int>(fixture.world.column_count()));
    // Every installed column is lit exactly once, by the frame thread.
    CHECK_EQ(fixture.published.load(), static_cast<int>(fixture.world.column_count()));

    // Open sky above the surface reads full skylight, which only the seeding can produce.
    CHECK_EQ(fixture.world.sky_light(math::Vec3i{8, kMaxWorldY, 8}), 15);
    // And the terrain itself is opaque, so the sky does not shine through the ground.
    CHECK(fixture.registry.is_opaque(fixture.world.block(math::Vec3i{8, 8, 8})) ||
          fixture.world.block(math::Vec3i{8, 8, 8}).id == kAirBlock);
}

OBS_TEST(roofed_pockets_are_queued_for_propagation_and_the_flood_is_bounded) {
    // Seeding a column writes its open-sky levels directly and queues only the frontier: the cells
    // that border something darker. Queueing the whole air volume instead put ~64k nodes per column
    // through propagation, which the per-tick budget could never drain — meshes were built before
    // their light arrived and the terrain rendered almost black.
    BlockRegistry registry;
    World world{registry};
    TerrainGenerator generator{20251225};
    ChunkColumn& column = world.ensure_column(0, 0);
    generator.populate(column);
    const std::int32_t surface = world.highest_block(8, 8);
    const std::int32_t roof = surface + 4;
    for (std::int32_t x = 4; x < 12; ++x) {
        for (std::int32_t z = 4; z < 12; ++z) {
            world.set_block(math::Vec3i{x, roof, z}, BlockState{kStoneBlock, 0});
        }
    }

    world.light().initialize_column(world, column);

    // Open sky is written by the seeding itself, not by a flood.
    CHECK_EQ(world.sky_light(math::Vec3i{8, kMaxWorldY, 8}), 15);
    // A cell under the roof is shaded until propagation carries light in from the roof's edge.
    const math::Vec3i pocket{8, roof - 1, 8};
    CHECK_EQ(world.sky_light(pocket), 0);
    CHECK(world.light().pending_nodes() > 0);
    CHECK(world.light().pending_nodes() < 4096);

    // A single bounded call may only visit as many nodes as it was given.
    const std::uint64_t before = world.light().nodes_processed();
    world.light().process(world, 1);
    CHECK(world.light().nodes_processed() - before <= 1u);

    std::uint32_t calls = 0;
    while (world.light().pending_nodes() > 0 && calls < 4096) {
        world.light().process(world, 1u << 12);
        ++calls;
    }
    CHECK_EQ(world.light().pending_nodes(), 0u);
    CHECK(world.sky_light(pocket) > 0);
}

OBS_TEST(populate_writes_only_the_column_it_is_given) {
    // The generator runs on a worker, so it must not need a World at all: a column filled this way
    // still has terrain, and lighting is the installer's job.
    TerrainGenerator generator{7};
    ChunkColumn column{math::Vec3i{32, 0, 32}};
    generator.populate(column);

    CHECK(column.position().x == 32);
    CHECK(column.position().z == 32);
    bool any_solid = false;
    for (std::int32_t y = kMinWorldY; y <= kMaxWorldY && !any_solid; ++y) {
        any_solid = column.get(0, y, 0).id != kAirBlock;
    }
    CHECK(any_solid);
    // No light work happened here: a column that has never been lit reports the unseeded default
    // (open sky above the surface) and no block light at all.
    CHECK_EQ(column.sky_light(0, kMaxWorldY, 0), 15);
    CHECK_EQ(column.block_light(0, kMaxWorldY, 0), 0);
}

OBS_TEST(evicted_terrain_reads_as_open_sky) {
    StreamerFixture fixture;
    fixture.streamer.set_view(0, 0, 1);
    fixture.streamer.drain();
    const std::size_t before = fixture.world.column_count();
    CHECK(before > 0);
    CHECK(fixture.world.column_count() > 1);
    CHECK(fixture.world.remove_column(0, 0));
    CHECK_EQ(fixture.world.column_count(), before - 1);
    // Residency is what makes a column dark: without it the world answers as unloaded open sky,
    // which is the convention the mesher and the lighting flood both rely on.
    CHECK_EQ(fixture.world.sky_light(math::Vec3i{8, kMaxWorldY, 8}), 15);
    CHECK_EQ(fixture.world.block(math::Vec3i{8, 8, 8}).id, kAirBlock);
}
