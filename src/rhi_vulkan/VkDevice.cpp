// Frames, submission, timeline and deferred deletion (ADR-004).
#include "VkDevice.hpp"

#include "VkBarriers.hpp"

#include "rhi/Validation.hpp"

#include <VkBootstrap.h>
#include <vk_mem_alloc.h>

#include <algorithm>
#include <cstdio>
#include <format>
#include <utility>

namespace XV::RHI::Vulkan
{

namespace
{

constexpr std::string_view SeverityName( MessageSeverity severity ) noexcept
{
  switch ( severity )
  {
  case MessageSeverity::Info: return "info";
  case MessageSeverity::Warning: return "warning";
  case MessageSeverity::Error: return "error";
  }
  return "?";
}

} // namespace

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------

VulkanDevice::VulkanDevice( const DeviceDesc &desc ) : m_desc( desc )
{
  m_desc.backend = Backend::Vulkan;
  m_caps.backend = Backend::Vulkan;
  m_caps.framesInFlight = desc.framesInFlight;
}

VulkanDevice::~VulkanDevice()
{
  if ( m_device != VK_NULL_HANDLE )
  {
    WaitIdle();
    const DeviceStats stats = GetStats();
    if ( stats.LiveObjects() != 0 )
    {
      Report( MessageSeverity::Warning,
              std::format( "Device destroyed with {} live object(s): {} buffers, {} textures, {} samplers, "
                           "{} swapchains",
                           stats.LiveObjects(), stats.liveBuffers, stats.liveTextures, stats.liveSamplers,
                           stats.liveSwapchains ) );
    }

    // Free leaked objects so the allocator and device are destroyed cleanly.
    std::scoped_lock lock( m_mutex );
    m_swapchains.ForEach( [this]( SwapchainHandle, VulkanSwapchain &swapchain )
                          { DestroySwapchainNative( swapchain ); } );
    m_textures.ForEach(
        [this]( TextureHandle, VulkanTexture &texture )
        {
          RetiredResource retired{ std::move( texture ) };
          DestroyNative( retired );
        } );
    m_buffers.ForEach(
        [this]( BufferHandle, VulkanBuffer &buffer )
        {
          RetiredResource retired{ std::move( buffer ) };
          DestroyNative( retired );
        } );
    m_samplers.ForEach(
        [this]( SamplerHandle, VulkanSampler &sampler )
        {
          RetiredResource retired{ std::move( sampler ) };
          DestroyNative( retired );
        } );
  }
  DestroyAll();
}

void VulkanDevice::Report( MessageSeverity severity, std::string_view message )
{
  {
    std::scoped_lock lock( m_mutex );
    if ( severity == MessageSeverity::Error )
      ++m_validationErrors;
    else if ( severity == MessageSeverity::Warning )
      ++m_validationWarnings;
  }

  if ( m_desc.messageCallback )
    m_desc.messageCallback( severity, message );
  else if ( severity != MessageSeverity::Info )
    std::fprintf( stderr, "[XV RHI Vulkan] %.*s: %.*s\n", static_cast<int>( SeverityName( severity ).size() ),
                  SeverityName( severity ).data(), static_cast<int>( message.size() ), message.data() );
}

void VulkanDevice::ReportValidation( MessageSeverity severity, std::string_view message )
{
  // Validation-layer messages share the RHI counters: the M2 gate requires 0.
  Report( severity, message );
}

DeviceStats VulkanDevice::GetStats() const
{
  std::scoped_lock lock( m_mutex );
  u32 swapchainImages = 0;
  auto &swapchains = const_cast<Detail::ResourcePool<SwapchainHandle, VulkanSwapchain> &>( m_swapchains );
  swapchains.ForEach( [&]( SwapchainHandle, VulkanSwapchain &swapchain )
                      { swapchainImages += static_cast<u32>( swapchain.images.size() ); } );

  DeviceStats stats;
  stats.liveBuffers = m_buffers.LiveCount();
  stats.liveTextures = m_textures.LiveCount() - swapchainImages;
  stats.liveSamplers = m_samplers.LiveCount();
  stats.liveSwapchains = m_swapchains.LiveCount();
  stats.pendingDeletions = m_deletionQueue.Size();
  stats.submittedTicket = m_submitted;
  stats.completedTicket = m_completed;
  stats.validationErrors = m_validationErrors;
  stats.validationWarnings = m_validationWarnings;
  return stats;
}

void VulkanDevice::SetObjectName( VkObjectType type, u64 object, std::string_view name ) const
{
  if ( !m_debugUtils || name.empty() || object == 0 || vkSetDebugUtilsObjectNameEXT == nullptr )
    return;
  const std::string terminated( name );
  const VkDebugUtilsObjectNameInfoEXT info{ .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT,
                                            .objectType = type,
                                            .objectHandle = object,
                                            .pObjectName = terminated.c_str() };
  vkSetDebugUtilsObjectNameEXT( m_device, &info );
}

Error VulkanDevice::HandleDeviceError( VkResult result, std::string_view what )
{
  if ( result == VK_ERROR_DEVICE_LOST && !m_deviceLost )
  {
    m_deviceLost = true;
    Report( MessageSeverity::Error, std::format( "{}: VK_ERROR_DEVICE_LOST; the device must be recreated", what ) );
  }
  else if ( result != VK_ERROR_DEVICE_LOST )
  {
    Report( MessageSeverity::Error, std::format( "{}: {}", what, ToString( result ) ) );
  }
  return ToError( result );
}

// ---------------------------------------------------------------------------
// Timeline
// ---------------------------------------------------------------------------

u64 VulkanDevice::QueryCompleted() const
{
  u64 value = 0;
  if ( m_deviceLost || vkGetSemaphoreCounterValue( m_device, m_timeline, &value ) != VK_SUCCESS )
    return m_completed;
  return value;
}

std::expected<void, Error> VulkanDevice::WaitForValue( u64 value )
{
  if ( value <= m_completed )
    return {};
  if ( m_deviceLost )
    return std::unexpected( Error::DeviceLost );
  const VkSemaphoreWaitInfo wait{
    .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &m_timeline, .pValues = &value
  };
  if ( const VkResult result = vkWaitSemaphores( m_device, &wait, u64_max ); result != VK_SUCCESS )
    return std::unexpected( HandleDeviceError( result, "vkWaitSemaphores" ) );
  m_completed = std::max( m_completed, QueryCompleted() );
  return {};
}

void VulkanDevice::DrainDeletions()
{
  m_completed = std::max( m_completed, QueryCompleted() );
  m_deletionQueue.Drain( m_completed, [this]( RetiredResource &resource ) { DestroyNative( resource ); } );
}

void VulkanDevice::WaitIdleLocked()
{
  if ( m_device == VK_NULL_HANDLE )
    return;
  // Device-wide idle also retires the semaphore waits of pending presents,
  // which the timeline cannot observe.
  if ( const VkResult result = vkDeviceWaitIdle( m_device ); result != VK_SUCCESS )
    (void)HandleDeviceError( result, "vkDeviceWaitIdle" );
  m_completed = m_deviceLost ? m_submitted : std::max( m_completed, QueryCompleted() );
  m_deletionQueue.Drain( m_completed, [this]( RetiredResource &resource ) { DestroyNative( resource ); } );
}

void VulkanDevice::WaitIdle()
{
  std::scoped_lock lock( m_mutex );
  WaitIdleLocked();
}

bool VulkanDevice::IsComplete( SubmitTicket ticket ) const
{
  std::scoped_lock lock( m_mutex );
  return ticket.value <= std::max( m_completed, QueryCompleted() );
}

std::expected<u64, Error> VulkanDevice::SubmitNative( std::span<const VkCommandBufferSubmitInfo> commandBuffers,
                                                      std::span<const VkSemaphoreSubmitInfo> waits,
                                                      VkSemaphore binarySignal )
{
  if ( m_deviceLost )
    return std::unexpected( Error::DeviceLost );

  const u64 value = m_submitted + 1;
  std::array<VkSemaphoreSubmitInfo, 2> signals{};
  signals[0] = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                 .semaphore = m_timeline,
                 .value = value,
                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT };
  u32 signalCount = 1;
  if ( binarySignal != VK_NULL_HANDLE )
  {
    signals[1] = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                   .semaphore = binarySignal,
                   .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT };
    signalCount = 2;
  }

  const VkSubmitInfo2 submit{ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                              .waitSemaphoreInfoCount = static_cast<u32>( waits.size() ),
                              .pWaitSemaphoreInfos = waits.data(),
                              .commandBufferInfoCount = static_cast<u32>( commandBuffers.size() ),
                              .pCommandBufferInfos = commandBuffers.data(),
                              .signalSemaphoreInfoCount = signalCount,
                              .pSignalSemaphoreInfos = signals.data() };
  if ( const VkResult result = vkQueueSubmit2( m_graphicsQueue, 1, &submit, VK_NULL_HANDLE ); result != VK_SUCCESS )
    return std::unexpected( HandleDeviceError( result, "vkQueueSubmit2" ) );
  m_submitted = value;
  return value;
}

