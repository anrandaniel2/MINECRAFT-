#include "obsidian/world/chunk.hpp"

namespace obsidian::world {

BlockState ChunkColumn::get(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept {
    const std::int32_t index = section_index_of_y(y);
    if (index < 0 || index >= kSectionCount) {
        return BlockState{};
    }
    const ChunkSection* target = sections_[static_cast<std::size_t>(index)].get();
    if (target == nullptr) {
        return BlockState{};
    }
    return target->get(x, math::floor_mod(y, kSectionSize), z);
}

bool ChunkColumn::set(std::int32_t x, std::int32_t y, std::int32_t z, BlockState state) noexcept {
    const std::int32_t index = section_index_of_y(y);
    if (index < 0 || index >= kSectionCount) {
        return false;
    }
    ChunkSection* target = sections_[static_cast<std::size_t>(index)].get();
    if (target == nullptr) {
        if (state.id == kAirBlock) {
            return false;
        }
        target = &ensure_section(index);
    }
    const std::int32_t local_y = math::floor_mod(y, kSectionSize);
    const BlockState previous = target->get(x, local_y, z);
    if (previous == state) {
        return false;
    }
    target->set(x, local_y, z, state);
    bump_version();
    return true;
}

std::uint8_t ChunkColumn::sky_light(std::int32_t x, std::int32_t y, std::int32_t z) const {
    const std::int32_t index = section_index_of_y(y);
    if (index < 0 || index >= kSectionCount) {
        return y < kMinWorldY ? 0 : 15;
    }
    const ChunkSection* target = sections_[static_cast<std::size_t>(index)].get();
    if (target == nullptr) {
        return 15;
    }
    return target->sky_light(x, math::floor_mod(y, kSectionSize), z);
}

void ChunkColumn::set_sky_light(std::int32_t x, std::int32_t y, std::int32_t z,
                               std::uint8_t value) {
    const std::int32_t index = section_index_of_y(y);
    if (index < 0 || index >= kSectionCount) {
        return;
    }
    ensure_section(index).set_sky_light(x, math::floor_mod(y, kSectionSize), z, value);
}

std::uint8_t ChunkColumn::block_light(std::int32_t x, std::int32_t y, std::int32_t z) const {
    const std::int32_t index = section_index_of_y(y);
    if (index < 0 || index >= kSectionCount) {
        return 0;
    }
    const ChunkSection* target = sections_[static_cast<std::size_t>(index)].get();
    if (target == nullptr) {
        return 0;
    }
    return target->block_light(x, math::floor_mod(y, kSectionSize), z);
}

void ChunkColumn::set_block_light(std::int32_t x, std::int32_t y, std::int32_t z,
                                  std::uint8_t value) {
    const std::int32_t index = section_index_of_y(y);
    if (index < 0 || index >= kSectionCount) {
        return;
    }
    ensure_section(index).set_block_light(x, math::floor_mod(y, kSectionSize), z, value);
}

ChunkSection* ChunkColumn::section(std::int32_t index) noexcept {
    if (index < 0 || index >= kSectionCount) {
        return nullptr;
    }
    return sections_[static_cast<std::size_t>(index)].get();
}

const ChunkSection* ChunkColumn::section(std::int32_t index) const noexcept {
    if (index < 0 || index >= kSectionCount) {
        return nullptr;
    }
    return sections_[static_cast<std::size_t>(index)].get();
}

ChunkSection& ChunkColumn::ensure_section(std::int32_t index) {
    SectionPtr& slot = sections_[static_cast<std::size_t>(index)];
    if (!slot) {
        slot = std::make_unique<ChunkSection>();
    }
    section_mask_ |= (1u << static_cast<unsigned>(index));
    return *slot;
}

}  // namespace obsidian::world
