// Sky and block light propagation.
//
// Bedrock stores two 4-bit channels per block. Obsidian keeps them as bytes in the chunk (which
// fits a cache line better than packed nibbles on ARM) and solves them with breadth-first
// propagation from emitters and from the sky. Removal uses the standard two-phase BFS: un-light
// the darkened region first, then re-propagate from its border, which is what keeps a torch
// removal from leaving a lit halo.
#pragma once

#include <cstdint>
#include <thread>
#include <unordered_set>
#include <vector>

#include "obsidian/math/vec.hpp"

namespace obsidian::world {

class World;
class ChunkColumn;

enum class LightChannel : std::uint8_t { Sky = 0, Block = 1 };

class LightEngine {
public:
    LightEngine();
    // Seeds a freshly decoded column: full skylight above the surface, then propagation into
    // caves and shaded sides. Cheap because most of a column is uniformly lit.
    void initialize_column(World& world, ChunkColumn& column);

    // Re-solves the neighbourhood after a block change. `previous` decides whether light must be
    // removed (opaque placed) before it is re-added.
    void on_block_changed(World& world, math::Vec3i position);

    // Applies any queued propagation. Called by the streamer between frames so a single frame
    // never pays for an unbounded flood.
    void process(World& world, std::uint32_t max_nodes);

    [[nodiscard]] std::uint32_t pending_nodes() const noexcept {
        return static_cast<std::uint32_t>(add_queue_.size() + remove_queue_.size());
    }
    [[nodiscard]] std::uint64_t nodes_processed() const noexcept { return processed_; }

    // Chunk columns whose light values changed since the last call, as (chunk_x, 0, chunk_z).
    // Propagation runs over several frames, so a mesh built when its column first arrived is
    // stale until the renderer rebuilds the columns this reports.
    [[nodiscard]] std::vector<math::Vec3i> take_dirty_columns();

    void clear();

private:
    struct Node {
        math::Vec3i position;
        std::uint8_t level = 0;
        LightChannel channel = LightChannel::Sky;
    };

    // Every mutating entry point checks that the caller is the thread that built the world; the
    // propagation queues are shared state and a second thread corrupts them.
    void assert_owner_thread(const char* entry) const;

    // Records that a world position's light changed so its column gets remeshed.
    void mark_dirty(math::Vec3i position);

    void seed(World& world, math::Vec3i position, LightChannel channel, std::uint8_t level);
    void remove_light(World& world, math::Vec3i position, LightChannel channel);
    void spread(World& world, std::uint32_t max_nodes);

    std::thread::id owner_;
    std::vector<Node> add_queue_;
    std::vector<Node> remove_queue_;
    std::unordered_set<std::uint64_t> dirty_columns_;
    std::uint64_t processed_ = 0;
};

}  // namespace obsidian::world
