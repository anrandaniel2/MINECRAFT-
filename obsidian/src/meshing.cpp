#include "obsidian/meshing.hpp"

#include <algorithm>
#include <cstring>

namespace obsidian::meshing {
namespace {

// Corner templates per face: four corners (x,y,z offsets) in CCW order
// viewed from outside, with matching U/V. Mirrors the reference chunk
// shader's quad_corner table.
struct Corner { float x, y, z, u, v; };
constexpr Corner kCorners[6][4] = {
    // down (-Y)
    {{0, 0, 1, 0, 0}, {1, 0, 1, 1, 0}, {1, 0, 0, 1, 1}, {0, 0, 0, 0, 1}},
    // up (+Y)
    {{0, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {1, 1, 1, 1, 1}, {0, 1, 1, 0, 1}},
    // north (-Z)
    {{1, 0, 0, 0, 0}, {0, 0, 0, 1, 0}, {0, 1, 0, 1, 1}, {1, 1, 0, 0, 1}},
    // south (+Z)
    {{0, 0, 1, 1, 0}, {0, 1, 1, 1, 1}, {1, 1, 1, 0, 1}, {1, 0, 1, 0, 0}},
    // west (-X)
    {{0, 1, 1, 0, 1}, {0, 1, 0, 1, 1}, {0, 0, 0, 1, 0}, {0, 0, 1, 0, 0}},
    // east (+X)
    {{1, 0, 0, 1, 0}, {1, 1, 0, 0, 1}, {1, 1, 1, 0, 1}, {1, 0, 1, 1, 0}},
};
// AO neighbour offsets per corner: [side1, side2, corner] relative cells.
constexpr int kAoOffsets[6][4][3][3] = {
    // down
    {{{-1,-1,0},{0,-1,-1},{-1,-1,-1}}, {{1,-1,0},{0,-1,-1},{1,-1,-1}},
     {{1,-1,0},{0,-1,1},{1,-1,1}},     {{-1,-1,0},{0,-1,1},{-1,-1,1}}},
    // up
    {{{-1,1,0},{0,1,-1},{-1,1,-1}}, {{1,1,0},{0,1,-1},{1,1,-1}},
     {{1,1,0},{0,1,1},{1,1,1}},     {{-1,1,0},{0,1,1},{-1,1,1}}},
    // north
    {{{1,0,-1},{0,-1,-1},{1,-1,-1}}, {{-1,0,-1},{0,-1,-1},{-1,-1,-1}},
     {{-1,1,-1},{0,-1,-1},{-1,0,-1}}, {{1,1,-1},{0,-1,-1},{1,0,-1}}},
    // south
    {{{-1,0,1},{0,-1,1},{-1,-1,1}}, {{1,0,1},{0,-1,1},{1,-1,1}},
     {{1,1,1},{0,-1,1},{1,0,1}},     {{-1,1,1},{0,-1,1},{-1,0,1}}},
    // west
    {{{-1,1,1},{-1,0,-1},{-1,1,-1}}, {{-1,1,-1},{-1,-1,0},{-1,0,-1}},
     {{-1,0,-1},{-1,-1,0},{-1,-1,-1}}, {{-1,0,1},{-1,-1,0},{-1,-1,1}}},
    // east
    {{{1,0,1},{1,-1,0},{1,-1,1}}, {{1,-1,0},{1,1,-1},{1,0,-1}},
     {{1,1,-1},{1,-1,0},{1,-1,-1}}, {{1,0,1},{1,1,0},{1,1,1}}},
};
constexpr float kAoCurve[4] = {0.45F, 0.65F, 0.82F, 1.0F};

bool faceVisible(const world::BlockDef& self, const world::BlockDef& neighbour) {
    if (neighbour.id == self.id && !self.cutout && !neighbour.liquid) return false;
    if (neighbour.opaque) return false;
    if (neighbour.liquid && self.liquid) return false;
    if (self.liquid && !neighbour.liquid && neighbour.id != 0) return false;
    return true;
}

} // namespace

PackedQuad packQuad(int x, int y, int z, uint8_t face, uint8_t layer,
                    uint16_t textureIndex, uint16_t blockId) {
    // 9 bits/axis biased by 256 (27 bits), face in bits 27..29, layer bit 30.
    PackedQuad q;
    q.geometry = uint32_t(clampv(x + 256, 0, 511)) | (uint32_t(clampv(y + 256, 0, 511)) << 9) |
                 (uint32_t(clampv(z + 256, 0, 511)) << 18) | (uint32_t(face & 7) << 27) |
                 (uint32_t(layer & 1) << 30);
    q.material = textureIndex | (uint32_t(blockId) << 16);
    return q;
}

uint64_t subChunkIdentity(const world::SubChunk& subChunk) {
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
    mix(subChunk.version());
    mix(subChunk.storageCount());
    for (const auto& storage : subChunk.storages()) {
        mix(storage.bits());
        mix(storage.palette().size());
        for (uint32_t v : storage.palette()) mix(v);
        for (uint32_t w : storage.words()) mix(w);
    }
    return h;
}

Streams meshSubChunk(const MeshContext& ctx, int originX, int originY, int originZ) {
    Streams out;
    if (!ctx.blockAt || ctx.registry == nullptr) return out;

    auto blockDef = [&](int wx, int wy, int wz) -> const world::BlockDef& {
        return ctx.registry->at(ctx.blockAt(wx, wy, wz));
    };
    auto isOpaqueAt = [&](int wx, int wy, int wz) -> bool {
        return blockDef(wx, wy, wz).opaque;
    };

    for (int y = 0; y < 16; ++y)
        for (int z = 0; z < 16; ++z)
            for (int x = 0; x < 16; ++x) {
                int wx = originX + x, wy = originY + y, wz = originZ + z;
                const world::BlockDef& def = blockDef(wx, wy, wz);
                if (def.id == ctx.airId && def.name == "minecraft:air") continue;
                if (def.id == ctx.airId) continue;

                std::vector<Vertex>* verts = nullptr;
                std::vector<uint32_t>* idxs = nullptr;
                if (def.cutout) { verts = &out.cutoutVertices; idxs = &out.cutoutIndices; }
                else if (!def.opaque) { verts = &out.translucentVertices; idxs = &out.translucentIndices; }
                else { verts = &out.opaqueVertices; idxs = &out.opaqueIndices; }

                uint8_t lightLevel = ctx.lightAt ? ctx.lightAt(wx, wy, wz) : 15;
                float lightBase = 0.18F + 0.82F * (float(lightLevel) / 15.0F);
                int texCol = ctx.atlasColumns > 0 ? int(def.textureIndex % uint16_t(ctx.atlasColumns)) : 0;
                int texRow = ctx.atlasColumns > 0 ? int(def.textureIndex / uint16_t(ctx.atlasColumns)) : 0;
                float cellU = ctx.atlasColumns > 0 ? 1.0F / float(ctx.atlasColumns) : 1.0F;
                float cellV = ctx.atlasRows > 0 ? 1.0F / float(ctx.atlasRows) : 1.0F;

                for (int face = 0; face < 6; ++face) {
                    const auto& n = kFaceNormal[face];
                    const world::BlockDef& neighbour = blockDef(wx + n[0], wy + n[1], wz + n[2]);
                    if (!faceVisible(def, neighbour)) continue;

                    float ao[4];
                    for (int c = 0; c < 4; ++c) {
                        bool side1 = isOpaqueAt(wx + kAoOffsets[face][c][0][0], wy + kAoOffsets[face][c][0][1], wz + kAoOffsets[face][c][0][2]);
                        bool side2 = isOpaqueAt(wx + kAoOffsets[face][c][1][0], wy + kAoOffsets[face][c][1][1], wz + kAoOffsets[face][c][1][2]);
                        bool corner = isOpaqueAt(wx + kAoOffsets[face][c][2][0], wy + kAoOffsets[face][c][2][1], wz + kAoOffsets[face][c][2][2]);
                        int level = (side1 && side2) ? 0 : 3 - (int(side1) + int(side2) + int(corner));
                        ao[c] = kAoCurve[clampv(level, 0, 3)];
                    }

                    uint32_t base = uint32_t(verts->size());
                    for (int c = 0; c < 4; ++c) {
                        const Corner& corner = kCorners[face][c];
                        Vertex v;
                        v.x = float(wx) + corner.x;
                        v.y = float(wy) + corner.y;
                        v.z = float(wz) + corner.z;
                        v.u = (float(texCol) + corner.u) * cellU;
                        v.v = (float(texRow) + corner.v) * cellV;
                        v.light = lightBase * kFaceShade[face] * ao[c];
                        v.face = uint8_t(face);
                        verts->push_back(v);
                    }
                    // Flip the quad diagonal when the AO gradient prefers it.
                    if (ao[0] + ao[2] > ao[1] + ao[3]) {
                        idxs->insert(idxs->end(), {base + 0, base + 1, base + 2, base + 0, base + 2, base + 3});
                    } else {
                        idxs->insert(idxs->end(), {base + 1, base + 2, base + 3, base + 1, base + 3, base + 0});
                    }
                }
            }
    return out;
}

} // namespace obsidian::meshing
