// Command recording: sync2 barriers, dynamic rendering, copies, debug labels.
//
// Usage rules mirror the Null backend (CommandList.hpp) so violations are
// reported identically, before they can reach the driver.
#include "VkDevice.hpp"

#include "VkBarriers.hpp"
#include "VkFormats.hpp"

#include "rhi/Validation.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <vector>

namespace XV::RHI::Vulkan
{

namespace
{

VkAttachmentLoadOp ToVk( LoadOp op ) noexcept
{
  switch ( op )
  {
  case LoadOp::Load: return VK_ATTACHMENT_LOAD_OP_LOAD;
  case LoadOp::Clear: return VK_ATTACHMENT_LOAD_OP_CLEAR;
  case LoadOp::DontCare: return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  }
  return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}

VkAttachmentStoreOp ToVk( StoreOp op ) noexcept
{
  return op == StoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
}

VkImageSubresourceRange ToVk( const SubresourceRange &range, Format format ) noexcept
{
  return { .aspectMask = AspectMask( format ),
           .baseMipLevel = range.baseMip,
           .levelCount = range.mipCount == SubresourceRange::Remaining ? VK_REMAINING_MIP_LEVELS : range.mipCount,
           .baseArrayLayer = range.baseLayer,
           .layerCount =
               range.layerCount == SubresourceRange::Remaining ? VK_REMAINING_ARRAY_LAYERS : range.layerCount };
}

VkBufferImageCopy ToVk( const BufferTextureCopyRegion &region, Format format ) noexcept
{
  // Buffer copies address exactly one aspect; depth/stencil formats copy depth.
  const VkImageAspectFlags aspect =
      IsDepthFormat( format ) ? VkImageAspectFlags{ VK_IMAGE_ASPECT_DEPTH_BIT } : AspectMask( format );
  return { .bufferOffset = region.bufferOffset,
           .bufferRowLength = region.bufferRowLength,
           .bufferImageHeight = 0,
           .imageSubresource = { .aspectMask = aspect,
                                 .mipLevel = region.mipLevel,
                                 .baseArrayLayer = region.baseArrayLayer,
                                 .layerCount = region.layerCount },
           .imageOffset = { 0, 0, 0 },
           .imageExtent = { region.extent.width, region.extent.height, region.extent.depth } };
}

// RHI convention: Y-up NDC (ADR-005). Vulkan's NDC is Y-down, so the backend
// flips with a negative-height viewport (core since Vulkan 1.1).
VkViewport ToVkViewport( const Viewport &v ) noexcept
{
  return {
    .x = v.x, .y = v.y + v.height, .width = v.width, .height = -v.height, .minDepth = v.minDepth, .maxDepth = v.maxDepth
  };
}

bool IsIntegerFormat( Format format ) noexcept
{
  switch ( format )
  {
  case Format::R16Uint:
  case Format::R32Uint:
  case Format::RG32Uint:
  case Format::RGBA32Uint: return true;
  default: return false;
  }
}

} // namespace

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------

std::expected<void, Error> VulkanCommandList::Begin( QueueType queue )
{
  m_queue = queue;
  m_recording = true;
  m_errors = 0;
  m_inPass = false;
  m_labelDepth = 0;
  m_passLabel = false;
  m_hostReadback = false;
  m_textureStates.clear();
  m_bufferStates.clear();
  m_usedBuffers.clear();
  m_usedTextures.clear();

  if ( m_cmd == VK_NULL_HANDLE )
  {
    m_errors = 1; // poisoned list (allocation failed): Submit will fail
    return std::unexpected( Error::OutOfMemory );
  }
  const VkDevice device = m_device.Native();
  if ( vkResetCommandPool( device, m_pool, 0 ) != VK_SUCCESS )
  {
    m_errors = 1;
    return std::unexpected( Error::OutOfMemory );
  }
  const VkCommandBufferBeginInfo info{ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
  if ( vkBeginCommandBuffer( m_cmd, &info ) != VK_SUCCESS )
  {
    m_errors = 1;
    return std::unexpected( Error::OutOfMemory );
  }
  return {};
}

VkResult VulkanCommandList::End() noexcept
{
  if ( m_cmd == VK_NULL_HANDLE )
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  // A list that failed validation is still ended cleanly (it is never
  // executed), so close any scope the application left open.
  if ( m_inPass )
  {
    vkCmdEndRendering( m_cmd );
    if ( m_passLabel )
      vkCmdEndDebugUtilsLabelEXT( m_cmd );
    m_inPass = false;
  }
  if ( m_device.HasDebugUtils() )
  {
    for ( ; m_labelDepth > 0; --m_labelDepth )
      vkCmdEndDebugUtilsLabelEXT( m_cmd );
  }
  if ( m_hostReadback )
  {
    // Make copy results available to the host domain (MapBuffer readers).
    const VkMemoryBarrier2 barrier{ .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                    .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                    .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT };
    const VkDependencyInfo dependency{ .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                       .memoryBarrierCount = 1,
                                       .pMemoryBarriers = &barrier };
    vkCmdPipelineBarrier2( m_cmd, &dependency );
  }
  return vkEndCommandBuffer( m_cmd );
}

void VulkanCommandList::Destroy( VkDevice device ) noexcept
{
  if ( m_pool != VK_NULL_HANDLE )
    vkDestroyCommandPool( device, m_pool, nullptr ); // frees m_cmd
  m_pool = VK_NULL_HANDLE;
  m_cmd = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------

bool VulkanCommandList::Check( bool condition, std::string_view command, std::string_view message )
{
  if ( !condition )
  {
    ++m_errors;
    m_device.Report( MessageSeverity::Error, std::format( "{}: {} (command list #{})", command, message, m_id ) );
  }
  return condition;
}

bool VulkanCommandList::CheckRecording( std::string_view command )
{
  if ( !m_recording )
  {
    m_device.Report( MessageSeverity::Error,
                     std::format( "{}: command list #{} is not recording (used after Submit?)", command, m_id ) );
    return false;
  }
  return m_cmd != VK_NULL_HANDLE; // poisoned lists ignore commands
}

void VulkanCommandList::Unimplemented( std::string_view command )
{
  if ( CheckRecording( command ) )
    Check( false, command, "not implemented in the Vulkan backend yet (pipelines land in M3, bind groups in M4)" );
}

ResourceState VulkanCommandList::CurrentState( TextureHandle texture, ResourceState global ) const
{
  const auto it = m_textureStates.find( texture.Pack() );
  return it != m_textureStates.end() ? it->second : global;
}

ResourceState VulkanCommandList::CurrentState( BufferHandle buffer, ResourceState global ) const
{
  const auto it = m_bufferStates.find( buffer.Pack() );
  return it != m_bufferStates.end() ? it->second : global;
}

// ---------------------------------------------------------------------------
// Synchronisation
// ---------------------------------------------------------------------------

void VulkanCommandList::Barrier( std::span<const BufferBarrier> buffers, std::span<const TextureBarrier> textures )
{
  constexpr std::string_view cmd = "Barrier";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  if ( !Check( !m_inPass, cmd, "barriers are not allowed inside a render pass" ) )
    return;

  std::vector<VkBufferMemoryBarrier2> bufferBarriers;
  bufferBarriers.reserve( buffers.size() );
  for ( const BufferBarrier &barrier : buffers )
  {
    const VulkanBuffer *buffer = m_device.FindBuffer( barrier.buffer );
    if ( !Check( buffer != nullptr, cmd, "invalid or destroyed buffer" ) )
      continue;
    m_usedBuffers.push_back( barrier.buffer );
    const std::optional<SyncScope> src = GetSourceScope( barrier.before, ResourceKind::Buffer );
    const std::optional<SyncScope> dst = GetDestinationScope( barrier.after, ResourceKind::Buffer );
    if ( !Check( src && dst, cmd,
                 std::format( "buffer '{}': invalid state transition {} -> {}", buffer->name,
                              Detail::ToString( barrier.before ), Detail::ToString( barrier.after ) ) ) )
      continue;
    Check( Detail::IsStateAllowed( barrier.after, buffer->desc.usage ), cmd,
           std::format( "buffer '{}' cannot enter state {} with its usage flags", buffer->name,
                        Detail::ToString( barrier.after ) ) );
    const ResourceState current = CurrentState( barrier.buffer, buffer->state );
    if ( barrier.before != ResourceState::Undefined && current != ResourceState::Common )
      Check( current == barrier.before, cmd,
             std::format( "buffer '{}': before={} but tracked state is {}", buffer->name,
                          Detail::ToString( barrier.before ), Detail::ToString( current ) ) );
    m_bufferStates[barrier.buffer.Pack()] = barrier.after;

    bufferBarriers.push_back( { .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
                                .srcStageMask = src->stages,
                                .srcAccessMask = src->access,
                                .dstStageMask = dst->stages,
                                .dstAccessMask = dst->access,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .buffer = buffer->buffer,
                                .offset = 0,
                                .size = VK_WHOLE_SIZE } );
  }

  std::vector<VkImageMemoryBarrier2> imageBarriers;
  imageBarriers.reserve( textures.size() );
  for ( const TextureBarrier &barrier : textures )
  {
    const VulkanTexture *texture = m_device.FindTexture( barrier.texture );
    if ( !Check( texture != nullptr, cmd, "invalid or destroyed texture" ) )
      continue;
    m_usedTextures.push_back( barrier.texture );
    const std::optional<SyncScope> src = GetSourceScope( barrier.before, ResourceKind::Texture );
    const std::optional<SyncScope> dst = GetDestinationScope( barrier.after, ResourceKind::Texture );
    if ( !Check( src && dst, cmd,
                 std::format( "texture '{}': invalid state transition {} -> {}", texture->name,
                              Detail::ToString( barrier.before ), Detail::ToString( barrier.after ) ) ) )
      continue;
    Check( Detail::IsStateAllowed( barrier.after, texture->desc.usage ), cmd,
           std::format( "texture '{}' cannot enter state {} with its usage flags", texture->name,
                        Detail::ToString( barrier.after ) ) );
    const bool wholeResource = barrier.range.baseMip == 0 && barrier.range.baseLayer == 0 &&
                               barrier.range.mipCount == SubresourceRange::Remaining &&
                               barrier.range.layerCount == SubresourceRange::Remaining;
    if ( wholeResource )
    {
      const ResourceState current = CurrentState( barrier.texture, texture->state );
      if ( barrier.before != ResourceState::Undefined )
        Check( current == barrier.before, cmd,
               std::format( "texture '{}': before={} but tracked state is {}", texture->name,
                            Detail::ToString( barrier.before ), Detail::ToString( current ) ) );
      m_textureStates[barrier.texture.Pack()] = barrier.after;
    }

    imageBarriers.push_back( { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = src->stages,
                               .srcAccessMask = src->access,
                               .dstStageMask = dst->stages,
                               .dstAccessMask = dst->access,
                               .oldLayout = src->layout,
                               .newLayout = dst->layout,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = texture->image,
                               .subresourceRange = ToVk( barrier.range, texture->desc.format ) } );
  }

  if ( bufferBarriers.empty() && imageBarriers.empty() )
    return;
  // One batched vkCmdPipelineBarrier2 per Barrier() call.
  const VkDependencyInfo dependency{ .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                     .bufferMemoryBarrierCount = static_cast<u32>( bufferBarriers.size() ),
                                     .pBufferMemoryBarriers = bufferBarriers.data(),
                                     .imageMemoryBarrierCount = static_cast<u32>( imageBarriers.size() ),
                                     .pImageMemoryBarriers = imageBarriers.data() };
  vkCmdPipelineBarrier2( m_cmd, &dependency );
}

// ---------------------------------------------------------------------------
// Render passes (dynamic rendering)
// ---------------------------------------------------------------------------

void VulkanCommandList::BeginRenderPass( const RenderPassDesc &desc )
{
  constexpr std::string_view cmd = "BeginRenderPass";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  bool ok = Check( !m_inPass, cmd, "render passes cannot be nested" );
  ok = Check( m_queue == QueueType::Graphics, cmd, "render passes require a graphics command list" ) && ok;
  ok = Check( !desc.colorAttachments.empty() || desc.depthStencil.has_value(), cmd,
              "a pass needs at least one attachment" ) &&
       ok;
  ok = Check( desc.colorAttachments.size() <= Limits::MaxColorAttachments, cmd, "too many colour attachments" ) && ok;
  if ( !ok )
    return;

  std::optional<Extent2D> extent;
  u32 sampleCount = 0;
  const auto checkExtent = [&]( const VulkanTexture &texture, u32 mip )
  {
    const Extent2D mipExtent{ std::max( 1u, texture.desc.extent.width >> mip ),
                              std::max( 1u, texture.desc.extent.height >> mip ) };
    if ( !extent )
      extent = mipExtent;
    ok = Check( *extent == mipExtent, cmd,
                std::format( "attachment '{}' extent differs from the pass", texture.name ) ) &&
         ok;
    if ( sampleCount == 0 )
      sampleCount = texture.desc.sampleCount;
    ok = Check( sampleCount == texture.desc.sampleCount, cmd,
                std::format( "attachment '{}' sample count differs from the pass", texture.name ) ) &&
         ok;
  };

  std::vector<VkRenderingAttachmentInfo> colors;
  colors.reserve( desc.colorAttachments.size() );
  for ( const ColorAttachment &attachment : desc.colorAttachments )
  {
    const VulkanTexture *texture = m_device.FindTexture( attachment.texture );
    if ( !Check( texture != nullptr, cmd, "invalid or destroyed colour attachment" ) )
    {
      ok = false;
      continue;
    }
    m_usedTextures.push_back( attachment.texture );
    ok = Check( HasAny( texture->desc.usage, TextureUsage::RenderTarget ), cmd,
                std::format( "'{}' lacks RenderTarget usage", texture->name ) ) &&
         ok;
    ok = Check( attachment.mipLevel < texture->desc.mipLevels && attachment.arrayLayer < texture->desc.arrayLayers, cmd,
                std::format( "'{}' mip/layer out of range", texture->name ) ) &&
         ok;
    ok = Check( CurrentState( attachment.texture, texture->state ) == ResourceState::RenderTarget, cmd,
                std::format( "'{}' must be in RenderTarget state (add a barrier)", texture->name ) ) &&
         ok;
    checkExtent( *texture, attachment.mipLevel );

    VkRenderingAttachmentInfo info{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                    .imageView = m_device.GetAttachmentView( attachment.texture, attachment.mipLevel,
                                                                             attachment.arrayLayer ),
                                    .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                                    .loadOp = ToVk( attachment.loadOp ),
                                    .storeOp = ToVk( attachment.storeOp ) };
    info.clearValue.color = { { attachment.clearColor[0], attachment.clearColor[1], attachment.clearColor[2],
                                attachment.clearColor[3] } };
    ok = Check( info.imageView != VK_NULL_HANDLE, cmd,
                std::format( "'{}' cannot be used as an attachment (3D or view creation failed)", texture->name ) ) &&
         ok;

    if ( attachment.resolveTarget.IsValid() )
    {
      const VulkanTexture *resolve = m_device.FindTexture( attachment.resolveTarget );
      if ( Check( resolve != nullptr, cmd, "invalid or destroyed resolve target" ) )
      {
        m_usedTextures.push_back( attachment.resolveTarget );
        ok = Check( texture->desc.sampleCount > 1 && resolve->desc.sampleCount == 1, cmd,
                    "resolve requires a multisampled attachment and a single-sampled target" ) &&
             ok;
        ok = Check( resolve->desc.format == texture->desc.format, cmd, "resolve target format must match" ) && ok;
        const ResourceState resolveState = CurrentState( attachment.resolveTarget, resolve->state );
        ok = Check( resolveState == ResourceState::ResolveDst || resolveState == ResourceState::RenderTarget, cmd,
                    std::format( "resolve target '{}' must be in ResolveDst or RenderTarget state", resolve->name ) ) &&
             ok;
        info.resolveMode =
            IsIntegerFormat( texture->desc.format ) ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_AVERAGE_BIT;
        info.resolveImageView = m_device.GetAttachmentView( attachment.resolveTarget, 0, 0 );
        info.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
      }
      else
        ok = false;
    }
    colors.push_back( info );
  }

  VkRenderingAttachmentInfo depth{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
  VkRenderingAttachmentInfo stencil{ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
  bool hasDepth = false;
  bool hasStencil = false;
  if ( desc.depthStencil )
  {
    const DepthStencilAttachment &attachment = *desc.depthStencil;
    const VulkanTexture *texture = m_device.FindTexture( attachment.texture );
    if ( Check( texture != nullptr, cmd, "invalid or destroyed depth attachment" ) )
    {
      m_usedTextures.push_back( attachment.texture );
      ok = Check( HasAny( texture->desc.usage, TextureUsage::DepthStencil ), cmd,
                  std::format( "'{}' lacks DepthStencil usage", texture->name ) ) &&
           ok;
      const ResourceState expected = attachment.readOnly ? ResourceState::DepthRead : ResourceState::DepthWrite;
      ok = Check( CurrentState( attachment.texture, texture->state ) == expected, cmd,
                  std::format( "depth attachment '{}' must be in {} state", texture->name,
                               Detail::ToString( expected ) ) ) &&
           ok;
      checkExtent( *texture, 0 );
      const FormatInfo info = GetFormatInfo( texture->desc.format );
      const VkImageView view = m_device.GetAttachmentView( attachment.texture, 0, 0 );
      const VkImageLayout layout =
          attachment.readOnly ? VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
      hasDepth = info.hasDepth;
      hasStencil = info.hasStencil;
      depth.imageView = view;
      depth.imageLayout = layout;
      depth.loadOp = ToVk( attachment.depthLoadOp );
      depth.storeOp = ToVk( attachment.depthStoreOp );
      depth.clearValue.depthStencil = { attachment.clearDepth, attachment.clearStencil };
      stencil.imageView = view;
      stencil.imageLayout = layout;
      stencil.loadOp = ToVk( attachment.stencilLoadOp );
      stencil.storeOp = ToVk( attachment.stencilStoreOp );
      stencil.clearValue.depthStencil = { attachment.clearDepth, attachment.clearStencil };
    }
    else
      ok = false;
  }

  const Extent2D passExtent = extent.value_or( Extent2D{} );
  const Rect2D area = desc.renderArea.value_or( Rect2D{ {}, passExtent } );
  if ( desc.renderArea )
    ok = Check( area.offset.x >= 0 && area.offset.y >= 0 &&
                    static_cast<u64>( area.offset.x ) + area.extent.width <= passExtent.width &&
                    static_cast<u64>( area.offset.y ) + area.extent.height <= passExtent.height,
                cmd, "renderArea exceeds the attachment extent" ) &&
         ok;
  if ( !ok )
    return; // nothing recorded; the list fails at Submit

  m_passLabel = m_device.HasDebugUtils() && !desc.debugName.empty();
  if ( m_passLabel )
  {
    const std::string name( desc.debugName );
    const VkDebugUtilsLabelEXT label{ .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
                                      .pLabelName = name.c_str(),
                                      .color = { 0.3f, 0.6f, 1.0f, 1.0f } };
    vkCmdBeginDebugUtilsLabelEXT( m_cmd, &label );
  }

  const VkRenderingInfo rendering{
    .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
    .renderArea = { { area.offset.x, area.offset.y }, { area.extent.width, area.extent.height } },
    .layerCount = 1,
    .colorAttachmentCount = static_cast<u32>( colors.size() ),
    .pColorAttachments = colors.data(),
    .pDepthAttachment = hasDepth ? &depth : nullptr,
    .pStencilAttachment = hasStencil ? &stencil : nullptr,
  };
  vkCmdBeginRendering( m_cmd, &rendering );
  m_inPass = true;

  // Default dynamic state: the full render area (documented RHI behaviour).
  const VkViewport viewport =
      ToVkViewport( { static_cast<f32>( area.offset.x ), static_cast<f32>( area.offset.y ),
                      static_cast<f32>( area.extent.width ), static_cast<f32>( area.extent.height ), 0.0f, 1.0f } );
  vkCmdSetViewport( m_cmd, 0, 1, &viewport );
  const VkRect2D scissor{ { area.offset.x, area.offset.y }, { area.extent.width, area.extent.height } };
  vkCmdSetScissor( m_cmd, 0, 1, &scissor );
}

void VulkanCommandList::EndRenderPass()
{
  constexpr std::string_view cmd = "EndRenderPass";
  if ( !CheckRecording( cmd ) )
    return;
  if ( !Check( m_inPass, cmd, "no render pass is active" ) )
    return;
  vkCmdEndRendering( m_cmd );
  if ( m_passLabel )
    vkCmdEndDebugUtilsLabelEXT( m_cmd );
  m_passLabel = false;
  m_inPass = false;
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

void VulkanCommandList::SetViewport( const Viewport &viewport )
{
  constexpr std::string_view cmd = "SetViewport";
  if ( !CheckRecording( cmd ) )
    return;
  bool ok = Check( m_inPass, cmd, "only valid inside a render pass" );
  ok = Check( viewport.width > 0.0f && viewport.height > 0.0f, cmd, "width and height must be positive" ) && ok;
  ok = Check( viewport.minDepth >= 0.0f && viewport.maxDepth <= 1.0f, cmd, "depth range must lie in [0, 1]" ) && ok;
  if ( !ok )
    return;
  const VkViewport vkViewport = ToVkViewport( viewport );
  vkCmdSetViewport( m_cmd, 0, 1, &vkViewport );
}

void VulkanCommandList::SetScissor( const Rect2D &scissor )
{
  constexpr std::string_view cmd = "SetScissor";
  if ( !CheckRecording( cmd ) )
    return;
  if ( !Check( m_inPass, cmd, "only valid inside a render pass" ) ||
       !Check( scissor.offset.x >= 0 && scissor.offset.y >= 0, cmd, "offset must be non-negative" ) )
    return;
  const VkRect2D rect{ { scissor.offset.x, scissor.offset.y }, { scissor.extent.width, scissor.extent.height } };
  vkCmdSetScissor( m_cmd, 0, 1, &rect );
}

void VulkanCommandList::SetPipeline( PipelineHandle )
{
  Unimplemented( "SetPipeline" );
}

void VulkanCommandList::SetBindGroup( u32, BindGroupHandle, std::span<const u32> )
{
  Unimplemented( "SetBindGroup" );
}

void VulkanCommandList::PushConstants( std::span<const std::byte>, u32 )
{
  Unimplemented( "PushConstants" );
}

void VulkanCommandList::SetVertexBuffers( u32, std::span<const BufferBinding> )
{
  Unimplemented( "SetVertexBuffers" );
}

void VulkanCommandList::SetIndexBuffer( BufferBinding, IndexType )
{
  Unimplemented( "SetIndexBuffer" );
}

void VulkanCommandList::Draw( const DrawArgs & )
{
  Unimplemented( "Draw" );
}

void VulkanCommandList::DrawIndexed( const DrawIndexedArgs & )
{
  Unimplemented( "DrawIndexed" );
}

void VulkanCommandList::Dispatch( u32, u32, u32 )
{
  Unimplemented( "Dispatch" );
}

// ---------------------------------------------------------------------------
// Transfers
// ---------------------------------------------------------------------------

void VulkanCommandList::CopyBuffer( BufferHandle srcHandle, BufferHandle dstHandle,
                                    std::span<const BufferCopyRegion> regions )
{
  constexpr std::string_view cmd = "CopyBuffer";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  bool ok = Check( !m_inPass, cmd, "copies are not allowed inside a render pass" );
  const VulkanBuffer *src = m_device.FindBuffer( srcHandle );
  const VulkanBuffer *dst = m_device.FindBuffer( dstHandle );
  if ( !Check( src != nullptr && dst != nullptr, cmd, "invalid or destroyed buffer" ) )
    return;
  m_usedBuffers.push_back( srcHandle );
  m_usedBuffers.push_back( dstHandle );
  ok = Check( HasAny( src->desc.usage, BufferUsage::CopySrc ), cmd,
              std::format( "'{}' lacks CopySrc usage", src->name ) ) &&
       ok;
  ok = Check( HasAny( dst->desc.usage, BufferUsage::CopyDst ), cmd,
              std::format( "'{}' lacks CopyDst usage", dst->name ) ) &&
       ok;
  std::vector<VkBufferCopy> copies;
  for ( const BufferCopyRegion &region : regions )
  {
    ok = Check( region.size > 0 && region.srcOffset + region.size <= src->desc.size &&
                    region.dstOffset + region.size <= dst->desc.size,
                cmd, "copy region out of bounds" ) &&
         ok;
    copies.push_back( { region.srcOffset, region.dstOffset, region.size } );
  }
  if ( ok && !copies.empty() )
  {
    vkCmdCopyBuffer( m_cmd, src->buffer, dst->buffer, static_cast<u32>( copies.size() ), copies.data() );
    m_hostReadback = m_hostReadback || IsHostVisible( dst->desc.memory );
  }
}

void VulkanCommandList::CopyBufferToTexture( BufferHandle srcHandle, TextureHandle dstHandle,
                                             std::span<const BufferTextureCopyRegion> regions )
{
  constexpr std::string_view cmd = "CopyBufferToTexture";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  bool ok = Check( !m_inPass, cmd, "copies are not allowed inside a render pass" );
  const VulkanBuffer *src = m_device.FindBuffer( srcHandle );
  const VulkanTexture *dst = m_device.FindTexture( dstHandle );
  if ( !Check( src != nullptr && dst != nullptr, cmd, "invalid or destroyed resource" ) )
    return;
  m_usedBuffers.push_back( srcHandle );
  m_usedTextures.push_back( dstHandle );
  ok = Check( HasAny( src->desc.usage, BufferUsage::CopySrc ), cmd,
              std::format( "'{}' lacks CopySrc usage", src->name ) ) &&
       ok;
  ok = Check( HasAny( dst->desc.usage, TextureUsage::CopyDst ), cmd,
              std::format( "'{}' lacks CopyDst usage", dst->name ) ) &&
       ok;
  ok = Check( CurrentState( dstHandle, dst->state ) == ResourceState::CopyDst, cmd,
              std::format( "'{}' must be in CopyDst state", dst->name ) ) &&
       ok;
  ok = Check( !regions.empty(), cmd, "no copy regions" ) && ok;
  std::vector<VkBufferImageCopy> copies;
  for ( const BufferTextureCopyRegion &region : regions )
  {
    if ( auto valid = Detail::ValidateBufferTextureCopy( src->desc, dst->desc, region ); !valid )
      ok = Check( false, cmd, std::format( "'{}': {}", dst->name, valid.error() ) ) && ok;
    copies.push_back( ToVk( region, dst->desc.format ) );
  }
  if ( ok )
    vkCmdCopyBufferToImage( m_cmd, src->buffer, dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            static_cast<u32>( copies.size() ), copies.data() );
}

void VulkanCommandList::CopyTextureToBuffer( TextureHandle srcHandle, BufferHandle dstHandle,
                                             std::span<const BufferTextureCopyRegion> regions )
{
  constexpr std::string_view cmd = "CopyTextureToBuffer";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  bool ok = Check( !m_inPass, cmd, "copies are not allowed inside a render pass" );
  const VulkanTexture *src = m_device.FindTexture( srcHandle );
  const VulkanBuffer *dst = m_device.FindBuffer( dstHandle );
  if ( !Check( src != nullptr && dst != nullptr, cmd, "invalid or destroyed resource" ) )
    return;
  m_usedTextures.push_back( srcHandle );
  m_usedBuffers.push_back( dstHandle );
  ok = Check( HasAny( src->desc.usage, TextureUsage::CopySrc ), cmd,
              std::format( "'{}' lacks CopySrc usage", src->name ) ) &&
       ok;
  ok = Check( HasAny( dst->desc.usage, BufferUsage::CopyDst ), cmd,
              std::format( "'{}' lacks CopyDst usage", dst->name ) ) &&
       ok;
  ok = Check( src->desc.sampleCount == 1, cmd, std::format( "'{}' is multisampled; resolve it first", src->name ) ) &&
       ok;
  ok = Check( CurrentState( srcHandle, src->state ) == ResourceState::CopySrc, cmd,
              std::format( "'{}' must be in CopySrc state", src->name ) ) &&
       ok;
  ok = Check( !regions.empty(), cmd, "no copy regions" ) && ok;
  std::vector<VkBufferImageCopy> copies;
  for ( const BufferTextureCopyRegion &region : regions )
  {
    if ( auto valid = Detail::ValidateBufferTextureCopy( dst->desc, src->desc, region ); !valid )
      ok = Check( false, cmd, std::format( "'{}': {}", src->name, valid.error() ) ) && ok;
    copies.push_back( ToVk( region, src->desc.format ) );
  }
  if ( ok )
  {
    vkCmdCopyImageToBuffer( m_cmd, src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->buffer,
                            static_cast<u32>( copies.size() ), copies.data() );
    m_hostReadback = m_hostReadback || IsHostVisible( dst->desc.memory );
  }
}

// ---------------------------------------------------------------------------
// Debug labels
// ---------------------------------------------------------------------------

void VulkanCommandList::BeginDebugLabel( std::string_view name, const ClearColor &color )
{
  if ( !CheckRecording( "BeginDebugLabel" ) )
    return;
  ++m_labelDepth;
  if ( m_device.HasDebugUtils() )
  {
    const std::string terminated( name );
    const VkDebugUtilsLabelEXT label{ .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
                                      .pLabelName = terminated.c_str(),
                                      .color = { color[0], color[1], color[2], color[3] } };
    vkCmdBeginDebugUtilsLabelEXT( m_cmd, &label );
  }
}

void VulkanCommandList::EndDebugLabel()
{
  constexpr std::string_view cmd = "EndDebugLabel";
  if ( !CheckRecording( cmd ) )
    return;
  if ( !Check( m_labelDepth > 0, cmd, "no debug label is open" ) )
    return;
  --m_labelDepth;
  if ( m_device.HasDebugUtils() )
    vkCmdEndDebugUtilsLabelEXT( m_cmd );
}

// ---------------------------------------------------------------------------
// Submission checks
// ---------------------------------------------------------------------------

bool VulkanCommandList::ValidateForSubmit()
{
  constexpr std::string_view cmd = "Submit";
  Check( !m_inPass, cmd, "command list has an unterminated render pass" );
  Check( m_labelDepth == 0, cmd, "command list has unbalanced debug labels" );
  for ( const BufferHandle handle : m_usedBuffers )
    Check( m_device.FindBuffer( handle ) != nullptr, cmd, "a referenced buffer was destroyed before submission" );
  for ( const TextureHandle handle : m_usedTextures )
    Check( m_device.FindTexture( handle ) != nullptr, cmd, "a referenced texture was destroyed before submission" );
  return m_errors == 0;
}

} // namespace XV::RHI::Vulkan
