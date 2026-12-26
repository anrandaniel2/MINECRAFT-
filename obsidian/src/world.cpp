#include "obsidian/world.hpp"

#include "obsidian/wire.hpp"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace obsidian::world {
namespace {

// Vanilla-tolerant byte reader: reads past the end yield zero and park the
// cursor at the end (matching crates/world/src/sub_chunk.rs Reader).
struct Reader {
    std::span<const uint8_t> bytes;
    size_t pos = 0;
    bool failed = false;

    [[nodiscard]] bool atEnd() const { return pos >= bytes.size(); }
    [[nodiscard]] size_t remaining() const { return atEnd() ? 0 : bytes.size() - pos; }
    [[nodiscard]] std::span<const uint8_t> rest() const {
        return atEnd() ? std::span<const uint8_t>{} : bytes.subspan(pos);
    }
    uint8_t readU8() {
        if (pos >= bytes.size()) { failed = true; return 0; }
        return bytes[pos++];
    }
    std::optional<std::span<const uint8_t>> readExact(size_t n) {
        if (remaining() < n) { failed = true; pos = bytes.size(); return std::nullopt; }
        auto out = bytes.subspan(pos, n);
        pos += n;
        return out;
    }
    int32_t readVarI32() {
        uint32_t encoded = 0;
        for (int i = 0; i < 5; ++i) {
            if (atEnd()) { failed = true; return 0; }
            uint8_t b = readU8();
            encoded |= uint32_t(b & 0x7F) << (i * 7);
            if ((b & 0x80) == 0) return wire::zigzagDecode(encoded);
        }
        return 0;
    }
};

// Minimal NBT bound computation for persistent palette entries. Returns the
// byte length of one named-or-unnamed tag payload starting at the tag type
// byte, or nullopt when the structure is implausible. This exists so the
// decoder can skip persistent entries exactly like the reference client and
// hand the slice to the caller's resolver.
std::optional<size_t> nbtSkip(std::span<const uint8_t> data, int depth);

std::optional<size_t> nbtPayloadSkip(std::span<const uint8_t> data, uint8_t tag, int depth, size_t& pos) {
    auto need = [&](size_t n) { return pos + n <= data.size(); };
    switch (tag) {
        case 1: if (!need(1)) return std::nullopt; pos += 1; break;
        case 2: if (!need(2)) return std::nullopt; pos += 2; break;
        case 3: case 4: if (!need(4)) return std::nullopt; pos += 4; break;
        case 5: case 6: if (!need(8)) return std::nullopt; pos += 8; break;
        case 7: case 8: case 9: {
            uint32_t len = 0;
            if (tag == 9) {
                if (!need(5)) return std::nullopt;
                uint8_t elem = data[pos];
                len = (uint32_t(data[pos + 1]) << 24) | (uint32_t(data[pos + 2]) << 16) |
                      (uint32_t(data[pos + 3]) << 8) | data[pos + 4];
                size_t elemStart = pos + 5;
                if (elem == 0) { pos = elemStart; break; }
                size_t cursor = elemStart;
                for (uint32_t i = 0; i < len; ++i) {
                    if (!nbtPayloadSkip(data, elem, depth + 1, cursor)) return std::nullopt;
                }
                pos = cursor;
                break;
            }
            if (!need(4)) return std::nullopt;
            len = (uint32_t(data[pos]) << 24) | (uint32_t(data[pos + 1]) << 16) |
                  (uint32_t(data[pos + 2]) << 8) | data[pos + 3];
            pos += 4;
            if (tag == 7) {
                if (!need(len)) return std::nullopt;
                pos += len;
            } else {
                if (!need(len)) return std::nullopt;
                pos += len;
            }
            break;
        }
        case 10: {
            for (;;) {
                if (!need(1)) return std::nullopt;
                uint8_t child = data[pos++];
                if (child == 0) break;
                if (!need(2)) return std::nullopt;
                uint32_t nameLen = (uint32_t(data[pos]) << 8) | data[pos + 1];
                pos += 2;
                if (!need(nameLen)) return std::nullopt;
                pos += nameLen;
                if (!nbtPayloadSkip(data, child, depth + 1, pos)) return std::nullopt;
            }
            break;
        }
        case 11: case 12: {
            if (!need(4)) return std::nullopt;
            uint32_t len = (uint32_t(data[pos]) << 24) | (uint32_t(data[pos + 1]) << 16) |
                           (uint32_t(data[pos + 2]) << 8) | data[pos + 3];
            size_t each = tag == 11 ? 4 : 8;
            if (len > (data.size() - pos) / each) return std::nullopt;
            pos += 4 + size_t(len) * each;
            break;
        }
        default: return std::nullopt;
    }
    return pos;
}

std::optional<size_t> nbtSkip(std::span<const uint8_t> data, int depth) {
    if (depth > 32 || data.empty()) return std::nullopt;
    uint8_t tag = data[0];
    if (tag == 0) return size_t(1);
    if (data.size() < 3) return std::nullopt;
    uint32_t nameLen = (uint32_t(data[1]) << 8) | data[2];
    size_t pos = 3 + nameLen;
    if (pos > data.size()) return std::nullopt;
    if (!nbtPayloadSkip(data, tag, depth, pos)) return std::nullopt;
    return pos;
}

PalettedStorage readBlockStorage(Reader& reader, const BlockIdResolver& ids) {
    uint8_t header = reader.readU8();
    bool persistent = (header & 1) == 0;
    auto readEntry = [&]() -> uint32_t {
        if (persistent) {
            auto input = reader.rest();
            auto len = nbtSkip(input, 0);
            if (!len || *len > input.size()) {
                reader.failed = true;
                return ids.air;
            }
            auto slice = input.subspan(0, *len);
            (void)reader.readExact(*len);
            return ids.resolvePersistent ? ids.resolvePersistent(slice) : ids.air;
        }
        return ids.resolveId(uint32_t(reader.readVarI32()));
    };

    uint8_t bitsShifted = uint8_t(header >> 1);
    if (bitsShifted == 0 || bitsShifted == 0x7F) {
        return PalettedStorage::uniform(readEntry());
    }
    if (!isSupportedBits(bitsShifted) || bitsShifted == 0) {
        // Vanilla leaves a null layer, which reads back as air.
        return PalettedStorage::uniform(ids.air);
    }
    size_t words = wordCount(bitsShifted);
    std::vector<uint32_t> packed(words, 0);
    auto raw = reader.readExact(words * 4);
    if (raw) {
        for (size_t i = 0; i < words; ++i) {
            const uint8_t* p = raw->data() + i * 4;
            packed[i] = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
                        (uint32_t(p[3]) << 24);
        }
    }
    size_t maxPalette = std::min<size_t>(size_t(1) << bitsShifted, kBlocksPerSubChunk);
    int32_t requested = reader.readVarI32();
    size_t paletteLen = requested < 1 ? 1 : std::min<size_t>(size_t(requested), maxPalette);
    std::vector<uint32_t> palette;
    palette.reserve(paletteLen);
    for (size_t i = 0; i < paletteLen; ++i) palette.push_back(readEntry());
    auto storage = PalettedStorage::fromWords(bitsShifted, std::move(packed), std::move(palette));
    return storage;
}

} // namespace