// ---------------------------------------------------------------------------
// Command lists & submission
// ---------------------------------------------------------------------------

CommandList &VulkanDevice::BeginCommandList( QueueType queue )
{
  std::scoped_lock lock( m_mutex );
  m_completed = std::max( m_completed, QueryCompleted() );

  VulkanCommandList *list = nullptr;
  for ( auto &candidate : m_commandLists )
  {
    if ( !candidate->IsRecording() && candidate->RetireValue() <= m_completed )
    {
      list = candidate.get();
      break;
    }
  }

  if ( list == nullptr )
  {
    // One pool per list: lists may be recorded concurrently on different threads.
    const VkCommandPoolCreateInfo poolInfo{ .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
                                            .queueFamilyIndex = m_graphicsFamily };
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult result = vkCreateCommandPool( m_device, &poolInfo, nullptr, &pool );
    if ( result == VK_SUCCESS )
    {
      const VkCommandBufferAllocateInfo allocInfo{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                   .commandPool = pool,
                                                   .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                   .commandBufferCount = 1 };
      result = vkAllocateCommandBuffers( m_device, &allocInfo, &cmd );
    }
    if ( result != VK_SUCCESS )
    {
      // The list is handed out "poisoned": every command is ignored and Submit fails.
      (void)HandleDeviceError( result, "BeginCommandList: command pool allocation" );
      if ( pool != VK_NULL_HANDLE )
        vkDestroyCommandPool( m_device, pool, nullptr );
      pool = VK_NULL_HANDLE;
      cmd = VK_NULL_HANDLE;
    }
    const u32 id = static_cast<u32>( m_commandLists.size() );
    m_commandLists.push_back( std::make_unique<VulkanCommandList>( *this, id, pool, cmd ) );
    list = m_commandLists.back().get();
    SetObjectName( VK_OBJECT_TYPE_COMMAND_BUFFER, reinterpret_cast<u64>( cmd ),
                   std::format( "XV CommandList #{}", id ) );
  }

  if ( auto begun = list->Begin( queue ); !begun )
    (void)HandleDeviceError( VK_ERROR_OUT_OF_HOST_MEMORY, "vkBeginCommandBuffer" );
  return *list;
}

