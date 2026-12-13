// Swapchain creation, recreation and destruction (playbook M2, ADR-004).
//
// Recreation (resize, OUT_OF_DATE, SUBOPTIMAL) waits for the device to go
// idle first: resizes are rare, and idling is the only portable way to know
// that the presentation engine finished with the old images and with the
// per-image renderFinished semaphores (without VK_EXT_swapchain_maintenance1).
#include "VkDevice.hpp"

#include "VkFormats.hpp"

#include "rhi/Validation.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <vector>

namespace XV::RHI::Vulkan
{

namespace
{

VkPresentModeKHR ToVk( PresentMode mode ) noexcept
{
  switch ( mode )
  {
  case PresentMode::Fifo: return VK_PRESENT_MODE_FIFO_KHR;
  case PresentMode::Mailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
  case PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
  }
  return VK_PRESENT_MODE_FIFO_KHR;
}

// Requested format first, then B8G8R8A8_SRGB, R8G8B8A8_SRGB, then any format
// the RHI can describe. Only SRGB_NONLINEAR colour spaces are considered.
std::optional<VkSurfaceFormatKHR> ChooseSurfaceFormat( std::span<const VkSurfaceFormatKHR> available, Format requested )
{
  const std::array preferred{ ToVkFormat( requested ), VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB };
  for ( const VkFormat format : preferred )
  {
    for ( const VkSurfaceFormatKHR &candidate : available )
    {
      if ( candidate.format == format && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
        return candidate;
    }
  }
  for ( const VkSurfaceFormatKHR &candidate : available )
  {
    if ( candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
         FromVkFormat( candidate.format ) != Format::Undefined )
      return candidate;
  }
  return std::nullopt;
}

VkCompositeAlphaFlagBitsKHR ChooseCompositeAlpha( VkCompositeAlphaFlagsKHR supported ) noexcept
{
  for ( const VkCompositeAlphaFlagBitsKHR bit :
        { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
          VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR } )
  {
    if ( ( supported & static_cast<VkCompositeAlphaFlagsKHR>( bit ) ) != 0 )
      return bit;
  }
  return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

} // namespace

// ---------------------------------------------------------------------------
// Creation
// ---------------------------------------------------------------------------

std::expected<SwapchainHandle, Error> VulkanDevice::CreateSwapchain( const SwapchainDesc &desc )
{
  if ( auto valid = Detail::ValidateSwapchainDesc( desc ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  std::scoped_lock lock( m_mutex );
  if ( !m_swapchainSupported )
  {
    Report( MessageSeverity::Error, "CreateSwapchain: VK_KHR_swapchain / surface extensions are not available" );
    return std::unexpected( Error::Unsupported );
  }

  auto surface = CreateSurface( desc );
  if ( !surface )
    return std::unexpected( surface.error() );

  VkBool32 presentable = VK_FALSE;
  if ( vkGetPhysicalDeviceSurfaceSupportKHR( m_physicalDevice, m_graphicsFamily, *surface, &presentable ) !=
           VK_SUCCESS ||
       presentable != VK_TRUE )
  {
    vkDestroySurfaceKHR( m_instance, *surface, nullptr );
    Report( MessageSeverity::Error,
            std::format( "CreateSwapchain: '{}' cannot present to this surface from its graphics queue",
                         m_caps.deviceName ) );
    return std::unexpected( Error::Unsupported );
  }

  VulkanSwapchain swapchain;
  swapchain.desc = desc;
  swapchain.desc.debugName = {};
  swapchain.name = desc.debugName.empty() ? std::string( "Swapchain" ) : std::string( desc.debugName );
  swapchain.surface = *surface;
  const SwapchainHandle handle = m_swapchains.Insert( std::move( swapchain ) );

  if ( auto built = BuildSwapchain( handle, *m_swapchains.Get( handle ) ); !built )
  {
    std::optional<VulkanSwapchain> failed = m_swapchains.Remove( handle );
    DestroySwapchainNative( *failed );
    return std::unexpected( built.error() );
  }
  return handle;
}

std::expected<void, Error> VulkanDevice::BuildSwapchain( SwapchainHandle handle, VulkanSwapchain &swapchain )
{
  // Old images, views and semaphores may still be in use by the GPU or the
  // presentation engine (see the file comment).
  if ( swapchain.swapchain != VK_NULL_HANDLE )
    WaitIdleLocked();

  VkSurfaceCapabilitiesKHR caps{};
  if ( const VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR( m_physicalDevice, swapchain.surface, &caps );
       result != VK_SUCCESS )
    return std::unexpected( HandleDeviceError( result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR" ) );

  // currentExtent is 0xFFFFFFFF when the surface size follows the swapchain
  // (Wayland, headless); otherwise the window dictates it.
  VkExtent2D extent = caps.currentExtent;
  if ( extent.width == u32_max )
  {
    extent.width = std::clamp( swapchain.desc.extent.width, caps.minImageExtent.width, caps.maxImageExtent.width );
    extent.height = std::clamp( swapchain.desc.extent.height, caps.minImageExtent.height, caps.maxImageExtent.height );
  }
  if ( extent.width == 0 || extent.height == 0 )
  {
    // Minimised: drop the swapchain, keep the surface; BeginFrame skips frames.
    ReleaseSwapchainImages( swapchain );
    if ( swapchain.swapchain != VK_NULL_HANDLE )
      vkDestroySwapchainKHR( m_device, swapchain.swapchain, nullptr );
    swapchain.swapchain = VK_NULL_HANDLE;
    swapchain.needsRecreate = true;
    return {};
  }

  u32 formatCount = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR( m_physicalDevice, swapchain.surface, &formatCount, nullptr );
  std::vector<VkSurfaceFormatKHR> formats( formatCount );
  vkGetPhysicalDeviceSurfaceFormatsKHR( m_physicalDevice, swapchain.surface, &formatCount, formats.data() );
  const std::optional<VkSurfaceFormatKHR> surfaceFormat = ChooseSurfaceFormat( formats, swapchain.desc.format );
  if ( !surfaceFormat )
  {
    Report( MessageSeverity::Error, std::format( "Swapchain '{}': no supported sRGB surface format", swapchain.name ) );
    return std::unexpected( Error::Unsupported );
  }
  const Format chosenFormat = FromVkFormat( surfaceFormat->format );
  if ( chosenFormat != swapchain.desc.format && surfaceFormat->format != swapchain.vkFormat )
  {
    // Some surfaces (e.g. Mesa's headless WSI) expose no sRGB format at all.
    Report( MessageSeverity::Info,
            std::format(
                "Swapchain '{}': requested format (VkFormat {}) is not offered by the surface; using VkFormat {}{}",
                swapchain.name, static_cast<int>( ToVkFormat( swapchain.desc.format ) ),
                static_cast<int>( surfaceFormat->format ),
                GetFormatInfo( chosenFormat ).isSrgb ? "" : " (not sRGB: encode in the shader)" ) );
  }

  u32 modeCount = 0;
  vkGetPhysicalDeviceSurfacePresentModesKHR( m_physicalDevice, swapchain.surface, &modeCount, nullptr );
  std::vector<VkPresentModeKHR> modes( modeCount );
  vkGetPhysicalDeviceSurfacePresentModesKHR( m_physicalDevice, swapchain.surface, &modeCount, modes.data() );
  VkPresentModeKHR presentMode = ToVk( swapchain.desc.presentMode );
  if ( std::ranges::find( modes, presentMode ) == modes.end() )
    presentMode = VK_PRESENT_MODE_FIFO_KHR; // always supported

  u32 imageCount = std::max( swapchain.desc.imageCount, caps.minImageCount );
  if ( caps.maxImageCount != 0 )
    imageCount = std::min( imageCount, caps.maxImageCount );

  VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  TextureUsage textureUsage = TextureUsage::RenderTarget | TextureUsage::Present;
  if ( ( caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0 )
  {
    usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    textureUsage |= TextureUsage::CopyDst;
  }
  if ( ( caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) != 0 )
  {
    usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // screenshots
    textureUsage |= TextureUsage::CopySrc;
  }

  const VkSwapchainKHR oldSwapchain = swapchain.swapchain;
  const VkSwapchainCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                       .surface = swapchain.surface,
                                       .minImageCount = imageCount,
                                       .imageFormat = surfaceFormat->format,
                                       .imageColorSpace = surfaceFormat->colorSpace,
                                       .imageExtent = extent,
                                       .imageArrayLayers = 1,
                                       .imageUsage = usage,
                                       .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                       .preTransform = caps.currentTransform,
                                       .compositeAlpha = ChooseCompositeAlpha( caps.supportedCompositeAlpha ),
                                       .presentMode = presentMode,
                                       .clipped = VK_TRUE,
                                       .oldSwapchain = oldSwapchain };
  VkSwapchainKHR created = VK_NULL_HANDLE;
  if ( const VkResult result = vkCreateSwapchainKHR( m_device, &info, nullptr, &created ); result != VK_SUCCESS )
    return std::unexpected( HandleDeviceError( result, "vkCreateSwapchainKHR" ) );

  // The device is idle (or this is the first build): retire the old swapchain now.
  ReleaseSwapchainImages( swapchain );
  if ( oldSwapchain != VK_NULL_HANDLE )
    vkDestroySwapchainKHR( m_device, oldSwapchain, nullptr );

  swapchain.swapchain = created;
  swapchain.vkFormat = surfaceFormat->format;
  swapchain.colorSpace = surfaceFormat->colorSpace;
  swapchain.presentMode = presentMode;
  swapchain.extent = { extent.width, extent.height };
  swapchain.currentImage = 0;
  swapchain.needsRecreate = false;
  SetObjectName( VK_OBJECT_TYPE_SWAPCHAIN_KHR, reinterpret_cast<u64>( created ), swapchain.name );

  u32 count = 0;
  vkGetSwapchainImagesKHR( m_device, created, &count, nullptr );
  std::vector<VkImage> images( count );
  vkGetSwapchainImagesKHR( m_device, created, &count, images.data() );

  const VkSemaphoreCreateInfo semaphoreInfo{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
  for ( u32 i = 0; i < count; ++i )
  {
    VulkanTexture image;
    image.desc.dimension = TextureDimension::Texture2D;
    image.desc.format = FromVkFormat( surfaceFormat->format );
    image.desc.extent = Extent3D{ extent.width, extent.height, 1 };
    image.desc.usage = textureUsage;
    image.name = std::format( "{} [image {}]", swapchain.name, i );
    image.image = images[i];
    image.owner = handle;
    image.state = ResourceState::Undefined;
    image.view = CreateView( image, VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1 );
    SetObjectName( VK_OBJECT_TYPE_IMAGE, reinterpret_cast<u64>( image.image ), image.name );
    SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<u64>( image.view ), image.name );
    swapchain.images.push_back( m_textures.Insert( std::move( image ) ) );

    VkSemaphore semaphore = VK_NULL_HANDLE;
    if ( const VkResult result = vkCreateSemaphore( m_device, &semaphoreInfo, nullptr, &semaphore );
         result != VK_SUCCESS )
      return std::unexpected( HandleDeviceError( result, "vkCreateSemaphore" ) );
    SetObjectName( VK_OBJECT_TYPE_SEMAPHORE, reinterpret_cast<u64>( semaphore ),
                   std::format( "{} RenderFinished[{}]", swapchain.name, i ) );
    swapchain.renderFinished.push_back( semaphore );
  }

  Report( MessageSeverity::Info,
          std::format( "Swapchain '{}': {}x{}, {} images, format {}, present mode {}", swapchain.name, extent.width,
                       extent.height, count, static_cast<int>( surfaceFormat->format ),
                       static_cast<int>( presentMode ) ) );
  return {};
}

// ---------------------------------------------------------------------------
// Resize & destruction
// ---------------------------------------------------------------------------

std::expected<void, Error> VulkanDevice::ResizeSwapchain( SwapchainHandle handle, Extent2D extent )
{
  std::scoped_lock lock( m_mutex );
  VulkanSwapchain *swapchain = m_swapchains.Get( handle );
  if ( swapchain == nullptr )
  {
    Report( MessageSeverity::Error, "ResizeSwapchain: invalid or destroyed swapchain" );
    return std::unexpected( Error::InvalidHandle );
  }
  if ( m_inFrame && m_frameSwapchain == handle )
  {
    Report( MessageSeverity::Error, "ResizeSwapchain: cannot resize between BeginFrame and EndFrame" );
    return std::unexpected( Error::InvalidUsage );
  }
  if ( extent.width == 0 || extent.height == 0 )
  {
    Report( MessageSeverity::Error, "ResizeSwapchain: extent must be non-zero (skip frames while minimised)" );
    return std::unexpected( Error::InvalidArgument );
  }
  swapchain->desc.extent = extent;
  swapchain->needsRecreate = true;
  return BuildSwapchain( handle, *swapchain );
}

void VulkanDevice::ReleaseSwapchainImages( VulkanSwapchain &swapchain ) noexcept
{
  for ( const TextureHandle image : swapchain.images )
  {
    if ( std::optional<VulkanTexture> texture = m_textures.Remove( image ) )
      DestroyTextureViews( *texture );
  }
  swapchain.images.clear();
  for ( const VkSemaphore semaphore : swapchain.renderFinished )
    vkDestroySemaphore( m_device, semaphore, nullptr );
  swapchain.renderFinished.clear();
}

void VulkanDevice::DestroySwapchainNative( VulkanSwapchain &swapchain ) noexcept
{
  ReleaseSwapchainImages( swapchain );
  if ( swapchain.swapchain != VK_NULL_HANDLE )
    vkDestroySwapchainKHR( m_device, swapchain.swapchain, nullptr );
  swapchain.swapchain = VK_NULL_HANDLE;
  if ( swapchain.surface != VK_NULL_HANDLE )
    vkDestroySurfaceKHR( m_instance, swapchain.surface, nullptr );
  swapchain.surface = VK_NULL_HANDLE;
}

void VulkanDevice::Destroy( SwapchainHandle handle )
{
  if ( !handle.IsValid() )
    return;
  std::scoped_lock lock( m_mutex );
  if ( m_inFrame && m_frameSwapchain == handle )
  {
    Report( MessageSeverity::Error, "Destroy(Swapchain): swapchain is in use by the current frame" );
    return;
  }
  std::optional<VulkanSwapchain> retired = m_swapchains.Remove( handle );
  if ( !retired )
  {
    Report( MessageSeverity::Error, "Destroy(Swapchain): handle is stale or was already destroyed" );
    return;
  }
  // Presentation is not on the timeline: wait for the device (rare operation).
  WaitIdleLocked();
  DestroySwapchainNative( *retired );
}

} // namespace XV::RHI::Vulkan
