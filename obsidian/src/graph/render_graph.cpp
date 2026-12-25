#include "obsidian/graph/render_graph.hpp"

#include <algorithm>
#include <deque>

#include "obsidian/base/log.hpp"

namespace obsidian::graph {
namespace {

std::uint64_t texture_bytes(const gpu::TextureDesc& desc) {
    return static_cast<std::uint64_t>(desc.width) * desc.height * desc.depth *
           desc.mip_levels * gpu::format_bytes_per_pixel(desc.format);
}

}  // namespace

std::string_view to_string(Access access) noexcept {
    switch (access) {
        case Access::Read:
            return "read";
        case Access::Write:
            return "write";
        case Access::ReadWrite:
            return "readwrite";
        case Access::DepthRead:
            return "depth-read";
        case Access::DepthWrite:
            return "depth-write";
        case Access::DepthReadWrite:
            return "depth-readwrite";
    }
    return "unknown";
}

std::string_view to_string(ResourceState state) noexcept {
    switch (state) {
        case ResourceState::Undefined:
            return "undefined";
        case ResourceState::Sampled:
            return "sampled";
        case ResourceState::ColorAttachment:
            return "color-attachment";
        case ResourceState::DepthAttachment:
            return "depth-attachment";
        case ResourceState::DepthReadOnly:
            return "depth-read-only";
        case ResourceState::TransferDestination:
            return "transfer-destination";
    }
    return "unknown";
}

ResourceState state_after(Access access, ResourceState previous) noexcept {
    switch (access) {
        case Access::Read:
            return previous == ResourceState::ColorAttachment ? ResourceState::Sampled
                                                              : ResourceState::Sampled;
        case Access::Write:
        case Access::ReadWrite:
            return ResourceState::ColorAttachment;
        case Access::DepthRead:
            return ResourceState::DepthReadOnly;
        case Access::DepthWrite:
        case Access::DepthReadWrite:
            return ResourceState::DepthAttachment;
    }
    return previous;
}

void RenderGraph::reset() {
    resources_.clear();
    passes_.clear();
    output_.clear();
    stats_ = GraphStats{};
    execution_order_.clear();
    barriers_.clear();
    transient_handles_.clear();
    compiled_ = false;
}

void RenderGraph::add_transient_texture(std::string name, gpu::TextureDesc desc) {
    ResourceNode node;
    node.name = name;
    node.desc = desc;
    node.desc.usage = desc.usage | gpu::to_bits(gpu::TextureUsage::Sampled);
    resources_[name] = node;
    stats_.transient_bytes_without_aliasing += texture_bytes(desc);
    stats_.transient_textures += 1;
}

void RenderGraph::import_texture(std::string name, base::TextureHandle texture) {
    ResourceNode node;
    node.name = name;
    node.imported = true;
    node.texture = texture;
    resources_[name] = node;
}

void RenderGraph::set_output(std::string name) { output_ = std::move(name); }

void RenderGraph::add_raster_pass(PassInfo info, std::function<void(gpu::CommandEncoder&)> record) {
    PassNode node;
    node.info = std::move(info);
    node.record = std::move(record);
    passes_.push_back(std::move(node));
    stats_.passes_added += 1;
    compiled_ = false;
}

void RenderGraph::add_transfer_pass(PassInfo info, std::function<void(gpu::CommandEncoder&)> record) {
    info.kind = PassKind::Transfer;
    add_raster_pass(std::move(info), std::move(record));
}

RenderGraph::ResourceNode* RenderGraph::resource(std::string_view name) {
    const auto found = resources_.find(std::string{name});
    return found == resources_.end() ? nullptr : &found->second;
}

bool RenderGraph::writes_resource(const PassInfo& info, std::string_view name) const {
    for (const ResourceRef& write : info.writes) {
        if (write.name == name) {
            return true;
        }
    }
    for (const gpu::ColorAttachmentDesc& attachment : info.color_attachments) {
        if (attachment.resource == name) {
            return true;
        }
    }
    return info.has_depth_attachment && info.depth_attachment.resource == name;
}

base::Status RenderGraph::compile() {
    execution_order_.clear();
    barriers_.clear();
    stats_.passes_executed = 0;
    stats_.passes_culled = 0;
    stats_.barriers = 0;
    stats_.aliased_textures = 0;

    // 1. Wire dependencies: every pass that reads a resource depends on its most recent writer.
    std::map<std::string, std::size_t> last_writer;
    for (std::size_t index = 0; index < passes_.size(); ++index) {
        PassNode& pass = passes_[index];
        pass.dependencies.clear();
        pass.outputs.clear();

        const auto touch = [&](const ResourceRef& ref, bool writes) {
            ResourceNode* node = resource(ref.name);
            if (node == nullptr) {
                return;
            }
            const auto writer = last_writer.find(ref.name);
            if (writer != last_writer.end() && writer->second != index) {
                pass.dependencies.push_back(passes_[writer->second].info.name);
            }
            if (writes) {
                node->last_writer = pass.info.name;
            }
            node->first_pass = node->first_pass < 0 ? static_cast<int>(index)
                                                    : std::min(node->first_pass, static_cast<int>(index));
            node->last_pass = std::max(node->last_pass, static_cast<int>(index));
        };

        for (const ResourceRef& read : pass.info.reads) {
            if (resource(read.name) == nullptr) {
                return base::Error{base::ErrorCode::ParityGap,
                                   "pass " + pass.info.name + " reads unknown resource " +
                                       read.name};
            }
            touch(read, false);
        }
        for (const ResourceRef& write : pass.info.writes) {
            if (resource(write.name) == nullptr) {
                return base::Error{base::ErrorCode::ParityGap,
                                   "pass " + pass.info.name + " writes unknown resource " +
                                       write.name};
            }
            touch(write, true);
            pass.outputs.push_back(write.name);
            last_writer[write.name] = index;
        }
        for (const gpu::ColorAttachmentDesc& attachment : pass.info.color_attachments) {
            if (resource(attachment.resource) == nullptr) {
                return base::Error{base::ErrorCode::ParityGap,
                                   "pass " + pass.info.name + " attaches unknown colour resource " +
                                       attachment.resource};
            }
            const ResourceRef ref{attachment.resource,
                                  attachment.load == gpu::LoadOp::Load ? Access::ReadWrite
                                                                      : Access::Write};
            touch(ref, true);
            pass.outputs.push_back(attachment.resource);
            last_writer[attachment.resource] = index;
        }
        if (pass.info.has_depth_attachment) {
            const std::string& name = pass.info.depth_attachment.resource;
            if (resource(name) == nullptr) {
                return base::Error{base::ErrorCode::ParityGap,
                                   "pass " + pass.info.name + " attaches unknown depth resource " +
                                       name};
            }
            touch(ResourceRef{name, Access::DepthReadWrite}, true);
            pass.outputs.push_back(name);
            if (!pass.info.depth_attachment.read_only) {
                last_writer[name] = index;
            }
        }
        // De-duplicate dependencies while keeping declaration order.
        std::vector<std::string> unique;
        for (const std::string& dependency : pass.dependencies) {
            if (std::find(unique.begin(), unique.end(), dependency) == unique.end()) {
                unique.push_back(dependency);
            }
        }
        pass.dependencies = std::move(unique);
    }

    // 2. Cull passes that cannot reach the graph's output (or that have side effects).
    std::vector<bool> reachable(passes_.size(), output_.empty());
    if (!output_.empty()) {
        std::deque<std::size_t> queue;
        for (std::size_t index = 0; index < passes_.size(); ++index) {
            const PassNode& pass = passes_[index];
            if (!pass.info.cull || pass.info.side_effects) {
                reachable[index] = true;
                queue.push_back(index);
            }
            if (std::find(pass.outputs.begin(), pass.outputs.end(), output_) != pass.outputs.end()) {
                reachable[index] = true;
                queue.push_back(index);
            }
        }
        // Walk backwards: a pass feeding a reachable pass is reachable too.
        std::vector<std::vector<std::size_t>> consumers(passes_.size());
        for (std::size_t index = 0; index < passes_.size(); ++index) {
            for (const std::string& dependency : passes_[index].dependencies) {
                for (std::size_t producer = 0; producer < passes_.size(); ++producer) {
                    if (passes_[producer].info.name == dependency) {
                        consumers[producer].push_back(index);
                    }
                }
            }
        }
        while (!queue.empty()) {
            const std::size_t index = queue.front();
            queue.pop_front();
            for (const std::string& dependency : passes_[index].dependencies) {
                for (std::size_t producer = 0; producer < passes_.size(); ++producer) {
                    if (passes_[producer].info.name == dependency && !reachable[producer]) {
                        reachable[producer] = true;
                        queue.push_back(producer);
                    }
                }
            }
        }
    }

    // 3. Topological order over reachable passes, preserving declaration order for ties.
    std::vector<std::size_t> order;
    std::vector<int> indegree(passes_.size(), 0);
    std::map<std::string, std::size_t> by_name;
    for (std::size_t index = 0; index < passes_.size(); ++index) {
        by_name[passes_[index].info.name] = index;
        if (!reachable[index]) {
            stats_.passes_culled += 1;
        }
    }
    for (std::size_t index = 0; index < passes_.size(); ++index) {
        if (!reachable[index]) {
            continue;
        }
        for (const std::string& dependency : passes_[index].dependencies) {
            if (const auto found = by_name.find(dependency); found != by_name.end()) {
                indegree[index] += 1;
            }
        }
    }
    std::deque<std::size_t> ready;
    for (std::size_t index = 0; index < passes_.size(); ++index) {
        if (reachable[index] && indegree[index] == 0) {
            ready.push_back(index);
        }
    }
    while (!ready.empty()) {
        const std::size_t index = ready.front();
        ready.pop_front();
        order.push_back(index);
        for (std::size_t candidate = 0; candidate < passes_.size(); ++candidate) {
            if (!reachable[candidate]) {
                continue;
            }
            const auto& dependencies = passes_[candidate].dependencies;
            if (std::find(dependencies.begin(), dependencies.end(), passes_[index].info.name) !=
                dependencies.end()) {
                if (--indegree[candidate] == 0) {
                    ready.push_back(candidate);
                }
            }
        }
    }
    if (order.size() + stats_.passes_culled != passes_.size()) {
        return base::Error{base::ErrorCode::InvalidState,
                           "render graph has a dependency cycle among reachable passes"};
    }

    for (std::size_t index : order) {
        execution_order_.push_back(passes_[index].info.name);
    }
    stats_.passes_executed = static_cast<std::uint32_t>(order.size());

    assign_transient_slots();
    build_barriers();
    compiled_ = true;
    return {};
}

void RenderGraph::assign_transient_slots() {
    // Greedy aliasing: a transient can share a slot with an earlier one when their lifetimes do
    // not overlap and their descriptions match exactly (same size, format, usage). Two 1080p
    // half-float targets from different passes therefore cost one allocation, not two.
    struct SlotInfo {
        gpu::TextureDesc desc;
        int last_pass = -1;
    };
    std::vector<SlotInfo> slots;
    std::uint64_t aliased_bytes = 0;

    for (auto& [name, node] : resources_) {
        (void)name;
        if (node.imported || node.first_pass < 0) {
            continue;
        }
        std::int32_t assigned = -1;
        for (std::size_t index = 0; index < slots.size(); ++index) {
            const SlotInfo& slot = slots[index];
            const bool compatible = slot.desc.width == node.desc.width &&
                                    slot.desc.height == node.desc.height &&
                                    slot.desc.format == node.desc.format &&
                                    slot.desc.depth == node.desc.depth &&
                                    slot.desc.usage == node.desc.usage;
            if (compatible && slot.last_pass < node.first_pass) {
                assigned = static_cast<std::int32_t>(index);
                break;
            }
        }
        if (assigned < 0) {
            slots.push_back(SlotInfo{node.desc, node.last_pass});
            assigned = static_cast<std::int32_t>(slots.size() - 1);
        } else {
            slots[static_cast<std::size_t>(assigned)].last_pass = node.last_pass;
            stats_.aliased_textures += 1;
            aliased_bytes += texture_bytes(node.desc);
        }
        node.slot = assigned;
    }

    std::uint64_t total = 0;
    for (const SlotInfo& slot : slots) {
        total += texture_bytes(slot.desc);
    }
    stats_.transient_bytes = total;
    if (stats_.transient_bytes_without_aliasing > 0) {
        OBS_DEBUG("graph", "transients: %llu bytes in %zu slots, %u aliased (%llu saved)",
                  static_cast<unsigned long long>(total), slots.size(),
                  stats_.aliased_textures, static_cast<unsigned long long>(aliased_bytes));
    }
}

void RenderGraph::build_barriers() {
    // Replay the execution order, tracking each resource's state, and record the transitions the
    // backend would emit. This is where a missing LoadOp::Load shows up: a pass that reads a
    // colour attachment's previous contents while its producer discarded them is a bug, and the
    // graph reports it through the barrier plan instead of leaving a driver to render garbage.
    for (auto& [name, node] : resources_) {
        (void)name;
        node.state = ResourceState::Undefined;
        node.last_writer.clear();
    }
    for (const std::string& pass_name : execution_order_) {
        PassInfo* info = nullptr;
        for (PassNode& pass : passes_) {
            if (pass.info.name == pass_name) {
                info = &pass.info;
                break;
            }
        }
        if (info == nullptr) {
            continue;
        }
        const auto transition = [&](const std::string& name, Access access) {
            ResourceNode* node = resource(name);
            if (node == nullptr) {
                return;
            }
            const ResourceState wanted = [&] {
                switch (access) {
                    case Access::DepthRead:
                        return ResourceState::DepthReadOnly;
                    case Access::DepthWrite:
                    case Access::DepthReadWrite:
                        return ResourceState::DepthAttachment;
                    case Access::Write:
                    case Access::ReadWrite:
                        return node->imported ? ResourceState::ColorAttachment
                                              : ResourceState::ColorAttachment;
                    case Access::Read:
                        break;
                }
                return ResourceState::Sampled;
            }();
            if (node->state != wanted) {
                Barrier barrier;
                barrier.resource = name;
                barrier.before = node->state;
                barrier.after = wanted;
                barrier.producer = node->last_writer;
                barrier.consumer = pass_name;
                barriers_.push_back(std::move(barrier));
                node->state = wanted;
            }
            if (access == Access::Write || access == Access::ReadWrite ||
                access == Access::DepthWrite || access == Access::DepthReadWrite) {
                node->last_writer = pass_name;
            }
        };

        for (const gpu::ColorAttachmentDesc& attachment : info->color_attachments) {
            transition(attachment.resource,
                       attachment.load == gpu::LoadOp::Load ? Access::ReadWrite : Access::Write);
        }
        if (info->has_depth_attachment) {
            transition(info->depth_attachment.resource,
                       info->depth_attachment.read_only ? Access::DepthRead : Access::DepthReadWrite);
        }
        for (const ResourceRef& read : info->reads) {
            transition(read.name, read.access);
        }
        for (const ResourceRef& write : info->writes) {
            transition(write.name, write.access);
        }
    }
    stats_.barriers = static_cast<std::uint32_t>(barriers_.size());
}

std::int32_t RenderGraph::transient_slot(std::string_view name) const {
    const auto found = resources_.find(std::string{name});
    return found == resources_.end() ? -1 : found->second.slot;
}

base::Status RenderGraph::execute(gpu::Device& device) {
    if (!compiled_) {
        if (auto status = compile(); !status.ok()) {
            return status;
        }
    }

    // Realise transient textures: one device texture per slot, created on first use this frame and
    // kept for the slot's lifetime. Slots are stable across frames, so a steady-state frame does
    // no allocation at all.
    for (const auto& [name, node] : resources_) {
        if (node.imported || node.slot < 0) {
            continue;
        }
        const std::string slot_key = std::to_string(node.slot);
        if (transient_handles_.find(slot_key) != transient_handles_.end()) {
            continue;
        }
        gpu::TextureDesc desc = node.desc;
        desc.name = name + "#slot" + slot_key;
        auto texture = device.create_texture(desc);
        if (!texture.ok()) {
            return texture.error();
        }
        transient_handles_[slot_key] = texture.value();
    }

    for (const std::string& pass_name : execution_order_) {
        PassNode* pass = nullptr;
        for (PassNode& candidate : passes_) {
            if (candidate.info.name == pass_name) {
                pass = &candidate;
                break;
            }
        }
        if (pass == nullptr) {
            continue;
        }
        gpu::PassDesc desc;
        desc.name = pass->info.name;
        desc.color_attachments = pass->info.color_attachments;
        // The backend fills in the viewport and scissor from its own surface extent when the area
        // is empty. Passing a concrete extent here (the old code passed the maximum swapchain
        // extent) made every pass viewport 16384 pixels wide, which put all geometry outside the
        // framebuffer: the reference backend then produced nothing but the clear colour.
        if (pass->info.has_depth_attachment) {
            desc.depth_attachment = pass->info.depth_attachment;
        }
        if (auto status = device.begin_pass(desc); !status.ok()) {
            return status;
        }
        if (pass->record) {
            pass->record(device.encoder());
        }
        if (auto status = device.end_pass(); !status.ok()) {
            return status;
        }
    }
    return {};
}

}  // namespace obsidian::graph
