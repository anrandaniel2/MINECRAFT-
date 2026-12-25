// Frame graph: passes declare what they read and write, the graph orders them, allocates transient
// attachments and derives the barrier plan.
//
// Why a graph instead of hand-ordered passes: on a tile-based mobile GPU the expensive decisions
// are *which* attachments exist, whether their contents are loaded or discarded, and how long a
// transient lives in tile memory. Those are graph properties. Declaring a pass as "writes
// scene-colour, reads scene-depth, never stores depth" lets the graph prove the pass can be
// merged with its neighbour on the same tile, and lets it reuse an 8 MB transient from the shadow
// pass for the far-terrain pass without either pass knowing about the other.
//
// The graph is backend-neutral: `execute` drives any `gpu::Device`. Tests compile graphs without a
// device and assert ordering, culling, aliasing and barrier plans.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/base/result.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/types.hpp"

namespace obsidian::graph {

enum class PassKind : std::uint8_t { Raster = 0, Transfer };

// How a pass touches a graph resource.
enum class Access : std::uint8_t {
    Read = 0,
    Write,
    ReadWrite,
    DepthRead,
    DepthWrite,
    DepthReadWrite,
};

struct ResourceRef {
    std::string name;
    Access access = Access::Read;
};

// Physical state a resource must be in for a pass.
enum class ResourceState : std::uint8_t {
    Undefined = 0,
    Sampled,
    ColorAttachment,
    DepthAttachment,
    DepthReadOnly,
    TransferDestination,
};

[[nodiscard]] std::string_view to_string(Access access) noexcept;
[[nodiscard]] std::string_view to_string(ResourceState state) noexcept;
// The state a pass leaves a resource in, given how it touches it.
[[nodiscard]] ResourceState state_after(Access access, ResourceState previous) noexcept;

// One transition the backend must perform. Derived, never hand-written.
struct Barrier {
    std::string resource;
    ResourceState before = ResourceState::Undefined;
    ResourceState after = ResourceState::Sampled;
    std::string producer;  // pass that last wrote the resource
    std::string consumer;  // pass that needs the new state
};

struct TransientTexture {
    std::string name;
    gpu::TextureDesc desc;
};

struct PassInfo {
    std::string name;
    PassKind kind = PassKind::Raster;
    std::vector<ResourceRef> reads;
    std::vector<ResourceRef> writes;
    // Raster passes describe attachments by graph resource name.
    std::vector<gpu::ColorAttachmentDesc> color_attachments;
    bool has_depth_attachment = false;
    gpu::DepthAttachmentDesc depth_attachment;
    bool cull = true;         // false keeps the pass even if nothing reads its output
    bool side_effects = false;  // present/copy-out passes must never be culled
};

struct GraphStats {
    std::uint32_t passes_added = 0;
    std::uint32_t passes_executed = 0;
    std::uint32_t passes_culled = 0;
    std::uint64_t transient_bytes = 0;
    std::uint64_t transient_bytes_without_aliasing = 0;
    std::uint32_t transient_textures = 0;
    std::uint32_t aliased_textures = 0;
    std::uint32_t barriers = 0;
};

class RenderGraph {
public:
    RenderGraph() = default;

    void reset();

    // Resources -------------------------------------------------------------------------------
    void add_transient_texture(std::string name, gpu::TextureDesc desc);
    // Imports a texture the frame already owns (swapchain image, atlas, mesh shadow map).
    void import_texture(std::string name, base::TextureHandle texture);
    // Marks a name as the graph's final output so only passes feeding it survive culling.
    void set_output(std::string name);

    // Passes ----------------------------------------------------------------------------------
    // `record` runs while the pass is open; it must not begin or end passes itself.
    void add_raster_pass(PassInfo info, std::function<void(gpu::CommandEncoder&)> record);
    void add_transfer_pass(PassInfo info, std::function<void(gpu::CommandEncoder&)> record);

    // Compilation ------------------------------------------------------------------------------
    // Resolves dependencies, culls dead passes, assigns transient slots and builds the barrier
    // plan. Returns an error listing the offending pass when a pass reads a resource nobody
    // writes, or writes a resource twice in one pass with conflicting access.
    [[nodiscard]] base::Status compile();

    // Submission -------------------------------------------------------------------------------
    [[nodiscard]] base::Status execute(gpu::Device& device);

    [[nodiscard]] const GraphStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<std::string>& execution_order() const noexcept {
        return execution_order_;
    }
    [[nodiscard]] const std::vector<Barrier>& barriers() const noexcept { return barriers_; }
    // Slot index a transient was assigned to; tests use it to prove aliasing.
    [[nodiscard]] std::int32_t transient_slot(std::string_view name) const;

private:
    struct PassNode {
        PassInfo info;
        std::function<void(gpu::CommandEncoder&)> record;
        std::vector<std::string> dependencies;
        std::vector<std::string> outputs;
        bool reachable = true;
    };

    struct ResourceNode {
        std::string name;
        gpu::TextureDesc desc;
        bool imported = false;
        base::TextureHandle texture{};
        int first_pass = -1;
        int last_pass = -1;
        ResourceState state = ResourceState::Undefined;
        std::string last_writer;
        std::int32_t slot = -1;
    };

    [[nodiscard]] ResourceNode* resource(std::string_view name);
    [[nodiscard]] bool writes_resource(const PassInfo& info, std::string_view name) const;
    void assign_transient_slots();
    void build_barriers();

    std::map<std::string, ResourceNode> resources_;
    std::vector<PassNode> passes_;
    std::string output_;
    GraphStats stats_;
    std::vector<std::string> execution_order_;
    std::vector<Barrier> barriers_;
    std::map<std::string, base::TextureHandle> transient_handles_;
    bool compiled_ = false;
};

}  // namespace obsidian::graph