// ---- PalettedStorage --------------------------------------------------------

PalettedStorage PalettedStorage::uniform(uint32_t value) {
    PalettedStorage s;
    s.bits_ = 0;
    s.palette_ = {value};
    return s;
}

PalettedStorage PalettedStorage::fromWords(uint8_t bits, std::vector<uint32_t> words,
                                           std::vector<uint32_t> palette) {
    PalettedStorage s;
    s.bits_ = bits;
    s.words_ = std::move(words);
    s.palette_ = std::move(palette);
    if (s.palette_.empty()) s.palette_ = {0};
    // Indices past the palette rewrite to entry zero, as vanilla does.
    if (s.bits_ > 0) {
        size_t perWord = 32 / s.bits_;
        uint32_t mask = s.bits_ >= 32 ? 0xFFFF'FFFFu : ((1u << s.bits_) - 1);
        for (size_t i = 0; i < kBlocksPerSubChunk; ++i) {
            size_t wi = i / perWord;
            uint32_t idx = wi < s.words_.size()
                               ? (s.words_[wi] >> ((i % perWord) * s.bits_)) & mask
                               : 0;
            if (idx >= s.palette_.size()) {
                if (wi < s.words_.size()) {
                    uint32_t shift = uint32_t(i % perWord) * s.bits_;
                    s.words_[wi] &= ~(mask << shift);
                }
            }
        }
    }
    return s;
}

