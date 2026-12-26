#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace obsidian::core {

template <typename Tag>
struct ResourceHandle {
  using tag = Tag;
  std::uint64_t value = 0;
  constexpr ResourceHandle() = default;
  explicit constexpr ResourceHandle(std::uint64_t raw) : value(raw) {}
  constexpr explicit operator bool() const { return value != 0; }
  constexpr bool operator==(const ResourceHandle&) const = default;
};

template <typename Tag>
struct HandleGenerator {
  std::uint64_t next = 1;
  ResourceHandle<Tag> make() {
    const auto result = ResourceHandle<Tag>(next);
    if (next == std::numeric_limits<std::uint64_t>::max()) next = 1;
    else ++next;
    return result;
  }
};

struct ChunkCoord {
  std::int32_t x = 0;
  std::int32_t z = 0;
  constexpr ChunkCoord() = default;
  constexpr ChunkCoord(std::int32_t x_value, std::int32_t z_value) : x(x_value), z(z_value) {}
  constexpr bool operator==(const ChunkCoord&) const = default;
};

struct ChunkCoordHash {
  std::size_t operator()(ChunkCoord coordinate) const noexcept {
    const auto x = static_cast<std::uint32_t>(coordinate.x);
    const auto z = static_cast<std::uint32_t>(coordinate.z);
    return (static_cast<std::size_t>(x) << 32) ^ static_cast<std::size_t>(z) ^
           (static_cast<std::size_t>(x) * 0x9e3779b97f4a7c15ULL);
  }
};

inline ChunkCoord chunk_for_block(float x, float z) {
  return {static_cast<std::int32_t>(std::floor(x / 16.0f)),
          static_cast<std::int32_t>(std::floor(z / 16.0f))};
}

}  // namespace obsidian::core
