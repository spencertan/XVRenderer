#pragma once

#include "VkCommon.hpp"
#include "VulkanFactory.hpp"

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

VK_DEFINE_HANDLE( VmaAllocator )
VK_DEFINE_HANDLE( VmaAllocation )

namespace vkb
{
struct Instance;
}

namespace XV::RHI::Vulkan
{

// ---------------------------------------------------------------------------
// Resource records (owned by the device's ResourcePools)
// ---------------------------------------------------------------------------

struct VulkanBuffer
{
  BufferDesc desc{}; // debugName cleared; see `name`
  std::string name;
  VkBuffer buffer = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr;
  std::byte *mapped = nullptr; // persistent mapping for host-visible memory
  ResourceState state = ResourceState::Common;
};

struct AttachmentView
{
  u32 mip = 0;
  u32 layer = 0;
  VkImageView view = VK_NULL_HANDLE;
};

struct VulkanTexture
{
  TextureDesc desc{};
  std::string name;
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr; // null for swapchain images
  VkImageView view = VK_NULL_HANDLE;  // all mips/layers
  std::vector<AttachmentView> attachmentViews;
  ResourceState state = ResourceState::Undefined;
  SwapchainHandle owner{}; // set for swapchain backbuffers
};

struct VulkanSampler
{
  std::string name;
  VkSampler sampler = VK_NULL_HANDLE;
};

struct VulkanSwapchain
{
  SwapchainDesc desc{}; // debugName cleared; extent is the requested extent
  std::string name;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat vkFormat = VK_FORMAT_UNDEFINED;
  VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
  Extent2D extent{}; // actual extent of the current images
  std::vector<TextureHandle> images;
  std::vector<VkSemaphore> renderFinished; // one per image (ADR-004)
  u32 currentImage = 0;
  bool needsRecreate = false;
};

using RetiredResource = std::variant<VulkanBuffer, VulkanTexture, VulkanSampler>;

class VulkanDevice;

// ---------------------------------------------------------------------------
// Command list
// ---------------------------------------------------------------------------

// Each list owns its command pool, so lists can be recorded on different
// threads concurrently. A list is recycled once its last submission retired.
class VulkanCommandList final : public CommandList
{
public:
  VulkanCommandList( VulkanDevice &device, u32 id, VkCommandPool pool, VkCommandBuffer cmd )
    : m_device( device ), m_id( id ), m_pool( pool ), m_cmd( cmd )
  {
  }
  ~VulkanCommandList() = default;

  VulkanCommandList( const VulkanCommandList & ) = delete;
  VulkanCommandList &operator=( const VulkanCommandList & ) = delete;
  VulkanCommandList( VulkanCommandList && ) = delete;
  VulkanCommandList &operator=( VulkanCommandList && ) = delete;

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
  [[nodiscard]] std::expected<void, Error> Begin( QueueType queue );
  void Destroy( VkDevice device ) noexcept;
  [[nodiscard]] bool IsRecording() const noexcept { return m_recording; }
  [[nodiscard]] u64 RetireValue() const noexcept { return m_retire; }
  [[nodiscard]] VkCommandBuffer Handle() const noexcept { return m_cmd; }
  [[nodiscard]] VulkanDevice &GetDevice() const noexcept { return m_device; }

  // Called by VulkanDevice::Submit with the device lock held.
  [[nodiscard]] bool ValidateForSubmit();
  [[nodiscard]] VkResult End() noexcept;
  void MarkSubmitted( u64 retire ) noexcept
  {
    m_recording = false;
    m_retire = retire;
  }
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
  void Unimplemented( std::string_view command );
  [[nodiscard]] ResourceState CurrentState( TextureHandle texture, ResourceState global ) const;
  [[nodiscard]] ResourceState CurrentState( BufferHandle buffer, ResourceState global ) const;

  VulkanDevice &m_device;
  u32 m_id = 0;
  VkCommandPool m_pool = VK_NULL_HANDLE;
  VkCommandBuffer m_cmd = VK_NULL_HANDLE;
  QueueType m_queue = QueueType::Graphics;
  bool m_recording = false;
  u64 m_retire = 0;
  u32 m_errors = 0;
  bool m_inPass = false;
  bool m_passLabel = false;    // pass debugName pushed as a debug label
  bool m_hostReadback = false; // a copy wrote a host-visible buffer
  u32 m_labelDepth = 0;

  // Local resource-state tracking (whole-resource granularity, like Null)
  std::unordered_map<u64, ResourceState> m_textureStates;
  std::unordered_map<u64, ResourceState> m_bufferStates;
  std::vector<BufferHandle> m_usedBuffers;
  std::vector<TextureHandle> m_usedTextures;
};

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

class VulkanDevice final : public Device
{
public:
  explicit VulkanDevice( const DeviceDesc &desc );
  ~VulkanDevice() override;

  VulkanDevice( const VulkanDevice & ) = delete;
  VulkanDevice &operator=( const VulkanDevice & ) = delete;
  VulkanDevice( VulkanDevice && ) = delete;
  VulkanDevice &operator=( VulkanDevice && ) = delete;

  // Creates instance, device, queues, allocator and timeline (VkContext.cpp).
  [[nodiscard]] std::expected<void, Error> Initialize();

