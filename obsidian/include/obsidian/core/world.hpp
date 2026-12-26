#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "obsidian/core/handles.hpp"
#include "obsidian/core/math.hpp"

namespace obsidian::core {

enum class Block : std::uint16_t {
  air = 0,
  stone,
  dirt,
  grass,
  sand,
  gravel,
  oak_log,
  oak_leaves,
  glass,
  water,
  lava,
  bedrock,
  planks,
  cobblestone,
  sandstone,
  brick,
  wool_white,
  glowstone,
  count
};

struct BlockState {
  Block id = Block::air;
  std::uint8_t metadata = 0;
  constexpr bool operator==(const BlockState&) const = default;
};
constexpr BlockState make_block(Block id, std::uint8_t metadata = 0) { return {id, metadata}; }
constexpr Block block_id(BlockState state) { return state.id; }

struct BlockProperties {
  bool solid = false;
  bool opaque = false;
  bool liquid = false;
  bool emissive = false;
  float hardness = 0.0f;
};
const BlockProperties& block_properties(Block id);
bool block_is_solid(Block id);
bool block_is_opaque(Block id);
bool block_is_liquid(Block id);

struct SectionCoord {
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::int32_t z = 0;
  constexpr SectionCoord() = default;
  constexpr SectionCoord(std::int32_t x_value, std::int32_t y_value, std::int32_t z_value)
      : x(x_value), y(y_value), z(z_value) {}
  constexpr bool operator==(const SectionCoord&) const = default;
};
struct SectionCoordHash {
  std::size_t operator()(SectionCoord coordinate) const noexcept;
};

// A 16^3 sub-chunk. The layout is x + 16*z + 256*y, matching the reference's
// compact voxel storage and making neighbour access cache-friendly.
struct Chunk {
  static constexpr std::size_t side = 16;
  static constexpr std::size_t volume = side * side * side;
  std::array<BlockState, volume> blocks{};
  std::array<std::uint8_t, volume> block_light{};
  std::array<std::uint8_t, volume> sky_light{};
  std::uint64_t revision = 0;

  static constexpr std::size_t index(std::size_t x, std::size_t y, std::size_t z) {
    return x + side * z + side * side * y;
  }
  BlockState& at(std::size_t x, std::size_t y, std::size_t z) { return blocks[index(x, y, z)]; }
  const BlockState& at(std::size_t x, std::size_t y, std::size_t z) const { return blocks[index(x, y, z)]; }
};

struct BlockLookup {
  BlockState state{};
  bool loaded = false;
};

class World {
 public:
  World() = default;
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  BlockLookup get_block(int x, int y, int z) const;
  BlockLookup get_block(Vec3 position) const;
  bool is_loaded(int x, int y, int z) const;
  bool is_solid(int x, int y, int z) const;
  bool set_block(int x, int y, int z, BlockState state);
  bool set_block(Vec3 position, BlockState state);
  bool ensure_section(SectionCoord coordinate);
  bool remove_section(SectionCoord coordinate);
  bool get_section(SectionCoord coordinate, Chunk& output) const;
  std::vector<SectionCoord> sections() const;
  std::uint64_t revision() const;
  void clear();

  // Returns a consistent immutable snapshot for worker meshing jobs. The snapshot owns
  // its chunks; workers never access the mutable world or its locks.
  std::unordered_map<SectionCoord, Chunk, SectionCoordHash> snapshot() const;

 private:
  static SectionCoord section_for(int x, int y, int z);
  mutable std::shared_mutex mutex_;
  std::unordered_map<SectionCoord, Chunk, SectionCoordHash> sections_;
  std::uint64_t revision_ = 0;
};

}  // namespace obsidian::core
