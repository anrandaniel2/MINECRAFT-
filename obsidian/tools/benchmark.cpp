#include <chrono>
#include <cstdint>
#include <iostream>

#include "obsidian/core/math.hpp"
#include "obsidian/core/mesh.hpp"

int main() {
  using namespace obsidian::core;
  Chunk chunk;
  for (int y = 0; y < 4; ++y)
    for (int z = 0; z < 16; ++z)
      for (int x = 0; x < 16; ++x) chunk.at(x, y, z) = make_block(Block::stone);
  NeighbourChunks neighbours{};
  std::uint64_t checksum = 0;
  const auto start = std::chrono::steady_clock::now();
  constexpr int iterations = 20;
  for (int i = 0; i < iterations; ++i) {
    const auto mesh = mesh_chunk(chunk, neighbours, {0, 0, 0}, static_cast<std::uint64_t>(i));
    checksum += mesh.layers[0].indices.size() + mesh.layers[1].indices.size() + mesh.layers[2].indices.size();
  }
  const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::cout << "mesh_iterations=" << iterations << " elapsed_seconds=" << elapsed
            << " checksum=" << checksum << '\n';
  return checksum == 0 ? 1 : 0;
}
