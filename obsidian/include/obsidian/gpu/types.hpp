// Backend-neutral graphics vocabulary: formats, resource descriptions, load/store ops, limits.
//
// These types are the contract between the renderers (terrain, entity, UI, particles), the
// render graph and every backend. They follow Vulkan's model closely because Vulkan is the
// primary API, but a tile-based mobile GPU is the design target: attachment load/store
// behaviour is explicit everywhere, and the defaults keep render targets in tile memory.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/base/bytes.hpp"
#include "obsidian/base/result.hpp"

namespace obsidian::gpu {

// ---------------------------------------------------------------------------------------------
// Presentation
// ---------------------------------------------------------------------------------------------

struct Extent2D {
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    [[nodiscard]] float aspect() const noexcept {
        return height == 0 ? 1.0f : static_cast<float>(width) / static_cast<float>(height);
    }
    friend bool operator==(Extent2D a, Extent2D b) noexcept {
        return a.width == b.width && a.height == b.height;
    }
};

// Scales `source` down, preserving its aspect ratio, so its longest side is at most `max_side`.
// The CPU rasteriser fills pixels on the core that runs the frame loop, so a phone panel
// (2304x1440 on a mid-range tablet) is far past what it can do per frame: the fallback renders
// small and lets the compositor scale the buffer to the window instead.
[[nodiscard]] constexpr Extent2D fit_extent(Extent2D source, std::uint32_t max_side) noexcept {
    if (source.width == 0u || source.height == 0u || max_side == 0u) {
        return source;
    }
    const std::uint32_t longest = source.width > source.height ? source.width : source.height;
    if (longest <= max_side) {
        return source;
    }
    const float scale = static_cast<float>(max_side) / static_cast<float>(longest);
    const auto scaled_width = static_cast<std::uint32_t>(static_cast<float>(source.width) * scale);
    const auto scaled_height = static_cast<std::uint32_t>(static_cast<float>(source.height) * scale);
    // Never round down to nothing on an extreme aspect ratio.
    return Extent2D{scaled_width == 0u ? 1u : scaled_width,
                    scaled_height == 0u ? 1u : scaled_height};
}

struct Offset2D {
    std::int32_t x = 0;
    std::int32_t y = 0;
};

struct Rect2D {
    Offset2D offset;
    Extent2D extent;
};

// ---------------------------------------------------------------------------------------------
// Formats
// ---------------------------------------------------------------------------------------------

// Deliberately small: mobile drivers are fastest on these, and the client only needs them.
// `Rgba8Unorm` swapchains dominate Android; depth is D32Float (universally supported) with a
// depth-only render pass so tile memory holds no colour.
enum class Format : std::uint8_t {
    Undefined = 0,
    Rgba8Unorm,
    Rgba8Srgb,
    Bgra8Unorm,
    Bgra8Srgb,
    Rgba16Float,
    R8Unorm,
    Depth32Float,
    Depth24UnormStencil8,
};

[[nodiscard]] bool is_depth_format(Format format) noexcept;
[[nodiscard]] bool is_srgb_format(Format format) noexcept;
[[nodiscard]] std::uint32_t format_bytes_per_pixel(Format format) noexcept;
[[nodiscard]] std::string_view to_string(Format format) noexcept;

// Texture role decides the layout the render graph transitions into and the usage flags the
// backend requests. Nothing else infers usage from the format.
enum class TextureUsage : std::uint8_t {
    Sampled = 1u << 0u,
    ColorAttachment = 1u << 1u,
    DepthAttachment = 1u << 2u,
    TransferDestination = 1u << 3u,
    Storage = 1u << 4u,
};
[[nodiscard]] constexpr std::uint32_t to_bits(TextureUsage usage) noexcept {
    return static_cast<std::uint32_t>(usage);
}
[[nodiscard]] constexpr std::uint32_t operator|(TextureUsage a, TextureUsage b) noexcept {
    return to_bits(a) | to_bits(b);
}
[[nodiscard]] constexpr std::uint32_t operator|(std::uint32_t a, TextureUsage b) noexcept {
    return a | to_bits(b);
}
[[nodiscard]] constexpr bool has_usage(std::uint32_t flags, TextureUsage usage) noexcept {
    return (flags & to_bits(usage)) != 0;
}

enum class BufferUsage : std::uint8_t {
    Vertex = 1u << 0u,
    Index = 1u << 1u,
    Uniform = 1u << 2u,
    Storage = 1u << 3u,
    TransferSource = 1u << 4u,
    TransferDestination = 1u << 5u,
};
[[nodiscard]] constexpr std::uint32_t to_bits(BufferUsage usage) noexcept {
    return static_cast<std::uint32_t>(usage);
}
[[nodiscard]] constexpr std::uint32_t operator|(BufferUsage a, BufferUsage b) noexcept {
    return to_bits(a) | to_bits(b);
}
[[nodiscard]] constexpr std::uint32_t operator|(std::uint32_t a, BufferUsage b) noexcept {
    return a | to_bits(b);
}

// Memory residency. `DeviceLocalGpuOnly` is the fast path; `Upload` is host-visible staging.
enum class MemoryKind : std::uint8_t {
    DeviceLocalGpuOnly = 0,
    Upload,           // Host visible, host coherent, write-combined staging
    ReadbackBuffer,   // Host visible, cached, device-to-host
};

enum class IndexType : std::uint8_t { Uint16 = 0, Uint32 = 1 };

// ---------------------------------------------------------------------------------------------
// Resource descriptions
// ---------------------------------------------------------------------------------------------

struct BufferDesc {
    std::string name;
    std::uint64_t size = 0;
    std::uint32_t usage = 0;
    MemoryKind memory = MemoryKind::DeviceLocalGpuOnly;
    // Persistent means the buffer holds GPU-visible data for many frames (chunk meshes). A
    // transient buffer is reset every frame (frame uniforms, UI vertex batches).
    bool persistent = true;
};

struct TextureDesc {
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 1;
    std::uint32_t depth = 1;      // array layers
    std::uint32_t mip_levels = 1;
    Format format = Format::Rgba8Unorm;
    std::uint32_t usage = 0;
    // True for atlases and UI sprites where mips would bleed neighbours together.
    bool generate_mips = false;
};

enum class AddressMode : std::uint8_t { Repeat, ClampToEdge, MirroredRepeat };
enum class FilterMode : std::uint8_t { Nearest, Linear };
enum class SamplerMipmap : std::uint8_t { None, Nearest, Linear };

// Texture filtering is nearest by default: Minecraft's art is pixel art, and nearest sampling
// is also cheaper in texture cache on mobile. UI text may opt into linear filtering.
struct SamplerDesc {
    FilterMode min_filter = FilterMode::Nearest;
    FilterMode mag_filter = FilterMode::Nearest;
    SamplerMipmap mipmap = SamplerMipmap::None;
    AddressMode address_u = AddressMode::ClampToEdge;
    AddressMode address_v = AddressMode::ClampToEdge;
    float max_anisotropy = 1.0f;
    bool compare = false;  // depth comparison sampler for shadow passes