PalettedStorage PalettedStorage::fromRuntimeIds(std::span<const uint32_t> values) {
    std::vector<uint32_t> palette;
    palette.push_back(values.empty() ? 0 : values[0]);
    std::vector<uint32_t> indices(values.size(), 0);
    for (size_t i = 0; i < values.size(); ++i) {
        uint32_t v = values[i];
        auto it = std::find(palette.begin(), palette.end(), v);
        if (it == palette.end()) {
            indices[i] = uint32_t(palette.size());
            palette.push_back(v);
        } else {
            indices[i] = uint32_t(it - palette.begin());
        }
    }
    uint8_t bits = minimalBits(palette.size());
    PalettedStorage s;
    s.bits_ = bits;
    s.palette_ = std::move(palette);
    if (bits > 0) {
        s.words_.assign(wordCount(bits), 0);
        size_t perWord = 32 / bits;
        for (size_t i = 0; i < indices.size(); ++i) {
            s.words_[i / perWord] |= indices[i] << (uint32_t(i % perWord) * bits);
        }
    }
    return s;
}

bool PalettedStorage::containsOnly(uint32_t value) const {
    if (palette_.size() == 1 && palette_[0] == value) return true;
    if (bits_ == 0) return !palette_.empty() && palette_[0] == value;
    return false;
}

uint32_t PalettedStorage::paletteIndexAt(size_t linear) const {
    if (bits_ == 0 || words_.empty()) return 0;
    size_t perWord = 32 / bits_;
    size_t wi = linear / perWord;
    if (wi >= words_.size()) return 0;
    uint32_t mask = (1u << bits_) - 1;
    uint32_t idx = (words_[wi] >> (uint32_t(linear % perWord) * bits_)) & mask;
    return idx < palette_.size() ? idx : 0;
}

uint32_t PalettedStorage::runtimeIdAt(size_t linear) const {
    uint32_t idx = paletteIndexAt(linear);
    return idx < palette_.size() ? palette_[idx] : 0;
}

uint32_t PalettedStorage::runtimeId(int x, int y, int z) const {
    if (x < 0 || x >= 16 || y < 0 || y >= 16 || z < 0 || z >= 16) return 0;
    return runtimeIdAt(storageIndex(x, y, z));
}

bool PalettedStorage::setRuntimeId(int x, int y, int z, uint32_t value) {
    if (runtimeId(x, y, z) == value) return false;
    // Edits are rare relative to reads: expand, repack at minimal width.
    std::array<uint32_t, kBlocksPerSubChunk> values{};
    for (size_t i = 0; i < kBlocksPerSubChunk; ++i) values[i] = runtimeIdAt(i);
    values[storageIndex(x, y, z)] = value;
    *this = fromRuntimeIds(values);
    return true;
}

// ---- SubChunk ---------------------------------------------------------------

SubChunk SubChunk::fromRuntimeLayers(std::span<const std::array<uint32_t, kBlocksPerSubChunk>> layers) {
    SubChunk sc;
    sc.version_ = 8;
    for (const auto& layer : layers) sc.storages_.push_back(PalettedStorage::fromRuntimeIds(layer));
    return sc;
}