std::expected<SubmitTicket, Error> VulkanDevice::Submit( std::span<CommandList *const> lists, const SubmitDesc &desc )
{
  std::scoped_lock lock( m_mutex );

  std::vector<VulkanCommandList *> vkLists;
  vkLists.reserve( lists.size() );
  bool valid = true;
  for ( CommandList *list : lists )
  {
    auto *vkList = dynamic_cast<VulkanCommandList *>( list );
    if ( vkList == nullptr || &vkList->GetDevice() != this )
    {
      Report( MessageSeverity::Error, "Submit: command list does not belong to this device" );
      return std::unexpected( Error::InvalidArgument );
    }
    if ( !vkList->IsRecording() )
    {
      Report( MessageSeverity::Error, "Submit: command list was already submitted" );
      return std::unexpected( Error::InvalidUsage );
    }
    if ( std::ranges::find( vkLists, vkList ) != vkLists.end() )
    {
      Report( MessageSeverity::Error, "Submit: the same command list appears twice" );
      return std::unexpected( Error::InvalidArgument );
    }
    valid = vkList->ValidateForSubmit() && valid;
    vkLists.push_back( vkList );
  }

  std::vector<VkSemaphoreSubmitInfo> waits;
  for ( const SubmitTicket &wait : desc.waits )
  {
    if ( wait.value > m_submitted )
    {
      Report( MessageSeverity::Error, "Submit: waits on a ticket that has not been submitted (deadlock)" );
      valid = false;
    }
    else if ( wait.value > m_completed )
    {
      // M2: every queue type executes on the graphics queue (one timeline).
      waits.push_back( { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                         .semaphore = m_timeline,
                         .value = wait.value,
                         .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT } );
    }
  }

  std::vector<VkCommandBufferSubmitInfo> buffers;
  for ( VulkanCommandList *list : vkLists )
  {
    const VkResult ended = list->End();
    if ( ended != VK_SUCCESS )
    {
      (void)HandleDeviceError( ended, "vkEndCommandBuffer" );
      valid = false;
    }
    buffers.push_back( { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = list->Handle() } );
  }

  if ( !valid )
  {
    for ( VulkanCommandList *list : vkLists )
      list->MarkSubmitted( m_submitted ); // consumed: a failed submission does not execute
    return std::unexpected( Error::InvalidUsage );
  }

  // The frame's first submission waits for the acquired backbuffer.
  if ( m_pendingAcquire != VK_NULL_HANDLE )
  {
    waits.push_back( { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                       .semaphore = m_pendingAcquire,
                       .stageMask = AcquireWaitStages } );
  }

  auto ticket = SubmitNative( buffers, waits, VK_NULL_HANDLE );
  if ( !ticket )
  {
    for ( VulkanCommandList *list : vkLists )
      list->MarkSubmitted( m_submitted );
    return std::unexpected( ticket.error() );
  }
  m_pendingAcquire = VK_NULL_HANDLE;

  for ( VulkanCommandList *list : vkLists )
  {
    for ( const auto &[packed, state] : list->FinalTextureStates() )
    {
      if ( VulkanTexture *texture = m_textures.Get( TextureHandle::Unpack( packed ) ) )
        texture->state = state;
    }
    for ( const auto &[packed, state] : list->FinalBufferStates() )
    {
      if ( VulkanBuffer *buffer = m_buffers.Get( BufferHandle::Unpack( packed ) ) )
        buffer->state = state;
    }
    list->MarkSubmitted( *ticket );
  }
  return SubmitTicket{ QueueType::Graphics, *ticket };
}

