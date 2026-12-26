// Palette chunk storage: 16x16x16 sections inside 16-wide columns.
//
// Layout decisions that matter on a phone:
//   * Sections are heap-allocated only when they contain a block, so an empty sky column costs one
//     pointer per section (192 bytes) instead of 1.5 MB.
//   * Light is stored separately from blocks, as Bedrock does, so a light update never rewrites
//     block data and a block update only dirties the light arrays it must.
//   * The section keeps a count of non-air blocks: the mesher skips empty sections in O(1), which
//     is most of the grid at any real render distance.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "obsidian/base/result.hpp"
#include "obsidian/math/vec.hpp"
#include "obsidian/world/block.hpp"

namespace obsidian::world {

inline constexpr std::int32_t kSectionSize = 16;
inline constexpr std::int32_t kSectionVolume = kSectionSize * kSectionSize * kSectionSize;
inline constexpr std::int32_t kMinSectionY = -4;   // world y = -64
inline constexpr std::int32_t kMaxSectionY = 20;   // world y = 320 (exclusive)
inline constexpr std::int32_t kSectionCount = kMaxSectionY - kMinSectionY;
inline constexpr std::int32_t kMinWorldY = kMinSectionY * kSectionSize;
inline constexpr std::int32_t kMaxWorldY = kMaxSectionY * kSectionSize - 1;

[[nodiscard]] constexpr std::int32_t section_index_of_y(std::int32_t world_y) noexcept {
    return math::floor_div(world_y, kSectionSize) - kMinSectionY;
}

[[nodiscard]] constexpr std::size_t block_index(std::int32_t x, std::int32_t y,
                                                std::int32_t z) noexcept {
    return static_cast<std::size_t>((y * kSectionSize + z) * kSectionSize + x);
}

class ChunkSection {
public:
    ChunkSection() { sky_light_.fill(0); }

    [[nodiscard]] BlockState get(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept {
        return blocks_[block_index(x, y, z)];
    }
    void set(std::int32_t x, std::int32_t y, std::int32_t z, BlockState state) noexcept {
        const std::size_t index = block_index(x, y, z);
        if (blocks_[index].id == kAirBlock && state.id != kAirBlock) {
            ++solid_count_;
        } else if (blocks_[index].id != kAirBlock && state.id == kAirBlock) {
            --solid_count_;
        }
        blocks_[index] = state;
    }

    [[nodiscard]] std::uint8_t sky_light(std::int32_t x, std::int32_t y, std::int32_t z) const {
        return sky_light_[block_index(x, y, z)];
    }
    void set_sky_light(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t value) {
        sky_light_[block_index(x, y, z)] = value;
    }
    [[nodiscard]] std::uint8_t block_light(std::int32_t x, std::int32_t y, std::int32_t z) const {
        return block_light_[block_index(x, y, z)];
    }
    void set_block_light(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t value) {
        block_light_[block_index(x, y, z)] = value;
    }

    [[nodiscard]] std::uint32_t non_air_count() const noexcept { return solid_count_; }
    [[nodiscard]] bool empty() const noexcept { return solid_count_ == 0; }
    [[nodiscard]] bool light_initialized() const noexcept { return light_initialized_; }
    void mark_light_initialized() noexcept { light_initialized_ = true; }

private:
    std::array<BlockState, kSectionVolume> blocks_{};
    std::array<std::uint8_t, kSectionVolume> sky_light_{};
    std::array<std::uint8_t, kSectionVolume> block_light_{};
    std::uint32_t solid_count_ = 0;
    bool light_initialized_ = false;
};

using SectionPtr = std::unique_ptr<ChunkSection>;

// One 16x384x16 column. Coordinates passed to its accessors are column-local (0..15 horizontally,
// world Y vertically), matching Bedrock's sub-chunk addressing.
class ChunkColumn {
public:
    explicit ChunkColumn(math::Vec3i position = {}) : position_(position) {}

    [[nodiscard]] math::Vec3i position() const noexcept { return position_; }
    void set_position(math::Vec3i position) noexcept { position_ = position; }

    [[nodiscard]] BlockState get(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept;
    // Returns true when the write changed the stored state.
    bool set(std::int32_t x, std::int32_t y, std::int32_t z, BlockState state) noexcept;

    [[nodiscard]] std::uint8_t sky_light(std::int32_t x, std::int32_t y, std::int32_t z) const;
    void set_sky_light(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t value);
    [[nodiscard]] std::uint8_t block_light(std::int32_t x, std::int32_t y, std::int32_t z) const;
    void set_block_light(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t value);

    [[nodiscard]] ChunkSection* section(std::int32_t index) noexcept;
    [[nodiscard]] const ChunkSection* section(std::int32_t index) const noexcept;
    ChunkSection& ensure_section(std::int32_t index);

    [[nodiscard]] std::uint32_t section_mask() const noexcept { return section_mask_; }
    [[nodiscard]] bool empty() const noexcept { return section_mask_ == 0; }
    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }
    void bump_version() noexcept { ++version_; }

private:
    math::Vec3i position_{};
    std::array<SectionPtr, kSectionCount> sections_{};
    std::uint32_t section_mask_ = 0;
    std::uint64_t version_ = 1;
};

}  // namespace obsidian::world
