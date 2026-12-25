#include <obsidian/world/chunk.hpp>

#include <algorithm>
#include <stdexcept>

namespace obsidian::world {
std::uint64_t packed_position(int x, int z) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) |
           static_cast<std::uint32_t>(z);
}
int packed_index(int x, int y, int z) {
    return ((x & 15) << 8) | ((z & 15) << 4) | (y & 15);
}
int section_y(int y) {
    return y >= 0 ? y / 16 : (y - 15) / 16;
}
SectionKey section_of(Position p) {
    return {p.x >= 0 ? p.x / 16 : (p.x - 15) / 16, section_y(p.y),
            p.z >= 0 ? p.z / 16 : (p.z - 15) / 16};
}
ChunkPosition chunk_of(Position p) {
    auto s = section_of(p);
    return {s.x, s.z};
}
int palette_bits(std::size_t length) {
    if (length <= 1)
        return 0;
    if (length <= 2)
        return 1;
    if (length <= 4)
        return 2;
    if (length <= 8)
        return 3;
    if (length <= 16)
        return 4;
    if (length <= 32)
        return 5;
    if (length <= 64)
        return 6;
    if (length <= 256)
        return 8;
    if (length <= kSectionVolume)
        return 16;
    throw std::runtime_error("palette exceeds 4096 entries");
}
int palette_words(int bits) {
    if (bits == 0)
        return 0;
    if (bits != 1 && bits != 2 && bits != 3 && bits != 4 && bits != 5 && bits != 6 && bits != 8 &&
        bits != 16)
        throw std::runtime_error("invalid palette bits");
    const int per = 32 / bits;
    return (kSectionVolume + per - 1) / per;
}
Block Palette::at(int index) const {
    if (index < 0 || index >= kSectionVolume)
        throw std::out_of_range("voxel index");
    if (values.empty())
        return kAir;
    if (bits == 0)
        return values[0];
    const int per = 32 / bits;
    if (static_cast<std::size_t>(index / per) >= data.size())
        return values[0];
    const auto slot = (data[index / per] >> (bits * (index % per))) & ((1u << bits) - 1);
    return slot < values.size() ? values[slot] : values[0];
}
namespace {
std::optional<std::uint32_t> slot(const Palette& palette, int index) {
    if (!palette.bits)
        return 0;
    const int per = 32 / palette.bits;
    if (static_cast<std::size_t>(index / per) >= palette.data.size())
        return {};
    return (palette.data[index / per] >> (palette.bits * (index % per))) &
           ((1u << palette.bits) - 1);
}
void write_slot(Palette& palette, int index, std::uint32_t value) {
    if (!palette.bits)
        return;
    const int per = 32 / palette.bits, shift = palette.bits * (index % per);
    auto& word = palette.data[index / per];
    const auto mask = (1u << palette.bits) - 1;
    word = (word & ~(mask << shift)) | (value << shift);
}
bool canonical(const Palette& palette) {
    if (palette.values.empty() || palette.values.size() > kSectionVolume ||
        palette.bits != palette_bits(palette.values.size()) ||
        palette.data.size() != static_cast<std::size_t>(palette_words(palette.bits)))
        return false;
    if (!palette.bits)
        return palette.values.size() == 1;
    const int per = 32 / palette.bits;
    for (std::size_t i = 0; i < palette.data.size(); ++i) {
        const auto slots = std::min(per, kSectionVolume - int(i) * per);
        const int used = slots * palette.bits;
        if (used < 32 && (palette.data[i] >> used))
            return false;
    }
    std::unordered_map<Block, bool> unique;
    for (auto value : palette.values)
        if (!unique.emplace(value, true).second)
            return false;
    return true;
}
void rebuild(Palette& palette, int index, Block block) {
    std::array<Block, kSectionVolume> cells{};
    for (int i = 0; i < kSectionVolume; ++i)
        cells[i] = palette.at(i);
    cells[index] = block;
    std::unordered_map<Block, std::uint16_t> used;
    for (auto value : cells)
        ++used[value];
    std::vector<Block> values;
    std::vector<std::uint16_t> counts;
    for (auto value : palette.values)
        if (auto found = used.find(value); found != used.end() && found->second) {
            values.push_back(value);
            counts.push_back(found->second);
            found->second = 0;
        }
    if (auto found = used.find(block); found != used.end() && found->second) {
        values.push_back(block);
        counts.push_back(found->second);
    }
    const int width = palette_bits(values.size());
    std::vector<std::uint32_t> words(palette_words(width));
    std::unordered_map<Block, std::uint32_t> slots;
    for (std::size_t i = 0; i < values.size(); ++i)
        slots.emplace(values[i], i);
    if (width) {
        const int per = 32 / width;
        for (int i = 0; i < kSectionVolume; ++i)
            words[i / per] |= slots.at(cells[i]) << (width * (i % per));
    }
    palette.values = std::move(values);
    palette.data = std::move(words);
    palette.bits = width;
    palette.counts = std::move(counts);
}
} // namespace
void Palette::set(int index, Block block) {
    if (index < 0 || index >= kSectionVolume)
        throw std::out_of_range("voxel index");
    if (at(index) == block)
        return;
    if (counts.empty()) {
        if (!canonical(*this)) {
            rebuild(*this, index, block);
            return;
        }
        counts.assign(values.size(), 0);
        for (int i = 0; i < kSectionVolume; ++i) {
            auto s = slot(*this, i);
            if (!s || *s >= counts.size()) {
                counts.clear();
                rebuild(*this, index, block);
                return;
            }
            ++counts[*s];
        }
        if (std::find(counts.begin(), counts.end(), 0) != counts.end()) {
            counts.clear();
            rebuild(*this, index, block);
            return;
        }
    }
    const auto source = slot(*this, index);
    if (!source || *source >= counts.size()) {
        counts.clear();
        rebuild(*this, index, block);
        return;
    }
    auto destination = std::find(values.begin(), values.end(), block);
    if (counts[*source] == 1 ||
        (destination == values.end() && palette_bits(values.size() + 1) != bits)) {
        rebuild(*this, index, block);
        return;
    }
    if (destination == values.end()) {
        values.push_back(block);
        counts.push_back(0);
        destination = values.end() - 1;
    }
    const auto position = static_cast<std::uint32_t>(destination - values.begin());
    --counts[*source];
    ++counts[position];
    write_slot(*this, index, position);
}
Palette Palette::decode(int bits, std::span<const std::uint32_t> words,
                        std::vector<Block> palette) {
    if (bits != 0 && bits != 1 && bits != 2 && bits != 3 && bits != 4 && bits != 5 && bits != 6 &&
        bits != 8 && bits != 16)
        throw std::runtime_error("invalid palette bits");
    if (palette.empty() || palette.size() > kSectionVolume)
        throw std::runtime_error("invalid palette size");
    if (bits == 0 && palette.size() != 1)
        throw std::runtime_error("singleton palette size");
    if (bits != 0 && bits != 16 && palette.size() > (std::size_t(1) << bits))
        throw std::runtime_error("palette too large for bit width");
    const auto needed = palette_words(bits);
    std::vector<std::uint32_t> data(words.begin(), words.end());
    if (data.size() < static_cast<std::size_t>(needed))
        data.resize(needed);
    if (bits) {
        const int per = 32 / bits;
        const std::uint32_t mask = (1u << bits) - 1;
        for (int i = 0; i < kSectionVolume; ++i) {
            const auto shift = bits * (i % per);
            if (((data[i / per] >> shift) & mask) >= palette.size())
                data[i / per] &= ~(mask << shift);
        }
    }
    return {std::move(palette), std::move(data), bits, {}};
}
std::optional<Block> World::at(Position p) const {
    auto s = section(section_of(p));
    if (!s)
        return {};
    return s->palette.at(packed_index(p.x, p.y, p.z));
}
Section* World::section(SectionKey key) {
    auto found = sections_.find(key);
    return found == sections_.end() ? nullptr : &found->second;
}
const Section* World::section(SectionKey key) const {
    auto found = sections_.find(key);
    return found == sections_.end() ? nullptr : &found->second;
}
Section& World::ensure_section(SectionKey key) {
    return sections_[key];
}
void World::put(Position p, Block b) {
    ensure_section(section_of(p)).palette.set(packed_index(p.x, p.y, p.z), b);
}
void World::insert(SectionKey key, Section section) {
    sections_.insert_or_assign(key, std::move(section));
}
std::vector<ChunkPosition> World::chunks() const {
    std::vector<ChunkPosition> chunks;
    for (const auto& [k, v] : sections_) {
        ChunkPosition p{k.x, k.z};
        if (std::find(chunks.begin(), chunks.end(), p) == chunks.end())
            chunks.push_back(p);
    }
    return chunks;
}
std::size_t World::retained_bytes() const {
    std::size_t out = 0;
    for (const auto& [k, v] : sections_)
        out += v.palette.retained_bytes() + sizeof(v);
    return out;
}
} // namespace obsidian::world
