// Palette-native world storage.
//
// Faithful to the reference client (crates/world):
//   * a sub-chunk is 16x16x16 with storage index (x << 8) | (z << 4) | y
//   * packed widths are 0,1,2,3,4,5,6,8,16 bits, indices packed per-word
//     (32/bits values per word, no cross-word splits)
//   * wire sub-chunks: version byte; legacy 0/2..7 skipped; v8+ carries a
//     storage-count byte (max 2 on the wire), v9+ an i8 Y index, v10+
//     uniform-air placeholders; each storage is a header byte + either a
//     uniform entry (signed varint) or packed words + clamped palette.
//   * palette indices at/above the palette length rewrite to entry zero.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace obsidian::world {

inline constexpr int kSubChunkSide = 16;
inline constexpr size_t kBlocksPerSubChunk = 4096;
inline constexpr size_t kMaxStorageCount = 16; // client update layers
inline constexpr size_t kMaxWireStorages = 2;
inline constexpr int kMinChunkY = -64;
inline constexpr int kChunkHeight = 384;
inline constexpr int kSubChunksPerColumn = kChunkHeight / 16; // 24

[[nodiscard]] constexpr size_t storageIndex(int x, int y, int z) {
    return (size_t(x) << 8) | (size_t(z) << 4) | size_t(y);
}
[[nodiscard]] constexpr size_t wordCount(uint8_t bitsPerIndex) {
    if (bitsPerIndex == 0) return 0;
    size_t perWord = 32 / bitsPerIndex;
    return (kBlocksPerSubChunk + perWord - 1) / perWord;
}
[[nodiscard]] constexpr bool isSupportedBits(uint8_t bits) {
    return bits == 0 || bits == 1 || bits == 2 || bits == 3 || bits == 4 ||
           bits == 5 || bits == 6 || bits == 8 || bits == 16;
}
[[nodiscard]] constexpr uint8_t minimalBits(size_t paletteLen) {
    for (uint8_t bits : {0, 1, 2, 3, 4, 5, 6, 8, 16}) {
        if (bits == 16) return 16;
        if (paletteLen <= (size_t(1) << bits)) return bits;
    }
    return 16;
}

// One paletted block layer. Never expands to a per-block array.
class PalettedStorage {
public:
    PalettedStorage() = default;
    static PalettedStorage uniform(uint32_t value);
    static PalettedStorage fromWords(uint8_t bits, std::vector<uint32_t> words, std::vector<uint32_t> palette);
    // Builds minimal-width storage from runtime ids in storage order.
    static PalettedStorage fromRuntimeIds(std::span<const uint32_t> values);

    [[nodiscard]] uint8_t bits() const { return bits_; }
    [[nodiscard]] const std::vector<uint32_t>& words() const { return words_; }
    [[nodiscard]] const std::vector<uint32_t>& palette() const { return palette_; }
    [[nodiscard]] bool empty() const { return palette_.empty(); }
    [[nodiscard]] bool isUniform() const { return bits_ == 0; }
    [[nodiscard]] std::optional<uint32_t> uniformValue() const {
        return bits_ == 0 && !palette_.empty() ? std::optional<uint32_t>(palette_[0]) : std::nullopt;
    }
    [[nodiscard]] bool containsOnly(uint32_t value) const;

    [[nodiscard]] uint32_t paletteIndexAt(size_t linear) const;
    [[nodiscard]] uint32_t runtimeId(int x, int y, int z) const;
    [[nodiscard]] uint32_t runtimeIdAt(size_t linear) const;
    // Returns true when the stored value changed.
    bool setRuntimeId(int x, int y, int z, uint32_t value);
    [[nodiscard]] size_t retainedBytes() const { return words_.size() * 4 + palette_.size() * 4; }

private:
    uint8_t bits_ = 0;
    std::vector<uint32_t> words_;
    std::vector<uint32_t> palette_;
};

// Resolves raw network ids to registry runtime ids. The default keeps ids
// verbatim (servers using sequential runtime ids); persistent (NBT) palette
// entries resolve through resolvePersistent when supplied.
struct BlockIdResolver {
    uint32_t air = 0;
    std::function<uint32_t(uint32_t)> resolve;                    // empty = identity
    std::function<uint32_t(std::span<const uint8_t>)> resolvePersistent; // empty = air
    [[nodiscard]] uint32_t resolveId(uint32_t id) const { return resolve ? resolve(id) : id; }
};