    friend bool operator==(const SamplerDesc& a, const SamplerDesc& b) noexcept {
        return a.min_filter == b.min_filter && a.mag_filter == b.mag_filter &&
               a.mipmap == b.mipmap && a.address_u == b.address_u &&
               a.address_v == b.address_v && a.max_anisotropy == b.max_anisotropy &&
               a.compare == b.compare;
    }
};

// ---------------------------------------------------------------------------------------------
// Attachments
// ---------------------------------------------------------------------------------------------

// LoadOp::DontCare is the important one for tile-based GPUs: it lets the driver skip fetching
// the previous contents, which is the difference between a 4 MB and a 0-byte read at 1080p.
enum class LoadOp : std::uint8_t { Load = 0, Clear, DontCare };
enum class StoreOp : std::uint8_t { Store = 0, DontCare };

struct ColorClear {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct DepthClear {
    float depth = 0.0f;      // Reversed-Z: 0 is the far plane.
    std::uint8_t stencil = 0;
};

struct ColorAttachmentDesc {
    std::string resource;  // render-graph resource name
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::Store;
    ColorClear clear;
    bool resolve_to_texture = false;
};

struct DepthAttachmentDesc {
    std::string resource;
    LoadOp load = LoadOp::Clear;
    // Depth rarely needs to survive the pass on mobile; discarding it keeps it in tile memory.
    StoreOp store = StoreOp::DontCare;
    DepthClear clear;
    bool read_only = false;
};

// ---------------------------------------------------------------------------------------------
// Pipelines
// ---------------------------------------------------------------------------------------------

enum class BlendMode : std::uint8_t {
    Opaque = 0,       // No blending, depth write on
    AlphaBlend,       // Standard src-alpha / one-minus-src-alpha
    Additive,         // Particles, glints
    PremultipliedAlpha,  // UI sprites straight from an atlas
};

enum class DepthTest : std::uint8_t { Disabled = 0, Less, LessEqual, Greater, GreaterEqual };

enum class CullMode : std::uint8_t { None = 0, Front, Back };

enum class PrimitiveTopology : std::uint8_t { Triangles = 0, Lines, TriangleStrip };

enum class VertexLayoutKind : std::uint8_t {
    Terrain = 0,   // position(packed), texture uv, light, tint
    Entity,        // position, uv, normal, tint
    Ui,            // position, uv, color
    Particle,      // position, uv, color, size
    Sky,
};

// How the fragment stage lights a surface. Both backends branch on this value: the Vulkan
// backend selects the shader variant, the reference backend selects its fragment maths. Keeping
// it in the pipeline description is what lets golden images match device output.
enum class ShadeModel : std::uint8_t {
    Lit = 0,       // sky/block light, ambient occlusion, tint
    Unlit,         // UI, sky quad, emissive
    LitCutout,     // leaves, grass: alpha-tested, lit
    Sky,
};

struct VertexBinding {
    std::uint32_t stride = 0;
    std::vector<VertexLayoutKind> pad;  // reserved for future multi-stream layouts
};

// Identifies a shader pair plus the fixed-function state it expects. The backend keys its
// pipeline cache on this value, so pipelines are built once per distinct state.
struct PipelineDesc {
    std::string name;                 // "terrain.opaque", "ui.textured", ...
    std::string vertex_shader;        // SPIR-V module name in the shader library
    std::string fragment_shader;
    VertexLayoutKind vertex_layout = VertexLayoutKind::Terrain;
    PrimitiveTopology topology = PrimitiveTopology::Triangles;
    CullMode cull = CullMode::Back;
    DepthTest depth_test = DepthTest::GreaterEqual;  // reversed-Z
    bool depth_write = true;
    BlendMode blend = BlendMode::Opaque;
    Format color_format = Format::Rgba8Unorm;
    Format depth_format = Format::Depth32Float;
    ShadeModel shade = ShadeModel::Lit;
    std::uint32_t push_constant_bytes = 80;  // model matrix (64) + tint (16)
    bool uses_texture_array = true;
    // Alpha cutout threshold is baked into the shader; the reference backend reads it here.
    float alpha_cutout = 0.5f;

