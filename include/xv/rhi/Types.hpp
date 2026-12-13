#pragma once

#include <XVUtilities/Types.h>

#include <array>
#include <type_traits>
#include <utility>

namespace XV::RHI
{

// ---------------------------------------------------------------------------
// Bitmask enum support
// ---------------------------------------------------------------------------

template <typename E>
struct EnableBitmaskOperators : std::false_type
{
};

template <typename E>
concept BitmaskEnum = std::is_enum_v<E> && EnableBitmaskOperators<E>::value;

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator|( E lhs, E rhs ) noexcept
{
  return static_cast<E>( std::to_underlying( lhs ) | std::to_underlying( rhs ) );
}

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator&( E lhs, E rhs ) noexcept
{
  return static_cast<E>( std::to_underlying( lhs ) & std::to_underlying( rhs ) );
}

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator^( E lhs, E rhs ) noexcept
{
  return static_cast<E>( std::to_underlying( lhs ) ^ std::to_underlying( rhs ) );
}

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator~( E value ) noexcept
{
  return static_cast<E>( ~std::to_underlying( value ) );
}

template <BitmaskEnum E>
constexpr E &operator|=( E &lhs, E rhs ) noexcept
{
  return lhs = lhs | rhs;
}

template <BitmaskEnum E>
constexpr E &operator&=( E &lhs, E rhs ) noexcept
{
  return lhs = lhs & rhs;
}

// True if every bit of `flags` is set in `value`.
template <BitmaskEnum E>
[[nodiscard]] constexpr bool HasAll( E value, E flags ) noexcept
{
  return ( value & flags ) == flags;
}

// True if any bit of `flags` is set in `value`.
template <BitmaskEnum E>
[[nodiscard]] constexpr bool HasAny( E value, E flags ) noexcept
{
  return std::to_underlying( value & flags ) != 0;
}

#define XV_RHI_ENABLE_BITMASK( E )                                                                                     \
  template <>                                                                                                          \
  struct EnableBitmaskOperators<E> : std::true_type                                                                    \
  {                                                                                                                    \
  }

// ---------------------------------------------------------------------------
// Backends, queues
// ---------------------------------------------------------------------------

enum class Backend : u8
{
  Null,
  Vulkan,
  Metal, // future
  D3D12, // future
};

enum class QueueType : u8
{
  Graphics, // graphics + compute + transfer
  Compute,  // async compute (optional)
  Transfer, // dedicated copy queue (optional)
};

// ---------------------------------------------------------------------------
// Resource states (sync2-shaped, ADR-001 / research §2.4)
// ---------------------------------------------------------------------------

enum class ResourceState : u32
{
  Undefined = 0,
  Common = 1u << 0,
  VertexBuffer = 1u << 1,
  IndexBuffer = 1u << 2,
  UniformBuffer = 1u << 3,
  IndirectArgument = 1u << 4,
  ShaderResource = 1u << 5,
  UnorderedAccess = 1u << 6,
  RenderTarget = 1u << 7,
  DepthWrite = 1u << 8,
  DepthRead = 1u << 9,
  CopySrc = 1u << 10,
  CopyDst = 1u << 11,
  Present = 1u << 12,
  ResolveSrc = 1u << 13,
  ResolveDst = 1u << 14,
};
XV_RHI_ENABLE_BITMASK( ResourceState );

enum class ShaderStage : u32
{
  None = 0,
  Vertex = 1u << 0,
  Fragment = 1u << 1,
  Compute = 1u << 2,
  AllGraphics = Vertex | Fragment,
  All = Vertex | Fragment | Compute,
};
XV_RHI_ENABLE_BITMASK( ShaderStage );

// ---------------------------------------------------------------------------
// Usage flags & memory
// ---------------------------------------------------------------------------

enum class BufferUsage : u32
{
  None = 0,
  Vertex = 1u << 0,
  Index = 1u << 1,
  Uniform = 1u << 2,
  Storage = 1u << 3,
  Indirect = 1u << 4,
  CopySrc = 1u << 5,
  CopyDst = 1u << 6,
};
XV_RHI_ENABLE_BITMASK( BufferUsage );

enum class TextureUsage : u32
{
  None = 0,
  Sampled = 1u << 0,
  Storage = 1u << 1,
  RenderTarget = 1u << 2,
  DepthStencil = 1u << 3,
  CopySrc = 1u << 4,
  CopyDst = 1u << 5,
  Present = 1u << 6, // swapchain images only
};
XV_RHI_ENABLE_BITMASK( TextureUsage );

// ADR-004 memory classes (mapped to VMA usages in the Vulkan backend).
enum class MemoryUsage : u8
{
  GpuOnly,  // device-local; not mappable
  Upload,   // host-visible, write-combined, persistently mapped
  Readback, // host-visible, cached
  Dynamic,  // device-local if host-visible memory exists (ReBAR/UMA), otherwise Upload
};

[[nodiscard]] constexpr bool IsHostVisible( MemoryUsage usage ) noexcept
{
  return usage != MemoryUsage::GpuOnly;
}

// ---------------------------------------------------------------------------
// Formats
// ---------------------------------------------------------------------------

enum class Format : u16
{
  Undefined,