class SubChunk {
public:
    SubChunk() = default;
    static SubChunk fromRuntimeLayers(std::span<const std::array<uint32_t, kBlocksPerSubChunk>> layers);
    // Decodes one wire sub-chunk; malformed input zero-fills like vanilla.
    // Returns the sub-chunk and bytes consumed.
    static std::pair<SubChunk, size_t> decodePrefix(std::span<const uint8_t> bytes, const BlockIdResolver& ids);

    [[nodiscard]] uint8_t version() const { return version_; }
    void setVersion(uint8_t v) { version_ = v; }
    [[nodiscard]] std::optional<int8_t> yIndex() const { return yIndex_; }
    void setYIndex(std::optional<int8_t> y) { yIndex_ = y; }
    [[nodiscard]] const std::vector<PalettedStorage>& storages() const { return storages_; }
    [[nodiscard]] size_t storageCount() const { return storages_.size(); }
    [[nodiscard]] uint32_t runtimeId(size_t layer, int x, int y, int z) const;
    // Applies block updates; grows layers up to kMaxStorageCount and trims
    // trailing uniform-air layers. Returns true when anything changed.
    struct BlockUpdate { int x = 0, y = 0, z = 0; uint8_t layer = 0; uint32_t runtimeId = 0; };
    bool applyUpdates(std::span<const BlockUpdate> updates, uint32_t airRuntimeId);

private:
    uint8_t version_ = 8;
    std::optional<int8_t> yIndex_;
    std::vector<PalettedStorage> storages_;
};

// Block registry entry (resolved runtime id space).
struct BlockDef {
    uint32_t id = 0;
    std::string name = "minecraft:air";
    bool opaque = false;
    bool solid = false;
    bool liquid = false;
    bool cutout = false;
    uint8_t lightEmission = 0;
    uint8_t lightOpacity = 15;
    uint16_t textureIndex = 0;
};

class BlockRegistry {
public:
    BlockRegistry();
    void add(BlockDef def);
    [[nodiscard]] const BlockDef* find(uint32_t id) const;
    [[nodiscard]] const BlockDef& at(uint32_t id) const; // air when unknown
    [[nodiscard]] size_t size() const { return defs_.size(); }
    void ensureDefaults(); // air/stone/dirt/grass/planks/glass/leaves/water/lava ids 0..n
    // Loads "id name opaque solid liquid cutout emission opacity texture" TSV.
    size_t loadTsv(std::string_view text);

private:
    std::vector<BlockDef> defs_;
    mutable BlockDef airFallback_;
};

// One chunk column (24 sub-chunks). Missing sub-chunks read as air.
class ChunkColumn {
public:
    [[nodiscard]] const SubChunk* subChunk(int subY) const;
    [[nodiscard]] uint32_t block(int x, int y, int z, size_t layer = 0) const;
    void setSubChunk(int subY, SubChunk subChunk);
    bool setBlock(int x, int y, int z, uint32_t runtimeId, uint32_t airRuntimeId, size_t layer = 0);
    [[nodiscard]] size_t nonAirCount(uint32_t air) const;

private:
    std::array<std::optional<SubChunk>, kSubChunksPerColumn> subs_;
};

// Committed world keyed by chunk column. Thread-safe; the session pump is
// the only writer, meshing/rendering read snapshots through block().
class World {
public:
    [[nodiscard]] uint32_t block(int wx, int wy, int wz, size_t layer = 0) const;
    bool setBlock(int wx, int wy, int wz, uint32_t runtimeId, uint32_t airRuntimeId, size_t layer = 0);
    void applySubChunk(int chunkX, int chunkZ, int subY, SubChunk subChunk);
    [[nodiscard]] size_t columnCount() const;
    [[nodiscard]] size_t totalNonAir(uint32_t air) const;
    void clear();

    // Coordinate helpers.
    static int chunkOf(int blockCoord) { return blockCoord >= 0 ? blockCoord / 16 : -((-blockCoord + 15) / 16); }
    static int localOf(int blockCoord) { int c = chunkOf(blockCoord); return blockCoord - c * 16; }

private:
    [[nodiscard]] static uint64_t key(int cx, int cz) {
        return (uint64_t(uint32_t(cx)) << 32) | uint32_t(cz);
    }
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, ChunkColumn> columns_;
};

} // namespace obsidian::world