std::pair<SubChunk, size_t> SubChunk::decodePrefix(std::span<const uint8_t> bytes, const BlockIdResolver& ids) {
    Reader reader{bytes, 0, false};
    SubChunk sc;
    uint8_t version = reader.readU8();
    sc.version_ = version;
    constexpr size_t kLegacyPayload = kBlocksPerSubChunk + kBlocksPerSubChunk / 2;
    if (version == 0 || (version >= 2 && version <= 7)) {
        (void)reader.readExact(kLegacyPayload);
        return {sc, reader.pos};
    }
    size_t storageCount = 1;
    if (version > 7) storageCount = std::min<size_t>(reader.readU8(), kMaxWireStorages);
    if (version > 8) sc.yIndex_ = int8_t(reader.readU8());
    for (size_t i = 0; i < storageCount; ++i) {
        if (version > 9) {
            sc.storages_.push_back(PalettedStorage::uniform(ids.air));
        } else {
            sc.storages_.push_back(readBlockStorage(reader, ids));
        }
    }
    return {sc, reader.pos};
}

uint32_t SubChunk::runtimeId(size_t layer, int x, int y, int z) const {
    if (layer >= storages_.size()) return 0;
    return storages_[layer].runtimeId(x, y, z);
}

bool SubChunk::applyUpdates(std::span<const BlockUpdate> updates, uint32_t airRuntimeId) {
    bool changed = false;
    for (const auto& u : updates) {
        if (u.layer >= kMaxStorageCount) continue;
        while (storages_.size() <= u.layer) storages_.push_back(PalettedStorage::uniform(airRuntimeId));
        changed = storages_[u.layer].setRuntimeId(u.x, u.y, u.z, u.runtimeId) || changed;
    }
    while (!storages_.empty() && storages_.back().containsOnly(airRuntimeId)) {
        storages_.pop_back();
        changed = true;
    }
    return changed;
}

// ---- BlockRegistry ----------------------------------------------------------

BlockRegistry::BlockRegistry() : airFallback_{} {
    airFallback_.name = "minecraft:air";
}

const BlockDef* BlockRegistry::find(uint32_t id) const {
    return id < defs_.size() ? &defs_[id] : nullptr;
}

const BlockDef& BlockRegistry::at(uint32_t id) const {
    const BlockDef* def = find(id);
    return def != nullptr ? *def : airFallback_;
}

void BlockRegistry::add(BlockDef def) {
    if (def.id >= defs_.size()) defs_.resize(def.id + 1);
    defs_[def.id] = std::move(def);
}

void BlockRegistry::ensureDefaults() {
    auto add = [this](uint32_t id, const char* name, bool opaque, bool solid, bool liquid,
                      bool cutout, uint8_t emission, uint8_t opacity, uint16_t tex) {
        this->add(BlockDef{id, name, opaque, solid, liquid, cutout, emission, opacity, tex});
    };
    add(0, "minecraft:air", false, false, false, false, 0, 0, 0);
    add(1, "minecraft:stone", true, true, false, false, 0, 15, 1);
    add(2, "minecraft:dirt", true, true, false, false, 0, 15, 2);
    add(3, "minecraft:grass_block", true, true, false, false, 0, 15, 3);
    add(4, "minecraft:oak_planks", true, true, false, false, 0, 15, 4);
    add(5, "minecraft:glass", false, true, false, true, 0, 1, 5);
    add(6, "minecraft:oak_leaves", false, true, false, true, 0, 2, 6);
    add(7, "minecraft:water", false, false, true, false, 0, 2, 7);
    add(8, "minecraft:lava", false, false, true, false, 15, 15, 8);
    add(9, "minecraft:sand", true, true, false, false, 0, 15, 9);
    add(10, "minecraft:snow_block", true, true, false, false, 0, 15, 10);
    add(11, "minecraft:bedrock", true, true, false, false, 0, 15, 11);
    add(12, "minecraft:glowstone", true, true, false, false, 15, 15, 12);
    add(13, "minecraft:torch", false, false, false, true, 14, 0, 13);
}

size_t BlockRegistry::loadTsv(std::string_view text) {
    size_t loaded = 0;
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream row(line);
        BlockDef def;
        std::string opaque, solid, liquid, cutout;
        int emission = 0, opacity = 15, tex = 0;
        if (!(row >> def.id >> def.name >> opaque >> solid >> liquid >> cutout >> emission >> opacity >> tex))
            continue;
        def.opaque = opaque == "1";
        def.solid = solid == "1";
        def.liquid = liquid == "1";
        def.cutout = cutout == "1";
        def.lightEmission = uint8_t(emission);
        def.lightOpacity = uint8_t(opacity);
        def.textureIndex = uint16_t(tex);
        add(std::move(def));
        ++loaded;
    }
    return loaded;
}