  using Device::Submit;

  [[nodiscard]] Backend GetBackend() const noexcept override { return Backend::Vulkan; }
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

  // Backend-internal: used by VulkanCommandList -----------------------------
  void Report( MessageSeverity severity, std::string_view message );
  void ReportValidation( MessageSeverity severity, std::string_view message );
  [[nodiscard]] std::recursive_mutex &Mutex() const noexcept { return m_mutex; }
  [[nodiscard]] VkDevice Native() const noexcept { return m_device; }
  [[nodiscard]] bool HasDebugUtils() const noexcept { return m_debugUtils; }
  [[nodiscard]] const VulkanBuffer *FindBuffer( BufferHandle handle ) const { return m_buffers.Get( handle ); }
  [[nodiscard]] const VulkanTexture *FindTexture( TextureHandle handle ) const { return m_textures.Get( handle ); }
  // Returns a single-mip, single-layer 2D view for rendering (created lazily).
  [[nodiscard]] VkImageView GetAttachmentView( TextureHandle handle, u32 mip, u32 layer );
  void SetObjectName( VkObjectType type, u64 object, std::string_view name ) const;

private:
  // VkContext.cpp
  [[nodiscard]] std::expected<void, Error> CreateInstance();
  [[nodiscard]] std::expected<void, Error> SelectPhysicalDeviceAndCreateDevice();
  [[nodiscard]] std::expected<void, Error> CreateAllocatorAndSync();
  void FillCapabilities();
  void DestroyAll() noexcept;

  // VkResources.cpp
  void DestroyNative( RetiredResource &resource ) noexcept;
  void DestroyTextureViews( VulkanTexture &texture ) noexcept;
  [[nodiscard]] std::expected<void, Error> UploadInitialData( VulkanBuffer &buffer, std::span<const std::byte> data );
  [[nodiscard]] VkImageView CreateView( const VulkanTexture &texture, VkImageViewType type, u32 baseMip, u32 mipCount,
                                        u32 baseLayer, u32 layerCount ) const;
  template <typename H, typename T>
  void DestroyFrom( Detail::ResourcePool<H, T> &pool, H handle, std::string_view kind );

  // VkSwapchain.cpp
  [[nodiscard]] std::expected<void, Error> BuildSwapchain( SwapchainHandle handle, VulkanSwapchain &swapchain );
  void ReleaseSwapchainImages( VulkanSwapchain &swapchain ) noexcept;
  void DestroySwapchainNative( VulkanSwapchain &swapchain ) noexcept;
  [[nodiscard]] std::expected<VkSurfaceKHR, Error> CreateSurface( const SwapchainDesc &desc );

  // VkDevice.cpp
  [[nodiscard]] u64 QueryCompleted() const;
  [[nodiscard]] std::expected<void, Error> WaitForValue( u64 value );
  void DrainDeletions();
  void WaitIdleLocked();
  [[nodiscard]] std::expected<u64, Error> SubmitNative( std::span<const VkCommandBufferSubmitInfo> commandBuffers,
                                                        std::span<const VkSemaphoreSubmitInfo> waits,
                                                        VkSemaphore binarySignal );
  [[nodiscard]] Error HandleDeviceError( VkResult result, std::string_view what );

  mutable std::recursive_mutex m_mutex;
  DeviceDesc m_desc;
  Capabilities m_caps;

  // Native objects
  VkInstance m_instance = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
  VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_graphicsQueue = VK_NULL_HANDLE;
  u32 m_graphicsFamily = 0;
  VmaAllocator m_allocator = nullptr;
  VkSemaphore m_timeline = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties m_properties{};

  std::unique_ptr<vkb::Instance> m_vkbInstance;

  // Extension / feature availability
  bool m_debugUtils = false;
  bool m_memoryBudget = false;
  bool m_samplerAnisotropy = false;
  bool m_swapchainSupported = false;
  bool m_headlessSurface = false;
  bool m_deviceLost = false;

  Detail::ResourcePool<BufferHandle, VulkanBuffer> m_buffers;
  Detail::ResourcePool<TextureHandle, VulkanTexture> m_textures;
  Detail::ResourcePool<SamplerHandle, VulkanSampler> m_samplers;
  Detail::ResourcePool<SwapchainHandle, VulkanSwapchain> m_swapchains;
  Detail::DeletionQueue<RetiredResource> m_deletionQueue;

  // Graphics timeline (ADR-004): every submission signals ++m_submitted.
  u64 m_submitted = 0;
  u64 m_completed = 0;

  struct FrameSlot
  {
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    u64 retire = 0;
  };
  std::array<FrameSlot, Limits::MaxFramesInFlight> m_frames{};
  u64 m_frameNumber = 0;
  bool m_inFrame = false;
  SwapchainHandle m_frameSwapchain{};
  VkSemaphore m_pendingAcquire = VK_NULL_HANDLE; // consumed by the frame's first submission

  std::vector<std::unique_ptr<VulkanCommandList>> m_commandLists;

  u64 m_validationErrors = 0;
  u64 m_validationWarnings = 0;
};

} // namespace XV::RHI::Vulkan
