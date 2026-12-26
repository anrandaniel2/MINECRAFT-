// Vertex formats and the frame uniform block: the data contract between CPU geometry and the
// shaders. Both backends decode exactly these structs, so a mesh that renders correctly in the
// reference rasteriser produces identical geometry in Vulkan.
//
// Sizes are chosen for mobile: 24-byte terrain vertices halve the index-fetch bandwidth of a
// 32-byte layout on a 4-byte-aligned tile GPU, and positions stay float32 because chunk-local
// coordinates need the precision (world offsets come from the model matrix, not the vertex).
#pragma once

#include <cstdint>

#include "obsidian/math/mat.hpp"
#include "obsidian/math/vec.hpp"

namespace obsidian::gpu {

// Frame-wide constants. Bound once per pass as a uniform buffer, layout shared with
// `shaders/common.glsl`. Matrices are column-major, matching GLSL and math::Mat4.
struct alignas(16) FrameUniforms {
    float view[16];
    float projection[16];
    float view_projection[16];
    float shadow_view_projection[16];
    // xyz = camera position in world space, w = seconds since session start (animated materials)
    float camera_position[4];
    // x = fog start, y = fog end, z = fog density exponent, w = fog enabled (0/1)
    float fog[4];
    // x = sky light scalar, y = block light scalar, z = ambient floor, w = exposure
    float lighting[4];
    // x = drawable width in pixels, y = height, z = 1/width, w = 1/height
    float screen[4];
    // xyz = sun direction (normalized, towards the sun), w = daylight strength 0..1
    float sun[4];
    // x = ui scale, y = gui scale, z = output gamma, w = reserved
    float ui[4];

    void set_view(const math::Mat4& matrix) noexcept;
    void set_projection(const math::Mat4& matrix) noexcept;
    void set_view_projection(const math::Mat4& matrix) noexcept;
    void set_shadow_view_projection(const math::Mat4& matrix) noexcept;
};

static_assert(sizeof(FrameUniforms) % 16 == 0,
              "uniform blocks are 16-byte aligned so std140 and std430 agree");
static_assert(sizeof(FrameUniforms) == 4 * 64 + 6 * 16, "uniform block layout changed");

// ---------------------------------------------------------------------------------------------
// Terrain: 24 bytes. `u`/`v` are atlas texel coordinates (0..atlas size), resolved in the shader
// against the atlas extent so mip selection stays correct as atlases grow.
// ---------------------------------------------------------------------------------------------
struct TerrainVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::uint16_t u = 0;
    std::uint16_t v = 0;
    std::uint8_t sky_light = 0;    // 0..15
    std::uint8_t block_light = 0;  // 0..15
    std::uint8_t ambient_occlusion = 255;  // 0..255, 255 = fully open
    std::uint8_t flags = 0;        // bit0: water surface, bit1: foliage sway, bit2: emissive
    std::uint8_t tint_r = 255;
    std::uint8_t tint_g = 255;
    std::uint8_t tint_b = 255;
    std::uint8_t tint_a = 255;
};

static_assert(sizeof(TerrainVertex) == 24, "terrain vertex size is part of the shader contract");

enum TerrainVertexFlags : std::uint8_t {
    kTerrainFlagWater = 1u << 0u,
    kTerrainFlagSway = 1u << 1u,
    kTerrainFlagEmissive = 1u << 2u,
};

// ---------------------------------------------------------------------------------------------
// Entity: 32 bytes. Positions are model-local; the model matrix supplies world placement and
// bone transforms are baked on the CPU into one dynamic vertex range per actor part.
// ---------------------------------------------------------------------------------------------
struct EntityVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float nx = 0.0f;
    float ny = 1.0f;
    float nz = 0.0f;
    std::uint16_t u = 0;
    std::uint16_t v = 0;
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t a = 255;
};

static_assert(sizeof(EntityVertex) == 32, "entity vertex size is part of the shader contract");

// ---------------------------------------------------------------------------------------------
// UI: 20 bytes. Positions are in drawable pixels with the origin at the top-left; the vertex
// shader converts them with the screen uniforms, so UI layout never depends on the swapchain
// extent and resolution changes do not shift controls.
// ---------------------------------------------------------------------------------------------
struct UiVertex {
    float x = 0.0f;
    float y = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t a = 255;
};

static_assert(sizeof(UiVertex) == 20, "ui vertex size is part of the shader contract");

// ---------------------------------------------------------------------------------------------
// Particle: 24 bytes. Billboard corners are expanded on the CPU; particles are instanced per
// texture in the renderer, so one draw covers a whole texture batch.
// ---------------------------------------------------------------------------------------------
struct ParticleVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t a = 255;
};

static_assert(sizeof(ParticleVertex) == 24, "particle vertex size is part of the shader contract");

// The sky pass draws a full-screen triangle from three generated vertices; no vertex buffer is
// bound and the shader writes clip-space positions directly.

}  // namespace obsidian::gpu