// ---------------------------------------------------------------------------
// Frames
// ---------------------------------------------------------------------------

std::expected<FrameContext, Error> VulkanDevice::BeginFrame( SwapchainHandle swapchainHandle )
{
  std::scoped_lock lock( m_mutex );
  if ( m_inFrame )
  {
    Report( MessageSeverity::Error, "BeginFrame: previous frame was not ended with EndFrame" );
    return std::unexpected( Error::InvalidUsage );
  }
  if ( m_deviceLost )
    return std::unexpected( Error::DeviceLost );

  VulkanSwapchain *swapchain = nullptr;
  if ( swapchainHandle.IsValid() )
  {
    swapchain = m_swapchains.Get( swapchainHandle );
    if ( swapchain == nullptr )
    {
      Report( MessageSeverity::Error, "BeginFrame: invalid or destroyed swapchain" );
      return std::unexpected( Error::InvalidHandle );
    }
  }

  const u32 slot = static_cast<u32>( m_frameNumber % m_desc.framesInFlight );
  if ( auto waited = WaitForValue( m_frames[slot].retire ); !waited )
    return std::unexpected( waited.error() );
  DrainDeletions();

  FrameContext frame;
  frame.frameNumber = m_frameNumber;
  frame.frameSlot = slot;
  frame.status = FrameStatus::Ready;

  if ( swapchain != nullptr )
  {
    u32 imageIndex = 0;
    for ( int attempt = 0;; ++attempt )
    {
      if ( swapchain->needsRecreate || swapchain->swapchain == VK_NULL_HANDLE )
      {
        if ( auto rebuilt = BuildSwapchain( swapchainHandle, *swapchain ); !rebuilt )
          return std::unexpected( rebuilt.error() );
        if ( swapchain->swapchain == VK_NULL_HANDLE ) // zero-sized (minimised)
        {
          frame.status = FrameStatus::Skipped;
          return frame;
        }
      }

      const VkResult result = vkAcquireNextImageKHR( m_device, swapchain->swapchain, u64_max,
                                                     m_frames[slot].imageAvailable, VK_NULL_HANDLE, &imageIndex );
      if ( result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR )
      {
        swapchain->needsRecreate = result == VK_SUBOPTIMAL_KHR; // present this image, rebuild next frame
        break;
      }
      if ( result == VK_ERROR_OUT_OF_DATE_KHR && attempt == 0 )
      {
        swapchain->needsRecreate = true;
        continue;
      }
      if ( result == VK_ERROR_OUT_OF_DATE_KHR )
      {
        frame.status = FrameStatus::Skipped;
        return frame;
      }
      return std::unexpected( HandleDeviceError( result, "vkAcquireNextImageKHR" ) );
    }

    swapchain->currentImage = imageIndex;
    m_pendingAcquire = m_frames[slot].imageAvailable;
    frame.backbuffer = swapchain->images[imageIndex];
    frame.extent = swapchain->extent;
    // The image keeps its tracked state across acquires (Undefined before its
    // first use, Present afterwards), exactly like the Null backend.
  }

  m_inFrame = true;
  m_frameSwapchain = swapchainHandle;
  return frame;
}

