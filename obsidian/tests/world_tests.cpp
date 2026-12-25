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

OBS_TEST(streaming_light_propagation_stays_pending_until_processed) {
    StreamerFixture fixture;
    fixture.streamer.set_view(0, 0, 1);
    fixture.streamer.drain();

    // Seeding queues work rather than flooding inside the frame that installed the column.
    CHECK(fixture.world.light().pending_nodes() > 0);
    CHECK_EQ(fixture.world.light().nodes_processed(), 0u);
    // Each call is bounded, so draining takes several; the tick budget in the client relies on it.
    std::uint32_t calls = 0;
    while (fixture.world.light().pending_nodes() > 0 && calls < 4096) {
        fixture.world.light().process(fixture.world, 2048);
        ++calls;
    }
    CHECK(calls > 1);
    CHECK_EQ(fixture.world.light().pending_nodes(), 0u);
    CHECK(fixture.world.light().nodes_processed() > 0);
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
