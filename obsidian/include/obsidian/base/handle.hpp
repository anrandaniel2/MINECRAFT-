// Generation-checked handles and the pool that hands them out.
//
// GPU resources, chunk columns, mesh allocations and UI nodes all live in flat arrays and are
// referenced by handle. A handle records a slot index plus the slot's generation, so a stale
// handle can never alias a recycled resource: `Pool::get` returns null instead of a wrong
// object. This is the type-safe replacement for raw pointer ownership the project standard asks
// for, at the cost of four bytes per reference.
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace obsidian::base {

template <typename Tag>
class Handle {
public:
    using ValueType = std::uint32_t;

    static constexpr ValueType kInvalidIndex = std::numeric_limits<ValueType>::max();

    constexpr Handle() noexcept = default;
    constexpr Handle(ValueType index, ValueType generation) noexcept
        : index_(index), generation_(generation) {}

    [[nodiscard]] constexpr bool valid() const noexcept { return index_ != kInvalidIndex; }
    [[nodiscard]] constexpr ValueType index() const noexcept { return index_; }
    [[nodiscard]] constexpr ValueType generation() const noexcept { return generation_; }

    // Stable 64-bit key for caches and hash maps.
    [[nodiscard]] constexpr std::uint64_t key() const noexcept {
        return (static_cast<std::uint64_t>(generation_) << 32u) | index_;
    }

    friend constexpr bool operator==(Handle lhs, Handle rhs) noexcept {
        return lhs.index_ == rhs.index_ && lhs.generation_ == rhs.generation_;
    }
    friend constexpr bool operator!=(Handle lhs, Handle rhs) noexcept { return !(lhs == rhs); }

private:
    ValueType index_ = kInvalidIndex;
    ValueType generation_ = 0;
};

// Slot allocator with a free list. `T` must be default constructible or supplied via `emplace`.
template <typename T, typename Tag>
class Pool {
public:
    using HandleType = Handle<Tag>;

    [[nodiscard]] HandleType insert(T value) {
        std::uint32_t slot = 0;
        if (!free_.empty()) {
            slot = free_.back();
            free_.pop_back();
            slots_[slot].value = std::move(value);
            slots_[slot].occupied = true;
        } else {
            slot = static_cast<std::uint32_t>(slots_.size());
            slots_.push_back(Slot{std::move(value), next_generation(), true});
        }
        ++size_;
        return HandleType{slot, slots_[slot].generation};
    }

    [[nodiscard]] bool erase(HandleType handle) noexcept {
        if (!contains(handle)) {
            return false;
        }
        Slot& slot = slots_[handle.index()];
        slot.occupied = false;
        slot.value = T{};
        slot.generation = next_generation();
        free_.push_back(handle.index());
        --size_;
        return true;
    }

    [[nodiscard]] bool contains(HandleType handle) const noexcept {
        return handle.valid() && handle.index() < slots_.size() &&
               slots_[handle.index()].occupied &&
               slots_[handle.index()].generation == handle.generation();
    }

    [[nodiscard]] T* get(HandleType handle) noexcept {
        return contains(handle) ? &slots_[handle.index()].value : nullptr;
    }
    [[nodiscard]] const T* get(HandleType handle) const noexcept {
        return contains(handle) ? &slots_[handle.index()].value : nullptr;
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

    // Visits every live slot in index order. The callback receives the handle and the value.
    template <typename Fn>
    void for_each(Fn&& fn) {
        for (std::size_t index = 0; index < slots_.size(); ++index) {
            Slot& slot = slots_[index];
            if (slot.occupied) {
                fn(HandleType{static_cast<std::uint32_t>(index), slot.generation}, slot.value);
            }
        }
    }

    void clear() noexcept {
        slots_.clear();
        free_.clear();
        size_ = 0;
        generation_counter_ = 0;
    }

private:
    struct Slot {
        T value{};
        std::uint32_t generation = 0;
        bool occupied = false;
    };

    static std::uint32_t next_generation(std::uint32_t counter) noexcept {
        // Generation 0 is reserved so a value-initialised handle never matches a live slot.
        return counter + 1u;
    }

    std::uint32_t next_generation() noexcept {
        ++generation_counter_;
        if (generation_counter_ == 0) {
            generation_counter_ = 1;
        }
        return generation_counter_;
    }

    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::uint32_t generation_counter_ = 0;
    std::size_t size_ = 0;
};

// Tag types keep unrelated handle spaces from mixing at compile time.
struct BufferTag {};
struct TextureTag {};
struct PipelineTag {};
struct SamplerTag {};
struct DescriptorSetTag {};
struct CommandBufferTag {};
struct ChunkTag {};
struct MeshTag {};
struct UiNodeTag {};
struct ActorTag {};

using BufferHandle = Handle<BufferTag>;
using TextureHandle = Handle<TextureTag>;
using PipelineHandle = Handle<PipelineTag>;
using SamplerHandle = Handle<SamplerTag>;
using ChunkHandle = Handle<ChunkTag>;
using MeshHandle = Handle<MeshTag>;
using ActorHandle = Handle<ActorTag>;

}  // namespace obsidian::base