  // 8-bit
  R8Unorm,
  RG8Unorm,
  RGBA8Unorm,
  RGBA8Srgb,
  BGRA8Unorm,
  BGRA8Srgb,
  // 16-bit
  R16Float,
  RG16Float,
  RGBA16Float,
  R16Uint,
  // 32-bit
  R32Float,
  RG32Float,
  RGB32Float,
  RGBA32Float,
  R32Uint,
  RG32Uint,
  RGBA32Uint,
  // packed
  RGB10A2Unorm,
  RG11B10Float,
  // depth / stencil
  D16Unorm,
  D32Float,
  D24UnormS8Uint, // not available on Apple GPUs: query support (M4)
  D32FloatS8Uint,
  // block compressed (capability-gated, ADR-003)
  BC1RgbaUnorm,
  BC1RgbaSrgb,
  BC3RgbaUnorm,
  BC3RgbaSrgb,
  BC4RUnorm,
  BC5RgUnorm,
  BC6HRgbUfloat,
  BC7RgbaUnorm,
  BC7RgbaSrgb,
  ASTC4x4Unorm,
  ASTC4x4Srgb,

  Count,
};

struct FormatInfo
{
  u8 bytesPerBlock = 0;
  u8 blockWidth = 1;
  u8 blockHeight = 1;
  bool hasDepth = false;
  bool hasStencil = false;
  bool isSrgb = false;
  bool isCompressed = false;
};

[[nodiscard]] constexpr FormatInfo GetFormatInfo( Format format ) noexcept
{
  //                                   bytes  bw  bh  depth  stencil  srgb   compressed
  switch ( format )
  {
  case Format::Undefined: return {};
  case Format::R8Unorm: return { 1, 1, 1, false, false, false, false };
  case Format::RG8Unorm: return { 2, 1, 1, false, false, false, false };
  case Format::RGBA8Unorm: return { 4, 1, 1, false, false, false, false };
  case Format::RGBA8Srgb: return { 4, 1, 1, false, false, true, false };
  case Format::BGRA8Unorm: return { 4, 1, 1, false, false, false, false };
  case Format::BGRA8Srgb: return { 4, 1, 1, false, false, true, false };
  case Format::R16Float: return { 2, 1, 1, false, false, false, false };
  case Format::RG16Float: return { 4, 1, 1, false, false, false, false };
  case Format::RGBA16Float: return { 8, 1, 1, false, false, false, false };
  case Format::R16Uint: return { 2, 1, 1, false, false, false, false };
  case Format::R32Float: return { 4, 1, 1, false, false, false, false };
  case Format::RG32Float: return { 8, 1, 1, false, false, false, false };
  case Format::RGB32Float: return { 12, 1, 1, false, false, false, false };
  case Format::RGBA32Float: return { 16, 1, 1, false, false, false, false };
  case Format::R32Uint: return { 4, 1, 1, false, false, false, false };
  case Format::RG32Uint: return { 8, 1, 1, false, false, false, false };
  case Format::RGBA32Uint: return { 16, 1, 1, false, false, false, false };
  case Format::RGB10A2Unorm: return { 4, 1, 1, false, false, false, false };
  case Format::RG11B10Float: return { 4, 1, 1, false, false, false, false };
  case Format::D16Unorm: return { 2, 1, 1, true, false, false, false };
  case Format::D32Float: return { 4, 1, 1, true, false, false, false };
  case Format::D24UnormS8Uint: return { 4, 1, 1, true, true, false, false };
  case Format::D32FloatS8Uint: return { 8, 1, 1, true, true, false, false };
  case Format::BC1RgbaUnorm: return { 8, 4, 4, false, false, false, true };
  case Format::BC1RgbaSrgb: return { 8, 4, 4, false, false, true, true };
  case Format::BC3RgbaUnorm: return { 16, 4, 4, false, false, false, true };
  case Format::BC3RgbaSrgb: return { 16, 4, 4, false, false, true, true };
  case Format::BC4RUnorm: return { 8, 4, 4, false, false, false, true };
  case Format::BC5RgUnorm: return { 16, 4, 4, false, false, false, true };
  case Format::BC6HRgbUfloat: return { 16, 4, 4, false, false, false, true };
  case Format::BC7RgbaUnorm: return { 16, 4, 4, false, false, false, true };
  case Format::BC7RgbaSrgb: return { 16, 4, 4, false, false, true, true };
  case Format::ASTC4x4Unorm: return { 16, 4, 4, false, false, false, true };
  case Format::ASTC4x4Srgb: return { 16, 4, 4, false, false, true, true };
  case Format::Count: return {};
  }
  return {};
}

[[nodiscard]] constexpr bool IsDepthFormat( Format format ) noexcept
{
  return GetFormatInfo( format ).hasDepth;
}

[[nodiscard]] constexpr bool IsDepthStencilFormat( Format format ) noexcept
{
  const FormatInfo info = GetFormatInfo( format );
  return info.hasDepth || info.hasStencil;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

struct Extent2D
{
  u32 width = 0;
  u32 height = 0;
  constexpr bool operator==( const Extent2D & ) const noexcept = default;
};

struct Extent3D
{
  u32 width = 1;
  u32 height = 1;
  u32 depth = 1;
  constexpr bool operator==( const Extent3D & ) const noexcept = default;
};

struct Offset2D
{
  i32 x = 0;
  i32 y = 0;
  constexpr bool operator==( const Offset2D & ) const noexcept = default;
};

struct Rect2D
{
  Offset2D offset{};
  Extent2D extent{};
  constexpr bool operator==( const Rect2D & ) const noexcept = default;
};

// Viewport in framebuffer pixels. RHI convention: Y-up NDC, depth 0..1
// (backends that differ, e.g. Vulkan, compensate internally).
struct Viewport
{
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 width = 0.0f;
  f32 height = 0.0f;
  f32 minDepth = 0.0f;
  f32 maxDepth = 1.0f;
  constexpr bool operator==( const Viewport & ) const noexcept = default;
};

using ClearColor = std::array<f32, 4>;

} // namespace XV::RHI
