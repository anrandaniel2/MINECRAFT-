#include "obsidian/core/world.hpp"

#include <cmath>
#include <limits>
#include <mutex>

namespace obsidian::core {

namespace {

bool block_coordinate(float value, int& output) {
  if (!std::isfinite(value)) return false;
  const double floored = std::floor(static_cast<double>(value));
  if (floored < static_cast<double>(std::numeric_limits<int>::min()) ||
      floored > static_cast<double>(std::numeric_limits<int>::max())) return false;
  output = static_cast<int>(floored);
  return true;
}

constexpr BlockProperties kAir{};
constexpr BlockProperties kStone{true, true, false, false, 1.5f};
constexpr BlockProperties kDirt{true, true, false, false, 0.5f};
constexpr BlockProperties kGrass{true, true, false, false, 0.6f};
constexpr BlockProperties kSand{true, true, false, false, 0.5f};
constexpr BlockProperties kGravel{true, true, false, false, 0.6f};
constexpr BlockProperties kLog{true, true, false, false, 2.0f};
constexpr BlockProperties kLeaves{true, false, false, false, 0.2f};
constexpr BlockProperties kGlass{true, false, false, false, 0.3f};
constexpr BlockProperties kWater{false, false, true, false, 100.0f};
constexpr BlockProperties kLava{false, false, true, true, 100.0f};
constexpr BlockProperties kBedrock{true, true, false, false, -1.0f};
constexpr BlockProperties kPlanks{true, true, false, false, 2.0f};
constexpr BlockProperties kCobblestone{true, true, false, false, 2.0f};
constexpr BlockProperties kSandstone{true, true, false, false, 0.8f};
constexpr BlockProperties kBrick{true, true, false, false, 2.0f};
constexpr BlockProperties kWool{true, true, false, false, 0.8f};
constexpr BlockProperties kGlowstone{true, false, false, true, 0.3f};
}  // namespace

const BlockProperties& block_properties(Block id) {
  switch (id) {
    case Block::air: return kAir;
    case Block::stone: return kStone;
    case Block::dirt: return kDirt;
    case Block::grass: return kGrass;
    case Block::sand: return kSand;
    case Block::gravel: return kGravel;
    case Block::oak_log: return kLog;
    case Block::oak_leaves: return kLeaves;
    case Block::glass: return kGlass;
    case Block::water: return kWater;
    case Block::lava: return kLava;
    case Block::bedrock: return kBedrock;
    case Block::planks: return kPlanks;
    case Block::cobblestone: return kCobblestone;
    case Block::sandstone: return kSandstone;
    case Block::brick: return kBrick;
    case Block::wool_white: return kWool;
    case Block::glowstone: return kGlowstone;
    default: return kAir;
  }
}

bool block_is_solid(Block id) { return block_properties(id).solid; }
bool block_is_opaque(Block id) { return block_properties(id).opaque; }
bool block_is_liquid(Block id) { return block_properties(id).liquid; }

std::size_t SectionCoordHash::operator()(SectionCoord coordinate) const noexcept {
  std::size_t hash = static_cast<std::uint32_t>(coordinate.x);
  hash ^= static_cast<std::size_t>(static_cast<std::uint32_t>(coordinate.y)) + 0x9e3779b9U + (hash << 6) + (hash >> 2);
  hash ^= static_cast<std::size_t>(static_cast<std::uint32_t>(coordinate.z)) + 0x9e3779b9U + (hash << 6) + (hash >> 2);
  return hash;
}

SectionCoord World::section_for(int x, int y, int z) {
  const auto floor_divide = [](int value) {
    int quotient = value / 16;
    if (value % 16 < 0) --quotient;
    return quotient;
  };
  return {floor_divide(x), floor_divide(y), floor_divide(z)};
}

BlockLookup World::get_block(int x, int y, int z) const {
  const auto coordinate = section_for(x, y, z);
  std::shared_lock lock(mutex_);
  const auto found = sections_.find(coordinate);
  if (found == sections_.end()) return {};
  const auto local_x = x - coordinate.x * 16;
  const auto local_y = y - coordinate.y * 16;
  const auto local_z = z - coordinate.z * 16;
  return {found->second.at(static_cast<std::size_t>(local_x), static_cast<std::size_t>(local_y), static_cast<std::size_t>(local_z)), true};
}

BlockLookup World::get_block(Vec3 position) const {
  int x = 0, y = 0, z = 0;
  if (!block_coordinate(position.x, x) || !block_coordinate(position.y, y) ||
      !block_coordinate(position.z, z)) return {};
  return get_block(x, y, z);
}

bool World::is_loaded(int x, int y, int z) const {
  const auto coordinate = section_for(x, y, z);
  std::shared_lock lock(mutex_);
  return sections_.contains(coordinate);
}

bool World::is_solid(int x, int y, int z) const {
  const auto lookup = get_block(x, y, z);
  // Unknown terrain is conservatively solid for physics. This prevents a player from
  // falling through an unstreamed section while a chunk request is in flight.
  return !lookup.loaded || block_is_solid(lookup.state.id);
}

bool World::ensure_section(SectionCoord coordinate) {
  std::unique_lock lock(mutex_);
  const auto [iterator, inserted] = sections_.try_emplace(coordinate);
  if (inserted) {
    iterator->second.revision = revision_ + 1;
    ++revision_;
  }
  return inserted;
}

bool World::set_block(int x, int y, int z, BlockState state) {
  const auto coordinate = section_for(x, y, z);
  std::unique_lock lock(mutex_);
  auto [iterator, inserted] = sections_.try_emplace(coordinate);
  auto& chunk = iterator->second;
  const auto local_x = static_cast<std::size_t>(x - coordinate.x * 16);
  const auto local_y = static_cast<std::size_t>(y - coordinate.y * 16);
  const auto local_z = static_cast<std::size_t>(z - coordinate.z * 16);
  auto& current = chunk.at(local_x, local_y, local_z);
  if (!inserted && current == state) return false;
  current = state;
  chunk.revision = ++revision_;
  return true;
}

bool World::set_block(Vec3 position, BlockState state) {
  int x = 0, y = 0, z = 0;
  if (!block_coordinate(position.x, x) || !block_coordinate(position.y, y) ||
      !block_coordinate(position.z, z)) return false;
  return set_block(x, y, z, state);
}

bool World::remove_section(SectionCoord coordinate) {
  std::unique_lock lock(mutex_);
  const auto removed = sections_.erase(coordinate) != 0;
  if (removed) ++revision_;
  return removed;
}

bool World::get_section(SectionCoord coordinate, Chunk& output) const {
  std::shared_lock lock(mutex_);
  const auto found = sections_.find(coordinate);
  if (found == sections_.end()) return false;
  output = found->second;
  return true;
}

std::vector<SectionCoord> World::sections() const {
  std::shared_lock lock(mutex_);
  std::vector<SectionCoord> result;
  result.reserve(sections_.size());
  for (const auto& [coordinate, chunk] : sections_) {
    (void)chunk;
    result.push_back(coordinate);
  }
  return result;
}

std::uint64_t World::revision() const {
  std::shared_lock lock(mutex_);
  return revision_;
}

void World::clear() {
  std::unique_lock lock(mutex_);
  sections_.clear();
  ++revision_;
}

std::unordered_map<SectionCoord, Chunk, SectionCoordHash> World::snapshot() const {
  std::shared_lock lock(mutex_);
  return sections_;
}

}  // namespace obsidian::core
