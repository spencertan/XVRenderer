#pragma once

#include <xv/rhi/Capabilities.hpp>
#include <xv/rhi/CommandList.hpp>
#include <xv/rhi/Desc.hpp>
#include <xv/rhi/Error.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace XV::RHI
{

enum class MessageSeverity : u8
{
  Info,
  Warning,
  Error,
};

using MessageCallback = std::function<void( MessageSeverity, std::string_view )>;

struct DeviceDesc
{
  Backend backend = Backend::Vulkan;
  bool enableValidation =
#if defined( XV_DEBUG )
      true;
#else
      false;
#endif
  bool enableGpuMarkers = true;
  u32 framesInFlight = 2; // 1..Limits::MaxFramesInFlight
  // Receives validation and backend diagnostics. If empty, messages of
  // severity Warning and above are written to stderr.
  MessageCallback messageCallback{};
};

// Live-object and timeline statistics; also the basis of the leak gate (M5).
struct DeviceStats
{
  u32 liveBuffers = 0;
  u32 liveTextures = 0; // excludes swapchain-owned backbuffers
  u32 liveSamplers = 0;
  u32 liveShaders = 0;
  u32 liveBindGroupLayouts = 0;
  u32 liveBindGroups = 0;
  u32 livePipelines = 0;
  u32 liveSwapchains = 0;
  u32 pendingDeletions = 0;
  u64 submittedTicket = 0; // graphics timeline
  u64 completedTicket = 0;
  u64 validationErrors = 0;
  u64 validationWarnings = 0;

  [[nodiscard]] constexpr u32 LiveObjects() const noexcept
  {
    return liveBuffers + liveTextures + liveSamplers + liveShaders + liveBindGroupLayouts + liveBindGroups +
           livePipelines + liveSwapchains;
  }
};

// The device: resource factory, command-list pool and submission point.
//
// Lifetime rules (ADR-001 / ADR-004):
//  * Create* returns a generational handle or an Error.
//  * Destroy(h) invalidates every copy of `h` immediately; the native objects
//    are released once the GPU has finished every submission that may use
//    them (deferred deletion, drained in BeginFrame/WaitIdle).
//  * Destroying a null handle is a no-op; destroying a stale one is reported
//    as a validation error.
class Device
{
public:
  virtual ~Device() = default;

  Device( const Device & ) = delete;
  Device &operator=( const Device & ) = delete;
  Device( Device && ) = delete;
  Device &operator=( Device && ) = delete;

  [[nodiscard]] virtual Backend GetBackend() const noexcept = 0;
  [[nodiscard]] virtual const Capabilities &GetCapabilities() const noexcept = 0;
  [[nodiscard]] virtual DeviceStats GetStats() const = 0;

  // Resources -----------------------------------------------------------------
  [[nodiscard]] virtual std::expected<BufferHandle, Error>
  CreateBuffer( const BufferDesc &desc, std::span<const std::byte> initialData = {} ) = 0;
  [[nodiscard]] virtual std::expected<TextureHandle, Error> CreateTexture( const TextureDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<SamplerHandle, Error> CreateSampler( const SamplerDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<ShaderHandle, Error> CreateShader( const ShaderDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<BindGroupLayoutHandle, Error>
  CreateBindGroupLayout( const BindGroupLayoutDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<BindGroupHandle, Error> CreateBindGroup( const BindGroupDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<PipelineHandle, Error>
  CreateGraphicsPipeline( const GraphicsPipelineDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<PipelineHandle, Error>
  CreateComputePipeline( const ComputePipelineDesc &desc ) = 0;

  virtual void Destroy( BufferHandle handle ) = 0;
  virtual void Destroy( TextureHandle handle ) = 0;
  virtual void Destroy( SamplerHandle handle ) = 0;
  virtual void Destroy( ShaderHandle handle ) = 0;
  virtual void Destroy( BindGroupLayoutHandle handle ) = 0;
  virtual void Destroy( BindGroupHandle handle ) = 0;
  virtual void Destroy( PipelineHandle handle ) = 0;
  virtual void Destroy( SwapchainHandle handle ) = 0;

  // Host access to Upload / Readback / Dynamic buffers. The mapping stays
  // valid until the buffer is destroyed (persistent mapping).
  [[nodiscard]] virtual std::expected<std::span<std::byte>, Error> MapBuffer( BufferHandle handle ) = 0;

  [[nodiscard]] virtual std::expected<TextureDesc, Error> GetTextureDesc( TextureHandle handle ) const = 0;

  // Swapchains & frames -------------------------------------------------------
  [[nodiscard]] virtual std::expected<SwapchainHandle, Error> CreateSwapchain( const SwapchainDesc &desc ) = 0;
  [[nodiscard]] virtual std::expected<void, Error> ResizeSwapchain( SwapchainHandle handle, Extent2D extent ) = 0;

  // Waits until the frame slot is free, releases retired resources, and
  // acquires the next backbuffer. Pass a null handle for a headless frame.
  [[nodiscard]] virtual std::expected<FrameContext, Error> BeginFrame( SwapchainHandle swapchain = {} ) = 0;
  // Presents the backbuffer (which must be in ResourceState::Present).
  [[nodiscard]] virtual std::expected<void, Error> EndFrame( SwapchainHandle swapchain = {} ) = 0;

  // Commands -----------------------------------------------------------------
  // The returned list is owned by the device and valid until it is submitted.
  [[nodiscard]] virtual CommandList &BeginCommandList( QueueType queue = QueueType::Graphics ) = 0;
  [[nodiscard]] virtual std::expected<SubmitTicket, Error> Submit( std::span<CommandList *const> lists,
                                                                   const SubmitDesc &desc = {} ) = 0;
  [[nodiscard]] std::expected<SubmitTicket, Error> Submit( CommandList &list, const SubmitDesc &desc = {} )
  {
    CommandList *lists[] = { &list };
    return Submit( std::span<CommandList *const>{ lists }, desc );
  }

  [[nodiscard]] virtual bool IsComplete( SubmitTicket ticket ) const = 0;
  // Blocks until all submitted work is complete and drains deletion queues.
  virtual void WaitIdle() = 0;

protected:
  Device() = default;
};

// Creates a device for the requested backend. Returns
// Error::BackendUnavailable if the backend is not compiled in or no suitable
// adapter exists.
[[nodiscard]] std::expected<std::unique_ptr<Device>, Error> CreateDevice( const DeviceDesc &desc );

// True if the backend was compiled into this build.
[[nodiscard]] bool IsBackendCompiled( Backend backend ) noexcept;

[[nodiscard]] constexpr std::string_view ToString( Backend backend ) noexcept
{
  switch ( backend )
  {
  case Backend::Null: return "Null";
  case Backend::Vulkan: return "Vulkan";
  case Backend::Metal: return "Metal";
  case Backend::D3D12: return "D3D12";
  }
  return "Unknown";
}

} // namespace XV::RHI
