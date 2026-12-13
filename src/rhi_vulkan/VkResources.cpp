// Buffers, textures, samplers and their deferred destruction (ADR-004).
#include "VkDevice.hpp"

#include "VkFormats.hpp"

#include "rhi/Validation.hpp"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <cstring>
#include <format>

namespace XV::RHI::Vulkan
{

namespace
{

VkBufferUsageFlags ToVkBufferUsage( BufferUsage usage ) noexcept
{
  VkBufferUsageFlags flags = 0;
  if ( HasAny( usage, BufferUsage::Vertex ) )
    flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
  if ( HasAny( usage, BufferUsage::Index ) )
    flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  if ( HasAny( usage, BufferUsage::Uniform ) )
    flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  if ( HasAny( usage, BufferUsage::Storage ) )
    flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  if ( HasAny( usage, BufferUsage::Indirect ) )
    flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
  if ( HasAny( usage, BufferUsage::CopySrc ) )
    flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if ( HasAny( usage, BufferUsage::CopyDst ) )
    flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  return flags;
}

VkImageUsageFlags ToVkImageUsage( TextureUsage usage ) noexcept
{
  VkImageUsageFlags flags = 0;
  if ( HasAny( usage, TextureUsage::Sampled ) )
    flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
  if ( HasAny( usage, TextureUsage::Storage ) )
    flags |= VK_IMAGE_USAGE_STORAGE_BIT;
  if ( HasAny( usage, TextureUsage::RenderTarget ) )
    flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if ( HasAny( usage, TextureUsage::DepthStencil ) )
    flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  if ( HasAny( usage, TextureUsage::CopySrc ) )
    flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if ( HasAny( usage, TextureUsage::CopyDst ) )
    flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  return flags;
}

// ADR-004 memory classes. Host-visible classes always require HOST_COHERENT,
// so MapBuffer needs no explicit flush/invalidate (an RHI guarantee).
VmaAllocationCreateInfo ToAllocationInfo( MemoryUsage memory ) noexcept
{
  VmaAllocationCreateInfo info{};
  switch ( memory )
  {
  case MemoryUsage::GpuOnly: info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE; break;
  case MemoryUsage::Upload:
    info.usage = VMA_MEMORY_USAGE_AUTO;
    info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    info.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    break;
  case MemoryUsage::Readback:
    info.usage = VMA_MEMORY_USAGE_AUTO;
    info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    info.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    info.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    break;
  case MemoryUsage::Dynamic:
    info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    info.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    break;
  }
  return info;
}

VkFilter ToVk( Filter filter ) noexcept
{
  return filter == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

VkSamplerAddressMode ToVk( AddressMode mode ) noexcept
{
  switch ( mode )
  {
  case AddressMode::Repeat: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
  case AddressMode::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
  case AddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  case AddressMode::ClampToBorder: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
  }
  return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

VkCompareOp ToVk( CompareOp op ) noexcept
{
  switch ( op )
  {
  case CompareOp::Never: return VK_COMPARE_OP_NEVER;
  case CompareOp::Less: return VK_COMPARE_OP_LESS;
  case CompareOp::Equal: return VK_COMPARE_OP_EQUAL;
  case CompareOp::LessOrEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
  case CompareOp::Greater: return VK_COMPARE_OP_GREATER;
  case CompareOp::NotEqual: return VK_COMPARE_OP_NOT_EQUAL;
  case CompareOp::GreaterOrEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
  case CompareOp::Always: return VK_COMPARE_OP_ALWAYS;
  }
  return VK_COMPARE_OP_ALWAYS;
}

VkBorderColor ToVk( BorderColor color ) noexcept
{
  switch ( color )
  {
  case BorderColor::TransparentBlack: return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
  case BorderColor::OpaqueBlack: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
  case BorderColor::OpaqueWhite: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
  }
  return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}

VkImageViewType DefaultViewType( const TextureDesc &desc ) noexcept
{
  switch ( desc.dimension )
  {
  case TextureDimension::Texture2D: return desc.arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
  case TextureDimension::Texture2DArray: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  case TextureDimension::TextureCube:
    return desc.arrayLayers > 6 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
  case TextureDimension::Texture3D: return VK_IMAGE_VIEW_TYPE_3D;
  }
  return VK_IMAGE_VIEW_TYPE_2D;
}

constexpr VkImageUsageFlags ViewableUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

} // namespace

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

std::expected<BufferHandle, Error> VulkanDevice::CreateBuffer( const BufferDesc &desc,
                                                               std::span<const std::byte> initialData )
{
  if ( auto valid = Detail::ValidateBufferDesc( desc, initialData.size() ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  const bool staged = !initialData.empty() && !IsHostVisible( desc.memory );
  VkBufferUsageFlags usage = ToVkBufferUsage( desc.usage );
  if ( staged )
    usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;

  const VkBufferCreateInfo info{ .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                 .size = desc.size,
                                 .usage = usage,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
  const VmaAllocationCreateInfo allocInfo = ToAllocationInfo( desc.memory );

  VulkanBuffer buffer;
  buffer.desc = desc;
  buffer.desc.debugName = {};
  buffer.name = std::string( desc.debugName );
  buffer.state = ResourceState::Common;

  std::scoped_lock lock( m_mutex );
  VmaAllocationInfo allocated{};
  if ( const VkResult result =
           vmaCreateBuffer( m_allocator, &info, &allocInfo, &buffer.buffer, &buffer.allocation, &allocated );
       result != VK_SUCCESS )
  {
    Report( MessageSeverity::Error,
            std::format( "CreateBuffer '{}' ({} bytes): {}", buffer.name, desc.size, ToString( result ) ) );
    return std::unexpected( ToError( result ) );
  }
  buffer.mapped = static_cast<std::byte *>( allocated.pMappedData );
  SetObjectName( VK_OBJECT_TYPE_BUFFER, reinterpret_cast<u64>( buffer.buffer ), buffer.name );
  if ( !buffer.name.empty() )
    vmaSetAllocationName( m_allocator, buffer.allocation, buffer.name.c_str() );

  if ( !initialData.empty() )
  {
    if ( buffer.mapped != nullptr )
      std::memcpy( buffer.mapped, initialData.data(), initialData.size() );
    else if ( auto uploaded = UploadInitialData( buffer, initialData ); !uploaded )
    {
      RetiredResource retired{ std::move( buffer ) };
      DestroyNative( retired );
      return std::unexpected( uploaded.error() );
    }
  }
  return m_buffers.Insert( std::move( buffer ) );
}

// Initial data for GpuOnly buffers: a staging buffer and a copy on the
// graphics queue, followed by a full memory barrier so any later submission
// observes the data. M4 replaces this with the transfer-queue UploadContext.
std::expected<void, Error> VulkanDevice::UploadInitialData( VulkanBuffer &buffer, std::span<const std::byte> data )
{
  const VkBufferCreateInfo info{ .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                 .size = data.size(),
                                 .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
  const VmaAllocationCreateInfo allocInfo = ToAllocationInfo( MemoryUsage::Upload );
  VulkanBuffer staging;
  staging.name = buffer.name + " [staging]";
  VmaAllocationInfo allocated{};
  if ( const VkResult result =
           vmaCreateBuffer( m_allocator, &info, &allocInfo, &staging.buffer, &staging.allocation, &allocated );
       result != VK_SUCCESS )
    return std::unexpected( ToError( result ) );
  std::memcpy( allocated.pMappedData, data.data(), data.size() );

  auto &list = static_cast<VulkanCommandList &>( BeginCommandList( QueueType::Graphics ) );
  const VkCommandBuffer cmd = list.Handle();
  if ( cmd != VK_NULL_HANDLE )
  {
    const VkBufferCopy region{ .srcOffset = 0, .dstOffset = 0, .size = data.size() };
    vkCmdCopyBuffer( cmd, staging.buffer, buffer.buffer, 1, &region );
    const VkMemoryBarrier2 barrier{ .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                    .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                    .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT };
    const VkDependencyInfo dependency{ .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                       .memoryBarrierCount = 1,
                                       .pMemoryBarriers = &barrier };
    vkCmdPipelineBarrier2( cmd, &dependency );
  }
  auto ticket = Submit( list );
  m_deletionQueue.Push( m_submitted, RetiredResource{ std::move( staging ) } );
  if ( !ticket )
    return std::unexpected( ticket.error() );
  return {};
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

VkImageView VulkanDevice::CreateView( const VulkanTexture &texture, VkImageViewType type, u32 baseMip, u32 mipCount,
                                      u32 baseLayer, u32 layerCount ) const
{
  const VkImageViewCreateInfo info{
    .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
    .image = texture.image,
    .viewType = type,
    .format = ToVkFormat( texture.desc.format ),
    .subresourceRange = { .aspectMask = AspectMask( texture.desc.format ),
                          .baseMipLevel = baseMip,
                          .levelCount = mipCount,
                          .baseArrayLayer = baseLayer,
                          .layerCount = layerCount },
  };
  VkImageView view = VK_NULL_HANDLE;
  if ( vkCreateImageView( m_device, &info, nullptr, &view ) != VK_SUCCESS )
    return VK_NULL_HANDLE;
  return view;
}

std::expected<TextureHandle, Error> VulkanDevice::CreateTexture( const TextureDesc &desc )
{
  if ( auto valid = Detail::ValidateTextureDesc( desc, m_caps.limits ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  const VkFormat format = ToVkFormat( desc.format );
  const VkImageType type = desc.dimension == TextureDimension::Texture3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
  const VkImageCreateFlags flags =
      desc.dimension == TextureDimension::TextureCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
  const VkImageUsageFlags usage = ToVkImageUsage( desc.usage );
  const auto samples = static_cast<VkSampleCountFlagBits>( desc.sampleCount );

  VkImageFormatProperties support{};
  if ( vkGetPhysicalDeviceImageFormatProperties( m_physicalDevice, format, type, VK_IMAGE_TILING_OPTIMAL, usage, flags,
                                                 &support ) != VK_SUCCESS ||
       ( support.sampleCounts & static_cast<VkSampleCountFlags>( samples ) ) == 0 )
  {
    Report( MessageSeverity::Error,
            std::format( "CreateTexture '{}': format/usage/sample-count combination is not supported by '{}'",
                         desc.debugName, m_caps.deviceName ) );
    return std::unexpected( Error::Unsupported );
  }

  const VkImageCreateInfo info{ .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                .flags = flags,
                                .imageType = type,
                                .format = format,
                                .extent = { desc.extent.width, desc.extent.height, desc.extent.depth },
                                .mipLevels = desc.mipLevels,
                                .arrayLayers = desc.arrayLayers,
                                .samples = samples,
                                .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = usage,
                                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
  VmaAllocationCreateInfo allocInfo = ToAllocationInfo( MemoryUsage::GpuOnly );
  if ( HasAny( desc.usage, TextureUsage::RenderTarget | TextureUsage::DepthStencil ) )
    allocInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT; // attachments: own allocation (VMA guidance)

  VulkanTexture texture;
  texture.desc = desc;
  texture.desc.debugName = {};
  texture.name = std::string( desc.debugName );
  texture.state = ResourceState::Undefined;

  std::scoped_lock lock( m_mutex );
  if ( const VkResult result =
           vmaCreateImage( m_allocator, &info, &allocInfo, &texture.image, &texture.allocation, nullptr );
       result != VK_SUCCESS )
  {
    Report( MessageSeverity::Error, std::format( "CreateTexture '{}': {}", texture.name, ToString( result ) ) );
    return std::unexpected( ToError( result ) );
  }
  if ( ( usage & ViewableUsage ) != 0 )
  {
    texture.view = CreateView( texture, DefaultViewType( desc ), 0, desc.mipLevels, 0, desc.arrayLayers );
    if ( texture.view == VK_NULL_HANDLE )
    {
      RetiredResource retired{ std::move( texture ) };
      DestroyNative( retired );
      return std::unexpected( Error::Internal );
    }
  }
  SetObjectName( VK_OBJECT_TYPE_IMAGE, reinterpret_cast<u64>( texture.image ), texture.name );
  SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<u64>( texture.view ), texture.name );
  if ( !texture.name.empty() )
    vmaSetAllocationName( m_allocator, texture.allocation, texture.name.c_str() );
  return m_textures.Insert( std::move( texture ) );
}

VkImageView VulkanDevice::GetAttachmentView( TextureHandle handle, u32 mip, u32 layer )
{
  std::scoped_lock lock( m_mutex );
  VulkanTexture *texture = m_textures.Get( handle );
  if ( texture == nullptr || texture->desc.dimension == TextureDimension::Texture3D )
    return VK_NULL_HANDLE;
  if ( texture->desc.mipLevels == 1 && texture->desc.arrayLayers == 1 )
    return texture->view; // the default view is already a single-subresource 2D view

  const auto it = std::ranges::find_if( texture->attachmentViews,
                                        [&]( const AttachmentView &v ) { return v.mip == mip && v.layer == layer; } );
  if ( it != texture->attachmentViews.end() )
    return it->view;
  const VkImageView view = CreateView( *texture, VK_IMAGE_VIEW_TYPE_2D, mip, 1, layer, 1 );
  if ( view != VK_NULL_HANDLE )
  {
    SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<u64>( view ),
                   std::format( "{} [mip {} layer {}]", texture->name, mip, layer ) );
    texture->attachmentViews.push_back( { mip, layer, view } );
  }
  return view;
}

std::expected<TextureDesc, Error> VulkanDevice::GetTextureDesc( TextureHandle handle ) const
{
  std::scoped_lock lock( m_mutex );
  const VulkanTexture *texture = m_textures.Get( handle );
  if ( texture == nullptr )
    return std::unexpected( Error::InvalidHandle );
  return texture->desc;
}

// ---------------------------------------------------------------------------
// Samplers
// ---------------------------------------------------------------------------

std::expected<SamplerHandle, Error> VulkanDevice::CreateSampler( const SamplerDesc &desc )
{
  if ( auto valid = Detail::ValidateSamplerDesc( desc ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }
  const bool anisotropy = m_samplerAnisotropy && desc.maxAnisotropy > 1.0f;
  const VkSamplerCreateInfo info{
    .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
    .magFilter = ToVk( desc.magFilter ),
    .minFilter = ToVk( desc.minFilter ),
    .mipmapMode =
        desc.mipmapMode == MipmapMode::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR,
    .addressModeU = ToVk( desc.addressU ),
    .addressModeV = ToVk( desc.addressV ),
    .addressModeW = ToVk( desc.addressW ),
    .mipLodBias = 0.0f,
    .anisotropyEnable = anisotropy ? VK_TRUE : VK_FALSE,
    .maxAnisotropy = anisotropy ? std::min( desc.maxAnisotropy, m_properties.limits.maxSamplerAnisotropy ) : 1.0f,
    .compareEnable = desc.compare.has_value() ? VK_TRUE : VK_FALSE,
    .compareOp = ToVk( desc.compare.value_or( CompareOp::Always ) ),
    .minLod = desc.minLod,
    .maxLod = desc.maxLod,
    .borderColor = ToVk( desc.borderColor ),
    .unnormalizedCoordinates = VK_FALSE,
  };

  VulkanSampler sampler;
  sampler.name = std::string( desc.debugName );
  std::scoped_lock lock( m_mutex );
  if ( const VkResult result = vkCreateSampler( m_device, &info, nullptr, &sampler.sampler ); result != VK_SUCCESS )
    return std::unexpected( HandleDeviceError( result, "vkCreateSampler" ) );
  SetObjectName( VK_OBJECT_TYPE_SAMPLER, reinterpret_cast<u64>( sampler.sampler ), sampler.name );
  return m_samplers.Insert( std::move( sampler ) );
}

// ---------------------------------------------------------------------------
// Not yet implemented (M3: shaders & pipelines, M4: bind groups)
// ---------------------------------------------------------------------------

std::expected<ShaderHandle, Error> VulkanDevice::CreateShader( const ShaderDesc & )
{
  Report( MessageSeverity::Warning, "CreateShader: not implemented in the Vulkan backend until M3" );
  return std::unexpected( Error::Unsupported );
}

std::expected<BindGroupLayoutHandle, Error> VulkanDevice::CreateBindGroupLayout( const BindGroupLayoutDesc & )
{
  Report( MessageSeverity::Warning, "CreateBindGroupLayout: not implemented in the Vulkan backend until M3" );
  return std::unexpected( Error::Unsupported );
}

std::expected<BindGroupHandle, Error> VulkanDevice::CreateBindGroup( const BindGroupDesc & )
{
  Report( MessageSeverity::Warning, "CreateBindGroup: not implemented in the Vulkan backend until M4" );
  return std::unexpected( Error::Unsupported );
}

std::expected<PipelineHandle, Error> VulkanDevice::CreateGraphicsPipeline( const GraphicsPipelineDesc & )
{
  Report( MessageSeverity::Warning, "CreateGraphicsPipeline: not implemented in the Vulkan backend until M3" );
  return std::unexpected( Error::Unsupported );
}

std::expected<PipelineHandle, Error> VulkanDevice::CreateComputePipeline( const ComputePipelineDesc & )
{
  Report( MessageSeverity::Warning, "CreateComputePipeline: not implemented in the Vulkan backend until M3" );
  return std::unexpected( Error::Unsupported );
}

// ---------------------------------------------------------------------------
// Destruction (deferred, ADR-004)
// ---------------------------------------------------------------------------

void VulkanDevice::DestroyTextureViews( VulkanTexture &texture ) noexcept
{
  for ( const AttachmentView &view : texture.attachmentViews )
    vkDestroyImageView( m_device, view.view, nullptr );
  texture.attachmentViews.clear();
  if ( texture.view != VK_NULL_HANDLE )
    vkDestroyImageView( m_device, texture.view, nullptr );
  texture.view = VK_NULL_HANDLE;
}

void VulkanDevice::DestroyNative( RetiredResource &resource ) noexcept
{
  if ( auto *buffer = std::get_if<VulkanBuffer>( &resource ) )
  {
    if ( buffer->buffer != VK_NULL_HANDLE )
      vmaDestroyBuffer( m_allocator, buffer->buffer, buffer->allocation );
    buffer->buffer = VK_NULL_HANDLE;
  }
  else if ( auto *texture = std::get_if<VulkanTexture>( &resource ) )
  {
    DestroyTextureViews( *texture );
    if ( texture->allocation != nullptr ) // swapchain images are owned by the swapchain
      vmaDestroyImage( m_allocator, texture->image, texture->allocation );
    texture->image = VK_NULL_HANDLE;
  }
  else if ( auto *sampler = std::get_if<VulkanSampler>( &resource ) )
  {
    if ( sampler->sampler != VK_NULL_HANDLE )
      vkDestroySampler( m_device, sampler->sampler, nullptr );
    sampler->sampler = VK_NULL_HANDLE;
  }
}

template <typename H, typename T>
void VulkanDevice::DestroyFrom( Detail::ResourcePool<H, T> &pool, H handle, std::string_view kind )
{
  if ( !handle.IsValid() )
    return;
  std::scoped_lock lock( m_mutex );
  std::optional<T> retired = pool.Remove( handle );
  if ( !retired )
  {
    Report( MessageSeverity::Error, std::format( "Destroy({}): handle {{{}, gen {}}} is stale or was already destroyed",
                                                 kind, handle.index, handle.generation ) );
    return;
  }
  // Every submission so far may reference the resource.
  m_deletionQueue.Push( m_submitted, RetiredResource{ std::move( *retired ) } );
}

void VulkanDevice::Destroy( BufferHandle handle )
{
  DestroyFrom( m_buffers, handle, "Buffer" );
}

void VulkanDevice::Destroy( SamplerHandle handle )
{
  DestroyFrom( m_samplers, handle, "Sampler" );
}

void VulkanDevice::Destroy( TextureHandle handle )
{
  std::scoped_lock lock( m_mutex );
  if ( const VulkanTexture *texture = m_textures.Get( handle ); texture != nullptr && texture->owner.IsValid() )
  {
    Report( MessageSeverity::Error, "Destroy(Texture): swapchain images are owned by their swapchain" );
    return;
  }
  DestroyFrom( m_textures, handle, "Texture" );
}

namespace
{
// Handles of kinds this backend cannot create yet are never live.
template <typename H>
void ReportUnknownHandle( VulkanDevice &device, H handle, std::string_view kind )
{
  if ( handle.IsValid() )
    device.Report( MessageSeverity::Error,
                   std::format( "Destroy({}): handle {{{}, gen {}}} is stale or was already destroyed", kind,
                                handle.index, handle.generation ) );
}
} // namespace

void VulkanDevice::Destroy( ShaderHandle handle )
{
  ReportUnknownHandle( *this, handle, "Shader" );
}
void VulkanDevice::Destroy( BindGroupLayoutHandle handle )
{
  ReportUnknownHandle( *this, handle, "BindGroupLayout" );
}
void VulkanDevice::Destroy( BindGroupHandle handle )
{
  ReportUnknownHandle( *this, handle, "BindGroup" );
}
void VulkanDevice::Destroy( PipelineHandle handle )
{
  ReportUnknownHandle( *this, handle, "Pipeline" );
}

// ---------------------------------------------------------------------------
// Host access
// ---------------------------------------------------------------------------

std::expected<std::span<std::byte>, Error> VulkanDevice::MapBuffer( BufferHandle handle )
{
  std::scoped_lock lock( m_mutex );
  VulkanBuffer *buffer = m_buffers.Get( handle );
  if ( buffer == nullptr )
  {
    Report( MessageSeverity::Error, "MapBuffer: invalid or destroyed buffer" );
    return std::unexpected( Error::InvalidHandle );
  }
  if ( !IsHostVisible( buffer->desc.memory ) || buffer->mapped == nullptr )
  {
    Report( MessageSeverity::Error,
            std::format( "MapBuffer: buffer '{}' is GpuOnly; use an Upload buffer and CopyBuffer", buffer->name ) );
    return std::unexpected( Error::InvalidUsage );
  }
  return std::span<std::byte>( buffer->mapped, static_cast<std::size_t>( buffer->desc.size ) );
}

} // namespace XV::RHI::Vulkan