std::expected<void, Error> VulkanDevice::EndFrame( SwapchainHandle swapchainHandle )
{
  std::scoped_lock lock( m_mutex );
  if ( !m_inFrame )
  {
    Report( MessageSeverity::Error, "EndFrame: called without a matching BeginFrame" );
    return std::unexpected( Error::InvalidUsage );
  }
  if ( swapchainHandle != m_frameSwapchain )
  {
    Report( MessageSeverity::Error, "EndFrame: swapchain differs from the one passed to BeginFrame" );
    return std::unexpected( Error::InvalidUsage );
  }

  std::expected<void, Error> result{};
  const u32 slot = static_cast<u32>( m_frameNumber % m_desc.framesInFlight );
  VulkanSwapchain *swapchain = swapchainHandle.IsValid() ? m_swapchains.Get( swapchainHandle ) : nullptr;

  if ( swapchainHandle.IsValid() && swapchain == nullptr )
  {
    Report( MessageSeverity::Error, "EndFrame: swapchain was destroyed during the frame" );
    result = std::unexpected( Error::InvalidHandle );
  }
  else if ( swapchain != nullptr )
  {
    const VulkanTexture *image = m_textures.Get( swapchain->images[swapchain->currentImage] );
    if ( image == nullptr || image->state != ResourceState::Present )
    {
      Report( MessageSeverity::Error,
              std::format( "EndFrame: backbuffer '{}' is in state {} but must be Present (add a barrier)",
                           image != nullptr ? image->name : std::string( "?" ),
                           Detail::ToString( image != nullptr ? image->state : ResourceState::Undefined ) ) );
      result = std::unexpected( Error::InvalidUsage );
      // The image cannot be presented in the wrong layout; rebuilding the
      // swapchain at the next BeginFrame releases it.
      swapchain->needsRecreate = true;
    }
    else
    {
      // A trailing submission signals the present semaphore after all of the
      // frame's work (signal scopes cover every earlier submission).
      std::vector<VkSemaphoreSubmitInfo> waits;
      if ( m_pendingAcquire != VK_NULL_HANDLE )
        waits.push_back( { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                           .semaphore = m_pendingAcquire,
                           .stageMask = AcquireWaitStages } );
      const VkSemaphore renderFinished = swapchain->renderFinished[swapchain->currentImage];
      auto signalled = SubmitNative( {}, waits, renderFinished );
      if ( !signalled )
        result = std::unexpected( signalled.error() );
      else
      {
        m_pendingAcquire = VK_NULL_HANDLE;
        const VkPresentInfoKHR present{ .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                        .waitSemaphoreCount = 1,
                                        .pWaitSemaphores = &renderFinished,
                                        .swapchainCount = 1,
                                        .pSwapchains = &swapchain->swapchain,
                                        .pImageIndices = &swapchain->currentImage };
        const VkResult presented = vkQueuePresentKHR( m_graphicsQueue, &present );
        if ( presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR )
          swapchain->needsRecreate = true;
        else if ( presented != VK_SUCCESS )
          result = std::unexpected( HandleDeviceError( presented, "vkQueuePresentKHR" ) );
      }
    }
  }

  // An acquire that no submission waited on must still be consumed before the
  // semaphore is reused.
  if ( m_pendingAcquire != VK_NULL_HANDLE )
  {
    const VkSemaphoreSubmitInfo wait{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                      .semaphore = m_pendingAcquire,
                                      .stageMask = AcquireWaitStages };
    (void)SubmitNative( {}, std::span{ &wait, 1 }, VK_NULL_HANDLE );
    m_pendingAcquire = VK_NULL_HANDLE;
  }

  m_frames[slot].retire = m_submitted;
  ++m_frameNumber;
  m_inFrame = false;
  m_frameSwapchain = {};
  return result;
}

} // namespace XV::RHI::Vulkan
