#include "obsidian/world/streaming.hpp"

#include <algorithm>
#include <thread>

#include "obsidian/base/time.hpp"

namespace obsidian::world {

ChunkStreamer::ChunkStreamer(World& world, base::ThreadPool& pool) : world_(world), pool_(pool) {}

ChunkStreamer::~ChunkStreamer() {
    // Wait for in-flight workers so their captured references die before the world does.
    while (in_flight_.load(std::memory_order_acquire) > 0) {
        std::this_thread::yield();
    }
}

void ChunkStreamer::set_view(std::int32_t chunk_x, std::int32_t chunk_z, std::int32_t radius) {
    if (chunk_x == centre_x_ && chunk_z == centre_z_ && radius == radius_) {
        return;
    }
    centre_x_ = chunk_x;
    centre_z_ = chunk_z;
    radius_ = std::max(radius, 0);
    view_changed_ = true;
    view_generation_.fetch_add(1, std::memory_order_acq_rel);
}

void ChunkStreamer::dispatch() {
    if (!view_changed_ && !request_queue_.empty()) {
        // Continue the existing queue; a view change rebuilds it from scratch below.
        return;
    }
    if (view_changed_) {
        view_changed_ = false;
        request_queue_.clear();
        const auto positions = world_.columns_by_distance(centre_x_, centre_z_, radius_);
        for (const math::Vec3i& position : positions) {
            const std::uint64_t key = column_key(position.x, position.z);
            if (world_.has_column(position.x, position.z) || requested_.count(key) != 0u) {
                continue;
            }
            request_queue_.push_back(position);
        }
    }
}

void ChunkStreamer::release_far_columns() {
    const std::int32_t limit = radius_ + 2;
    std::vector<std::uint64_t> evict;
    world_.for_each_column([&](ChunkColumn& column) {
        const std::int32_t cx = math::floor_div(column.position().x, kSectionSize);
        const std::int32_t cz = math::floor_div(column.position().z, kSectionSize);
        if (std::abs(cx - centre_x_) > limit || std::abs(cz - centre_z_) > limit) {
            evict.push_back(column_key(cx, cz));
        }
    });
    for (std::uint64_t key : evict) {
        const auto cx = static_cast<std::int32_t>(key >> 32u);
        const auto cz = static_cast<std::int32_t>(key & 0xffffffffu);
        if (world_.remove_column(cx, cz)) {
            ++stats_.columns_evicted;
        }
    }
}

std::uint32_t ChunkStreamer::update(std::uint32_t budget) {
    dispatch();
    release_far_columns();

    // Dispatch up to one column per worker beyond the current in-flight count.
    const std::size_t dispatch_limit = pool_.worker_count();
    while (!request_queue_.empty() && in_flight_.load(std::memory_order_acquire) < dispatch_limit) {
        const math::Vec3i position = request_queue_.front();
        request_queue_.pop_front();
        const std::uint64_t key = column_key(position.x, position.z);
        if (world_.has_column(position.x, position.z)) {
            continue;
        }
        requested_.insert(key);
        ++stats_.in_flight;
        in_flight_.fetch_add(1, std::memory_order_acq_rel);
        const std::uint64_t generation = view_generation_.load(std::memory_order_acquire);
        pool_.submit(
            [this, position, generation] {
                Job job;
                job.chunk_x = position.x;
                job.chunk_z = position.z;
                job.column = std::make_unique<ChunkColumn>(
                    math::Vec3i{position.x * kSectionSize, 0, position.z * kSectionSize});
                const double start = base::monotonic_seconds();
                if (producer_) {
                    producer_(position.x, position.z, *job.column);
                }
                const double elapsed = base::monotonic_seconds() - start;
                {
                    std::lock_guard<std::mutex> guard(completed_mutex_);
                    total_produce_seconds_ += elapsed;
                    if (generation == view_generation_.load(std::memory_order_relaxed)) {
                        completed_.push_back(std::move(job));
                    }
                }
                in_flight_.fetch_sub(1, std::memory_order_acq_rel);
            },
            base::TaskPriority::High);
    }
    stats_.in_flight = in_flight_.load(std::memory_order_acquire);
    stats_.pending_columns = static_cast<std::uint32_t>(request_queue_.size());

    // Install finished columns within the frame's budget.
    std::uint32_t installed = 0;
    while (installed < budget) {
        Job job;
        {
            std::lock_guard<std::mutex> guard(completed_mutex_);
            if (completed_.empty()) {
                break;
            }
            job = std::move(completed_.front());
            completed_.pop_front();
        }
        const std::uint64_t key = column_key(job.chunk_x, job.chunk_z);
        requested_.erase(key);
        if (job.column) {
            const math::Vec3i base = job.column->position();
            ChunkColumn& destination = world_.ensure_column(
                math::floor_div(base.x, kSectionSize), math::floor_div(base.z, kSectionSize));
            destination = std::move(*job.column);
            if (on_publish_) {
                on_publish_(destination);
            }
            ++stats_.columns_produced;
            ++installed;
        }
    }
    stats_.resident_columns = static_cast<std::uint32_t>(world_.column_count());
    if (stats_.columns_produced > 0) {
        double produce_seconds = 0.0;
        {
            // The workers add to this under the same lock; reading it unlocked was a real race.
            std::lock_guard<std::mutex> guard(completed_mutex_);
            produce_seconds = total_produce_seconds_;
        }
        stats_.average_produce_ms =
            1000.0 * produce_seconds / static_cast<double>(stats_.columns_produced);
    }
    return installed;
}

void ChunkStreamer::drain() {
    for (;;) {
        const std::uint32_t installed = update(64);
        const std::uint32_t remaining = in_flight_.load(std::memory_order_acquire);
        std::size_t queued = 0;
        {
            std::lock_guard<std::mutex> guard(completed_mutex_);
            queued = completed_.size();
        }
        if (remaining == 0 && queued == 0 && installed == 0 &&
            (request_queue_.empty() || !producer_)) {
            return;
        }
        if (remaining == 0 && queued == 0 && installed == 0) {
            return;
        }
    }
}

}  // namespace obsidian::world
