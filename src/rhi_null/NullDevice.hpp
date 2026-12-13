#pragma once

#include "CommandLog.hpp"

#include "rhi/DeletionQueue.hpp"
#include "rhi/ResourcePool.hpp"

#include <xv/rhi/Device.hpp>

#include <array>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace XV::RHI::Null
{

// ---------------------------------------------------------------------------
// Resource records
// ---------------------------------------------------------------------------

struct NullBuffer
{
  BufferDesc desc{}; // debugName cleared; see `name`
  std::string name;
  std::vector<std::byte> storage;
  ResourceState state = ResourceState::Undefined;
};

struct NullTexture
{
  TextureDesc desc{};
  std::string name;
  ResourceState state = ResourceState::Undefined;
  SwapchainHandle owner{}; // set for swapchain backbuffers
};

struct NullSampler
{
  SamplerDesc desc{};
  std::string name;
};

struct NullShader
{
  ShaderStage stage = ShaderStage::None;
  std::string entryPoint;
  std::vector<std::byte> code;
  std::string name;
};

struct NullBindGroupLayout
{
  std::vector<BindGroupLayoutEntry> entries;
  u32 dynamicBufferCount = 0;
  std::string name;
};

struct NullBindGroup
{
  BindGroupLayoutHandle layout{};
  std::vector<BindGroupEntry> entries;
  std::string name;
};

struct NullPipeline
{
  bool isCompute = false;
  std::vector<Format> colorFormats;
  Format depthFormat = Format::Undefined;
  u32 sampleCount = 1;
  std::vector<BindGroupLayoutHandle> layouts;
  u32 pushConstantSize = 0;
  std::string name;
};

struct NullSwapchain
{
  SwapchainDesc desc{};
  std::string name;
  std::vector<TextureHandle> images;
  u32 currentImage = 0;
};

using RetiredResource = std::variant<NullBuffer, NullTexture, NullSampler, NullShader, NullBindGroupLayout,
                                     NullBindGroup, NullPipeline, NullSwapchain>;

class NullDevice;

// ---------------------------------------------------------------------------
// Command list
// ---------------------------------------------------------------------------

class NullCommandList final : public CommandList
{
public:
  NullCommandList( NullDevice &device, u32 id ) : m_device( device ), m_id( id ) {}
  ~NullCommandList() = default;

  NullCommandList( const NullCommandList & ) = delete;
  NullCommandList &operator=( const NullCommandList & ) = delete;
  NullCommandList( NullCommandList && ) = delete;
  NullCommandList &operator=( NullCommandList && ) = delete;

  using CommandList::Barrier;

  [[nodiscard]] QueueType GetQueueType() const noexcept override { return m_queue; }

  void Barrier( std::span<const BufferBarrier> buffers, std::span<const TextureBarrier> textures ) override;
  void BeginRenderPass( const RenderPassDesc &desc ) override;
  void EndRenderPass() override;
  void SetPipeline( PipelineHandle pipeline ) override;
  void SetBindGroup( u32 set, BindGroupHandle group, std::span<const u32> dynamicOffsets ) override;
  void PushConstants( std::span<const std::byte> data, u32 offset ) override;
  void SetViewport( const Viewport &viewport ) override;
  void SetScissor( const Rect2D &scissor ) override;
  void SetVertexBuffers( u32 firstBinding, std::span<const BufferBinding> buffers ) override;
  void SetIndexBuffer( BufferBinding buffer, IndexType type ) override;
  void Draw( const DrawArgs &args ) override;
  void DrawIndexed( const DrawIndexedArgs &args ) override;
  void Dispatch( u32 groupsX, u32 groupsY, u32 groupsZ ) override;
  void CopyBuffer( BufferHandle src, BufferHandle dst, std::span<const BufferCopyRegion> regions ) override;
  void CopyBufferToTexture( BufferHandle src, TextureHandle dst,
                            std::span<const BufferTextureCopyRegion> regions ) override;
  void CopyTextureToBuffer( TextureHandle src, BufferHandle dst,
                            std::span<const BufferTextureCopyRegion> regions ) override;
  void BeginDebugLabel( std::string_view name, const ClearColor &color ) override;
  void EndDebugLabel() override;

  // Backend-internal -------------------------------------------------------
  void Reset( QueueType queue );
  [[nodiscard]] bool IsRecording() const noexcept { return m_recording; }
  [[nodiscard]] u32 ErrorCount() const noexcept { return m_errors; }
  [[nodiscard]] u32 Id() const noexcept { return m_id; }
  [[nodiscard]] NullDevice &GetDevice() const noexcept { return m_device; }

  // Called by NullDevice::Submit.
  [[nodiscard]] bool ValidateForSubmit();
  void MarkSubmitted() noexcept { m_recording = false; }
  [[nodiscard]] std::vector<Command> &Commands() noexcept { return m_commands; }
  [[nodiscard]] const std::unordered_map<u64, ResourceState> &FinalTextureStates() const noexcept
  {
    return m_textureStates;
  }
  [[nodiscard]] const std::unordered_map<u64, ResourceState> &FinalBufferStates() const noexcept
  {
    return m_bufferStates;
  }

private:
  bool Check( bool condition, std::string_view command, std::string_view message );
  bool CheckRecording( std::string_view command );
  [[nodiscard]] ResourceState CurrentState( TextureHandle texture, ResourceState global ) const;
  [[nodiscard]] ResourceState CurrentState( BufferHandle buffer, ResourceState global ) const;
  void ResetPassState();

  NullDevice &m_device;
  u32 m_id = 0;
  QueueType m_queue = QueueType::Graphics;
  bool m_recording = false;
  u32 m_errors = 0;

  // Pass state
  bool m_inPass = false;
  std::vector<Format> m_passColorFormats;
  Format m_passDepthFormat = Format::Undefined;
  u32 m_passSampleCount = 1;

  // Bound state
  PipelineHandle m_graphicsPipeline{};
  PipelineHandle m_computePipeline{};
  std::array<BindGroupHandle, Limits::MaxBindGroups> m_bindGroups{};
  bool m_indexBufferBound = false;
  u32 m_labelDepth = 0;

  // Local resource-state tracking (whole-resource granularity)
  std::unordered_map<u64, ResourceState> m_textureStates;
  std::unordered_map<u64, ResourceState> m_bufferStates;

  // Resources referenced by this list, re-checked for liveness at submit
  std::vector<BufferHandle> m_usedBuffers;
  std::vector<TextureHandle> m_usedTextures;
  std::vector<PipelineHandle> m_usedPipelines;
  std::vector<BindGroupHandle> m_usedBindGroups;

  std::vector<Command> m_commands;
};

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

class NullDevice final : public Device
{
public:
  explicit NullDevice( const DeviceDesc &desc );
  ~NullDevice() override;

  NullDevice( const NullDevice & ) = delete;
  NullDevice &operator=( const NullDevice & ) = delete;
  NullDevice( NullDevice && ) = delete;
  NullDevice &operator=( NullDevice && ) = delete;

  using Device::Submit;

  [[nodiscard]] Backend GetBackend() const noexcept override { return Backend::Null; }
  [[nodiscard]] const Capabilities &GetCapabilities() const noexcept override { return m_caps; }
  [[nodiscard]] DeviceStats GetStats() const override;

  [[nodiscard]] std::expected<BufferHandle, Error> CreateBuffer( const BufferDesc &desc,
                                                                 std::span<const std::byte> initialData ) override;
  [[nodiscard]] std::expected<TextureHandle, Error> CreateTexture( const TextureDesc &desc ) override;
  [[nodiscard]] std::expected<SamplerHandle, Error> CreateSampler( const SamplerDesc &desc ) override;
  [[nodiscard]] std::expected<ShaderHandle, Error> CreateShader( const ShaderDesc &desc ) override;
  [[nodiscard]] std::expected<BindGroupLayoutHandle, Error>
  CreateBindGroupLayout( const BindGroupLayoutDesc &desc ) override;
  [[nodiscard]] std::expected<BindGroupHandle, Error> CreateBindGroup( const BindGroupDesc &desc ) override;
  [[nodiscard]] std::expected<PipelineHandle, Error>
  CreateGraphicsPipeline( const GraphicsPipelineDesc &desc ) override;
  [[nodiscard]] std::expected<PipelineHandle, Error> CreateComputePipeline( const ComputePipelineDesc &desc ) override;

  void Destroy( BufferHandle handle ) override;
  void Destroy( TextureHandle handle ) override;
  void Destroy( SamplerHandle handle ) override;
  void Destroy( ShaderHandle handle ) override;
  void Destroy( BindGroupLayoutHandle handle ) override;
  void Destroy( BindGroupHandle handle ) override;
  void Destroy( PipelineHandle handle ) override;
  void Destroy( SwapchainHandle handle ) override;

  [[nodiscard]] std::expected<std::span<std::byte>, Error> MapBuffer( BufferHandle handle ) override;
  [[nodiscard]] std::expected<TextureDesc, Error> GetTextureDesc( TextureHandle handle ) const override;

  [[nodiscard]] std::expected<SwapchainHandle, Error> CreateSwapchain( const SwapchainDesc &desc ) override;
  [[nodiscard]] std::expected<void, Error> ResizeSwapchain( SwapchainHandle handle, Extent2D extent ) override;
  [[nodiscard]] std::expected<FrameContext, Error> BeginFrame( SwapchainHandle swapchain ) override;
  [[nodiscard]] std::expected<void, Error> EndFrame( SwapchainHandle swapchain ) override;

  [[nodiscard]] CommandList &BeginCommandList( QueueType queue ) override;
  [[nodiscard]] std::expected<SubmitTicket, Error> Submit( std::span<CommandList *const> lists,
                                                           const SubmitDesc &desc ) override;
  [[nodiscard]] bool IsComplete( SubmitTicket ticket ) const override;
  void WaitIdle() override;

  // Null-backend inspection (tests, tools) ------------------------------------
  // Every command of every successful submission, in submission order.
  [[nodiscard]] std::vector<Command> TakeSubmittedCommands();
  [[nodiscard]] std::expected<ResourceState, Error> GetResourceState( TextureHandle handle ) const;
  [[nodiscard]] std::expected<ResourceState, Error> GetResourceState( BufferHandle handle ) const;

  // Backend-internal: used by NullCommandList (callers hold no lock).
  void Report( MessageSeverity severity, std::string_view message );
  [[nodiscard]] std::recursive_mutex &Mutex() const noexcept { return m_mutex; }
  [[nodiscard]] const NullBuffer *FindBuffer( BufferHandle handle ) const { return m_buffers.Get( handle ); }
  [[nodiscard]] const NullTexture *FindTexture( TextureHandle handle ) const { return m_textures.Get( handle ); }
  [[nodiscard]] const NullPipeline *FindPipeline( PipelineHandle handle ) const { return m_pipelines.Get( handle ); }
  [[nodiscard]] const NullBindGroup *FindBindGroup( BindGroupHandle handle ) const
  {
    return m_bindGroups.Get( handle );
  }
  [[nodiscard]] const NullBindGroupLayout *FindBindGroupLayout( BindGroupLayoutHandle handle ) const
  {
    return m_bindGroupLayouts.Get( handle );
  }

private:
  template <typename H, typename T>
  void DestroyFrom( Detail::ResourcePool<H, T> &pool, H handle, std::string_view kind );
  void DrainDeletions();
  [[nodiscard]] std::expected<void, Error> CreateSwapchainImages( SwapchainHandle owner, NullSwapchain &swapchain );
  [[nodiscard]] u32 SwapchainImageCount() const;
  void ExecuteTransfers( const std::vector<Command> &commands );

  mutable std::recursive_mutex m_mutex;
  DeviceDesc m_desc;
  Capabilities m_caps;

  Detail::ResourcePool<BufferHandle, NullBuffer> m_buffers;
  Detail::ResourcePool<TextureHandle, NullTexture> m_textures;
  Detail::ResourcePool<SamplerHandle, NullSampler> m_samplers;
  Detail::ResourcePool<ShaderHandle, NullShader> m_shaders;
  Detail::ResourcePool<BindGroupLayoutHandle, NullBindGroupLayout> m_bindGroupLayouts;
  Detail::ResourcePool<BindGroupHandle, NullBindGroup> m_bindGroups;
  Detail::ResourcePool<PipelineHandle, NullPipeline> m_pipelines;
  Detail::ResourcePool<SwapchainHandle, NullSwapchain> m_swapchains;
  Detail::DeletionQueue<RetiredResource> m_deletionQueue;

  // Timeline: work "completes" when a frame slot is reused (simulating
  // framesInFlight frames of GPU latency) or on WaitIdle.
  u64 m_submitted = 0;
  u64 m_completed = 0;
  u64 m_frameNumber = 0;
  bool m_inFrame = false;
  SwapchainHandle m_frameSwapchain{};
  std::array<u64, Limits::MaxFramesInFlight> m_slotRetire{};

  std::vector<std::unique_ptr<NullCommandList>> m_commandLists;
  std::vector<Command> m_submittedCommands;

  u64 m_validationErrors = 0;
  u64 m_validationWarnings = 0;
};

[[nodiscard]] std::expected<std::unique_ptr<NullDevice>, Error> CreateNullDevice( const DeviceDesc &desc );

} // namespace XV::RHI::Null
