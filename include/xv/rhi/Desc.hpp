#pragma once

#include <xv/platform/NativeWindowHandle.hpp>
#include <xv/rhi/Handle.hpp>
#include <xv/rhi/Types.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace XV::RHI
{

inline constexpr u64 WholeSize = u64_max;

// Descriptors are plain aggregates intended for designated initialisers.
// Spans and string_views are only read during the Create* call; backends copy
// whatever they need to keep.

// ---------------------------------------------------------------------------
// Buffers & textures
// ---------------------------------------------------------------------------

struct BufferDesc
{
  u64 size = 0;
  BufferUsage usage = BufferUsage::None;
  MemoryUsage memory = MemoryUsage::GpuOnly;
  std::string_view debugName{};
};

enum class TextureDimension : u8
{
  Texture2D,
  Texture2DArray,
  TextureCube,
  Texture3D,
};

struct TextureDesc
{
  TextureDimension dimension = TextureDimension::Texture2D;
  Format format = Format::Undefined;
  Extent3D extent{};
  u32 mipLevels = 1;
  u32 arrayLayers = 1; // 6 for cubes
  u32 sampleCount = 1; // 1, 2, 4 or 8
  TextureUsage usage = TextureUsage::None;
  std::string_view debugName{};
};

struct SubresourceRange
{
  static constexpr u32 Remaining = u32_max;

  u32 baseMip = 0;
  u32 mipCount = Remaining;
  u32 baseLayer = 0;
  u32 layerCount = Remaining;

  [[nodiscard]] static constexpr SubresourceRange All() noexcept { return {}; }
};

// ---------------------------------------------------------------------------
// Samplers
// ---------------------------------------------------------------------------

enum class Filter : u8
{
  Nearest,
  Linear,
};

enum class MipmapMode : u8
{
  Nearest,
  Linear,
};

enum class AddressMode : u8
{
  Repeat,
  MirroredRepeat,
  ClampToEdge,
  ClampToBorder,
};

enum class BorderColor : u8
{
  TransparentBlack,
  OpaqueBlack,
  OpaqueWhite,
};

enum class CompareOp : u8
{
  Never,
  Less,
  Equal,
  LessOrEqual,
  Greater,
  NotEqual,
  GreaterOrEqual,
  Always,
};

// Note: there is deliberately no mipLodBias (not portable, ADR-003).
struct SamplerDesc
{
  Filter minFilter = Filter::Linear;
  Filter magFilter = Filter::Linear;
  MipmapMode mipmapMode = MipmapMode::Linear;
  AddressMode addressU = AddressMode::Repeat;
  AddressMode addressV = AddressMode::Repeat;
  AddressMode addressW = AddressMode::Repeat;
  f32 minLod = 0.0f;
  f32 maxLod = 1000.0f;
  f32 maxAnisotropy = 1.0f; // > 1 enables anisotropic filtering (max 16)
  std::optional<CompareOp> compare{};
  BorderColor borderColor = BorderColor::TransparentBlack;
  std::string_view debugName{};
};

// ---------------------------------------------------------------------------
// Shaders (ADR-005: offline-compiled SPIR-V / MSL / DXIL)
// ---------------------------------------------------------------------------

struct ShaderDesc
{
  ShaderStage stage = ShaderStage::None;
  std::span<const std::byte> code{};
  std::string_view entryPoint = "main";
  std::string_view debugName{};
};

// ---------------------------------------------------------------------------
// Binding model (ADR-005: frequency-based bind groups)
// ---------------------------------------------------------------------------

enum class BindingType : u8
{
  UniformBuffer,
  DynamicUniformBuffer, // bound with a dynamic offset at SetBindGroup
  StorageBuffer,
  ReadOnlyStorageBuffer,
  SampledTexture,
  StorageTexture,
  Sampler,
};

struct BindGroupLayoutEntry
{
  u32 binding = 0;
  BindingType type = BindingType::UniformBuffer;
  ShaderStage visibility = ShaderStage::All;
  u32 count = 1; // array size
};

struct BindGroupLayoutDesc
{
  std::span<const BindGroupLayoutEntry> entries{};
  std::string_view debugName{};
};

// One resource written into a bind group. Exactly one of buffer / texture /
// sampler must be set, matching the layout entry's BindingType.
struct BindGroupEntry
{
  u32 binding = 0;
  u32 arrayElement = 0;
  BufferHandle buffer{};
  u64 offset = 0;
  u64 size = WholeSize;
  TextureHandle texture{};
  SamplerHandle sampler{};
};

struct BindGroupDesc
{
  BindGroupLayoutHandle layout{};
  std::span<const BindGroupEntry> entries{};
  std::string_view debugName{};
};

// ---------------------------------------------------------------------------
// Pipelines
// ---------------------------------------------------------------------------

enum class VertexInputRate : u8
{
  PerVertex,
  PerInstance,
};

struct VertexBufferLayout
{
  u32 binding = 0;
  u32 stride = 0;
  VertexInputRate inputRate = VertexInputRate::PerVertex;
};

struct VertexAttribute
{
  u32 location = 0;
  u32 binding = 0;
  Format format = Format::Undefined;
  u32 offset = 0;
};

// No triangle fans (ADR-003 portability).
enum class PrimitiveTopology : u8
{
  PointList,
  LineList,
  LineStrip,
  TriangleList,
  TriangleStrip,
};

enum class CullMode : u8
{
  None,
  Front,
  Back,
};

enum class FrontFace : u8
{
  CounterClockwise,
  Clockwise,
};

enum class PolygonMode : u8
{
  Fill,
  Line, // capability-gated in practice (fillModeNonSolid)
};

struct RasterState
{
  CullMode cullMode = CullMode::Back;
  FrontFace frontFace = FrontFace::CounterClockwise;
  PolygonMode polygonMode = PolygonMode::Fill;
  bool depthClampEnable = false;
  bool depthBiasEnable = false;
  f32 depthBiasConstant = 0.0f;
  f32 depthBiasSlope = 0.0f;
};

struct DepthStencilState
{
  bool depthTestEnable = false;
  bool depthWriteEnable = false;
  CompareOp depthCompare = CompareOp::Greater; // reverse-Z by default (ADR-005)
};

enum class BlendFactor : u8
{
  Zero,
  One,
  SrcColor,
  OneMinusSrcColor,
  DstColor,
  OneMinusDstColor,
  SrcAlpha,
  OneMinusSrcAlpha,
  DstAlpha,
  OneMinusDstAlpha,
};

enum class BlendOp : u8
{
  Add,
  Subtract,
  ReverseSubtract,
  Min,
  Max,
};

enum class ColorWriteMask : u8
{
  None = 0,
  R = 1u << 0,
  G = 1u << 1,
  B = 1u << 2,
  A = 1u << 3,
  All = R | G | B | A,
};
XV_RHI_ENABLE_BITMASK( ColorWriteMask );

struct BlendState
{
  bool enable = false;
  BlendFactor srcColor = BlendFactor::One;
  BlendFactor dstColor = BlendFactor::Zero;
  BlendOp colorOp = BlendOp::Add;
  BlendFactor srcAlpha = BlendFactor::One;
  BlendFactor dstAlpha = BlendFactor::Zero;
  BlendOp alphaOp = BlendOp::Add;
};

struct ColorTargetState
{
  Format format = Format::Undefined;
  BlendState blend{};
  ColorWriteMask writeMask = ColorWriteMask::All;
};

struct GraphicsPipelineDesc
{
  ShaderHandle vertexShader{};
  ShaderHandle fragmentShader{}; // optional (depth-only passes)

  std::span<const VertexBufferLayout> vertexBuffers{};
  std::span<const VertexAttribute> vertexAttributes{};

  std::span<const BindGroupLayoutHandle> bindGroupLayouts{}; // index == set
  u32 pushConstantSize = 0;
  ShaderStage pushConstantStages = ShaderStage::AllGraphics;

  PrimitiveTopology topology = PrimitiveTopology::TriangleList;
  RasterState raster{};
  DepthStencilState depthStencil{};

  // Attachment formats (dynamic rendering: no render-pass objects).
  std::span<const ColorTargetState> colorTargets{};
  Format depthStencilFormat = Format::Undefined;
  u32 sampleCount = 1;

  std::string_view debugName{};
};

struct ComputePipelineDesc
{
  ShaderHandle computeShader{};
  std::span<const BindGroupLayoutHandle> bindGroupLayouts{};
  u32 pushConstantSize = 0;
  std::string_view debugName{};
};

// ---------------------------------------------------------------------------
// Render passes (dynamic rendering)
// ---------------------------------------------------------------------------

enum class LoadOp : u8
{
  Load,
  Clear,
  DontCare,
};

enum class StoreOp : u8
{
  Store,
  DontCare,
};

struct ColorAttachment
{
  TextureHandle texture{};
  TextureHandle resolveTarget{}; // optional MSAA resolve destination
  LoadOp loadOp = LoadOp::Clear;
  StoreOp storeOp = StoreOp::Store;
  ClearColor clearColor{ 0.0f, 0.0f, 0.0f, 1.0f };
  u32 mipLevel = 0;
  u32 arrayLayer = 0;
};

struct DepthStencilAttachment
{
  TextureHandle texture{};
  LoadOp depthLoadOp = LoadOp::Clear;
  StoreOp depthStoreOp = StoreOp::DontCare;
  f32 clearDepth = 0.0f; // reverse-Z clears to 0
  LoadOp stencilLoadOp = LoadOp::DontCare;
  StoreOp stencilStoreOp = StoreOp::DontCare;
  u8 clearStencil = 0;
  bool readOnly = false;
};

struct RenderPassDesc
{
  std::span<const ColorAttachment> colorAttachments{};
  std::optional<DepthStencilAttachment> depthStencil{};
  std::optional<Rect2D> renderArea{}; // defaults to the full attachment extent
  std::string_view debugName{};
};

// ---------------------------------------------------------------------------
// Swapchain & frames
// ---------------------------------------------------------------------------

enum class PresentMode : u8
{
  Fifo,      // vsync, always supported
  Mailbox,   // low-latency vsync, optional
  Immediate, // tearing, optional
};

struct SwapchainDesc
{
  // Window to present to. Null backend accepts nullopt (headless swapchain).
  std::optional<Platform::NativeWindowHandle> window{};
  Extent2D extent{};
  Format format = Format::BGRA8Srgb;
  u32 imageCount = 3;
  PresentMode presentMode = PresentMode::Fifo;
  std::string_view debugName{};
};

enum class FrameStatus : u8
{
  Ready,   // backbuffer acquired, render normally
  Skipped, // e.g. minimised window: do not record, do not call EndFrame
};

struct FrameContext
{
  u64 frameNumber = 0; // monotonically increasing
  u32 frameSlot = 0;   // frameNumber % framesInFlight
  FrameStatus status = FrameStatus::Ready;
  TextureHandle backbuffer{}; // invalid for headless frames
  Extent2D extent{};
};

// A point on a queue's timeline (ADR-004).
struct SubmitTicket
{
  QueueType queue = QueueType::Graphics;
  u64 value = 0;
  constexpr bool operator==( const SubmitTicket & ) const noexcept = default;
};

struct SubmitDesc
{
  std::span<const SubmitTicket> waits{}; // cross-queue waits
};

} // namespace XV::RHI
