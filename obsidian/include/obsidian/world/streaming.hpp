// Terrain residency: which columns are loaded, in what order, and on which thread.
//
// The reference client's chunk pipeline is the model: a bounded set of requests published in
// distance order, worker threads produce columns, and the frame thread applies finished columns in
// a bounded slice so a burst of arrivals cannot stall a frame. Obsidian keeps that shape with one
// producer callback, so the same streamer serves generated local worlds and decoded server chunks.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

#include "obsidian/base/thread_pool.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::world {

struct StreamStats {
    std::uint32_t resident_columns = 0;
    std::uint32_t pending_columns = 0;
    std::uint32_t in_flight = 0;
    std::uint64_t columns_produced = 0;
    std::uint64_t columns_evicted = 0;
    double average_produce_ms = 0.0;
};

class ChunkStreamer {
public:
    // Produces the contents of one column. Runs on a worker thread; it may only touch the column it
    // is given and immutable inputs.
    using ColumnProducer = std::function<void(std::int32_t chunk_x, std::int32_t chunk_z,
                                              ChunkColumn& column)>;
    // Called on the frame thread after a produced column is installed in the world. The game uses
    // it to schedule meshing; tests use it to observe publication order.
    using PublishCallback = std::function<void(ChunkColumn& column)>;

    ChunkStreamer(World& world, base::ThreadPool& pool);
    ~ChunkStreamer();

    void set_producer(ColumnProducer producer) { producer_ = std::move(producer); }
    void set_publish_callback(PublishCallback callback) { on_publish_ = std::move(callback); }

    // Sets the residency set. Columns outside `radius + 1` are released on the next update.
    void set_view(std::int32_t chunk_x, std::int32_t chunk_z, std::int32_t radius);

    // Dispatches requests and installs finished columns within `budget` (count of columns). Returns
    // how many columns were installed.
    std::uint32_t update(std::uint32_t budget = 4);

    // Blocks until every dispatched column is installed. Tests use it instead of sleeping.
    void drain();

    [[nodiscard]] const StreamStats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::int32_t radius() const noexcept { return radius_; }

private:
    struct Job {
        std::int32_t chunk_x = 0;
        std::int32_t chunk_z = 0;
        std::unique_ptr<ChunkColumn> column;
    };

    void dispatch();
    void release_far_columns();

    World& world_;
    base::ThreadPool& pool_;
    ColumnProducer producer_;
    PublishCallback on_publish_;

    std::int32_t centre_x_ = 0;
    std::int32_t centre_z_ = 0;
    std::int32_t radius_ = 0;
    bool view_changed_ = true;
    // Workers compare their job's generation against the live one, so a view change on the frame
    // thread and that comparison must not race.
    std::atomic<std::uint64_t> view_generation_{1};

    std::deque<math::Vec3i> request_queue_;
    std::unordered_set<std::uint64_t> requested_;
    std::mutex completed_mutex_;
    std::deque<Job> completed_;
    std::atomic<std::uint32_t> in_flight_{0};
    StreamStats stats_;
    // Written by workers and read by the frame thread, both under `completed_mutex_`.
    double total_produce_seconds_ = 0.0;
};

}  // namespace obsidian::world
