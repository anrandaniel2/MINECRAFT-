#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace obsidian::world {

inline constexpr int kSectionSize = 16;
inline constexpr int kSectionVolume = 4096;
inline constexpr int kMinY = -64;
inline constexpr int kMaxY = 320;
using Block = std::uint32_t;
inline constexpr Block kAir = 0;

struct Position {
    int x{}, y{}, z{};
    auto operator<=>(const Position&) const = default;
};
struct ChunkPosition {
    int x{}, z{};
    auto operator<=>(const ChunkPosition&) const = default;
};
struct SectionKey {
    int x{}, y{}, z{};
    auto operator<=>(const SectionKey&) const = default;
};

[[nodiscard]] std::uint64_t packed_position(int x, int z);
[[nodiscard]] int packed_index(int x, int y, int z);
[[nodiscard]] SectionKey section_of(Position position);
[[nodiscard]] ChunkPosition chunk_of(Position position);
[[nodiscard]] int section_y(int y);
[[nodiscard]] int palette_bits(std::size_t length);
[[nodiscard]] int palette_words(int bits);

struct Palette {
    std::vector<Block> values{kAir};
    std::vector<std::uint32_t> data;
    int bits{};
    std::vector<std::uint16_t> counts;
    [[nodiscard]] Block at(int index) const;
    void set(int index, Block block);
    static Palette decode(int bits, std::span<const std::uint32_t> words,
                          std::vector<Block> palette);
    [[nodiscard]] std::size_t retained_bytes() const {
        return values.capacity() * sizeof(Block) + data.capacity() * sizeof(std::uint32_t) +
               counts.capacity() * sizeof(std::uint16_t);
    }
};

struct Section {
    Palette palette;
    std::array<std::uint8_t, 4096> sky{}, block_light{};
};
struct Chunk {
    ChunkPosition position;
    std::map<int, Section> sections;
};
class World {
  public:
    [[nodiscard]] std::optional<Block> at(Position position) const;
    [[nodiscard]] Section* section(SectionKey key);
    [[nodiscard]] const Section* section(SectionKey key) const;
    Section& ensure_section(SectionKey key);
    void put(Position position, Block block);
    void insert(SectionKey key, Section section);
    [[nodiscard]] std::vector<ChunkPosition> chunks() const;
    [[nodiscard]] std::size_t section_count() const {
        return sections_.size();
    }
    [[nodiscard]] std::size_t retained_bytes() const;

  private:
    std::map<SectionKey, Section> sections_;
};

} // namespace obsidian::world