    friend bool operator==(const PipelineDesc& a, const PipelineDesc& b) noexcept;
};

// ---------------------------------------------------------------------------------------------
// Device capabilities
// ---------------------------------------------------------------------------------------------

// GPU family detection guides scheduling choices, not rendering quality: a tile-based GPU
// wants different render-pass shapes than an immediate-mode one.
enum class GpuFamily : std::uint8_t {
    Unknown = 0,
    TileBasedAdreno,
    TileBasedMali,
    TileBasedPowerVr,
    TileBasedApple,
    TileBasedOther,
    ImmediateMode,
};

[[nodiscard]] GpuFamily classify_gpu(std::string_view vendor, std::string_view renderer) noexcept;
[[nodiscard]] std::string_view to_string(GpuFamily family) noexcept;

struct DeviceLimits {
    std::uint32_t max_texture_dimension = 2048;
    std::uint32_t max_texture_array_layers = 256;
    std::uint32_t max_push_constant_bytes = 128;
    std::uint32_t max_descriptor_sets = 4;
    std::uint32_t max_sampled_textures = 16;
    std::uint32_t max_vertex_attributes = 16;
    std::uint32_t max_framebuffer_width = 2048;
    std::uint32_t max_framebuffer_height = 2048;
    std::uint64_t min_uniform_buffer_offset_alignment = 64;
    std::uint32_t max_msaa_samples = 1;
    bool supports_reversed_z = true;   // Core in Vulkan; kept explicit for portability
    bool supports_timeline_semaphores = true;
    bool supports_occlusion_queries = true;
    bool supports_subgroup_operations = false;
};

struct DeviceCaps {
    std::string device_name = "unknown";
    std::string driver_version;
    GpuFamily family = GpuFamily::Unknown;
    DeviceLimits limits;
    // True when the driver keeps attachments in tile memory between passes on the same tile
    // (TBDR). The renderer avoids mid-pass resolves and prefers one pass per tile.
    bool tile_based = false;
    // Rough GPU memory budget the streaming system respects.
    std::uint64_t memory_budget_bytes = 512ull * 1024ull * 1024ull;
    std::uint32_t preferred_frames_in_flight = 2;
    Extent2D max_swapchain_extent{3840, 2160};
};

struct DeviceStatistics {
    std::uint64_t buffer_bytes = 0;
    std::uint64_t texture_bytes = 0;
    std::uint64_t transient_bytes = 0;
    std::uint64_t draw_calls = 0;
    std::uint64_t pipeline_count = 0;
    std::uint64_t descriptor_set_updates = 0;
    std::uint64_t barrier_count = 0;
    std::uint64_t render_passes = 0;
};

// Push constants shared by the terrain, entity and particle shaders. 80 bytes fits the 128-byte
// minimum push-constant range every Vulkan implementation must provide.
struct alignas(16) DrawPushConstants {
    float model[16];      // 64 bytes: model matrix
    float tint[4];        // 16 bytes: rgb + alpha/opacity
};

static_assert(sizeof(DrawPushConstants) == 80, "push constants must fit the portable minimum");
static_assert(sizeof(DrawPushConstants) <= 128, "exceeds Vulkan's guaranteed push constant size");

}  // namespace obsidian::gpu