// ---- ChunkColumn ------------------------------------------------------------

const SubChunk* ChunkColumn::subChunk(int subY) const {
    int idx = subY - (kMinChunkY / 16);
    if (idx < 0 || idx >= kSubChunksPerColumn) return nullptr;
    return subs_[size_t(idx)] ? &*subs_[size_t(idx)] : nullptr;
}

uint32_t ChunkColumn::block(int x, int y, int z, size_t layer) const {
    int subY = (y - kMinChunkY) / 16;
    int localY = y - kMinChunkY - subY * 16;
    const SubChunk* sc = subChunk(subY + (kMinChunkY / 16));
    if (sc == nullptr) return 0;
    return sc->runtimeId(layer, x, localY, z);
}

void ChunkColumn::setSubChunk(int subY, SubChunk subChunk) {
    int idx = subY - (kMinChunkY / 16);
    if (idx < 0 || idx >= kSubChunksPerColumn) return;
    subs_[size_t(idx)] = std::move(subChunk);
}

bool ChunkColumn::setBlock(int x, int y, int z, uint32_t runtimeId, uint32_t airRuntimeId, size_t layer) {
    int subY = (y - kMinChunkY) / 16;
    int localY = y - kMinChunkY - subY * 16;
    int idx = subY;
    if (idx < 0 || idx >= kSubChunksPerColumn) return false;
    if (!subs_[size_t(idx)]) {
        SubChunk sc;
        sc.setVersion(9);
        sc.setYIndex(int8_t(subY + kMinChunkY / 16));
        subs_[size_t(idx)] = std::move(sc);
    }
    const SubChunk::BlockUpdate update{x, localY, z, uint8_t(layer), runtimeId};
    const std::array<SubChunk::BlockUpdate, 1> updates = {update};
    return subs_[size_t(idx)]->applyUpdates(updates, airRuntimeId);
}

size_t ChunkColumn::nonAirCount(uint32_t air) const {
    size_t count = 0;
    for (const auto& sub : subs_) {
        if (!sub || sub->storages().empty()) continue;
        const PalettedStorage& layer0 = sub->storages().front();
        if (auto uniform = layer0.uniformValue(); uniform && *uniform == air) continue;
        for (int x = 0; x < 16; ++x)
            for (int z = 0; z < 16; ++z)
                for (int y = 0; y < 16; ++y)
                    if (layer0.runtimeId(x, y, z) != air) ++count;
    }
    return count;
}

// ---- World ------------------------------------------------------------------

uint32_t World::block(int wx, int wy, int wz, size_t layer) const {
    std::lock_guard lock(mutex_);
    auto it = columns_.find(key(chunkOf(wx), chunkOf(wz)));
    if (it == columns_.end()) return 0;
    return it->second.block(localOf(wx), wy, localOf(wz), layer);
}

bool World::setBlock(int wx, int wy, int wz, uint32_t runtimeId, uint32_t airRuntimeId, size_t layer) {
    std::lock_guard lock(mutex_);
    return columns_[key(chunkOf(wx), chunkOf(wz))]
        .setBlock(localOf(wx), wy, localOf(wz), runtimeId, airRuntimeId, layer);
}

void World::applySubChunk(int chunkX, int chunkZ, int subY, SubChunk subChunk) {
    std::lock_guard lock(mutex_);
    columns_[key(chunkX, chunkZ)].setSubChunk(subY, std::move(subChunk));
}

size_t World::columnCount() const {
    std::lock_guard lock(mutex_);
    return columns_.size();
}

size_t World::totalNonAir(uint32_t air) const {
    std::lock_guard lock(mutex_);
    size_t total = 0;
    for (const auto& [k, column] : columns_) {
        (void)k;
        total += column.nonAirCount(air);
    }
    return total;
}

void World::clear() {
    std::lock_guard lock(mutex_);
    columns_.clear();
}

} // namespace obsidian::world
