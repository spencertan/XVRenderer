// Instance, physical device, logical device, allocator and timeline creation.
#include "VkDevice.hpp"

#include <VkBootstrap.h>
#include <vk_mem_alloc.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace XV::RHI::Vulkan
{

namespace
{

constexpr const char *ValidationLayer = "VK_LAYER_KHRONOS_validation";

// volkInitialize opens the loader once per process.
std::expected<void, Error> InitializeLoader()
{
  static std::once_flag once;
  static VkResult result = VK_ERROR_INITIALIZATION_FAILED;
  std::call_once( once, [] { result = volkInitialize(); } );
  if ( result != VK_SUCCESS )
    return std::unexpected( Error::BackendUnavailable );
  return {};
}

VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessengerCallback( VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                       VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                                                       const VkDebugUtilsMessengerCallbackDataEXT *data,
                                                       void *userData )
{
  auto *device = static_cast<VulkanDevice *>( userData );
  if ( device == nullptr || data == nullptr )
    return VK_FALSE;
  MessageSeverity mapped = MessageSeverity::Info;
  if ( ( severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ) != 0 )
    mapped = MessageSeverity::Error;
  else if ( ( severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT ) != 0 )
    mapped = MessageSeverity::Warning;
  const std::string_view id = data->pMessageIdName != nullptr ? data->pMessageIdName : "";
  const std::string_view text = data->pMessage != nullptr ? data->pMessage : "";
  device->ReportValidation( mapped, id.empty() ? std::string( text ) : std::format( "[{}] {}", id, text ) );
  return VK_FALSE; // the application must not abort the call
}

// ADR-003: refuse devices below the portable binding budget, so content that
// works on one backend fits on all of them. Returns the reasons for rejection.
std::vector<std::string> CheckBudget( const VkPhysicalDeviceLimits &l )
{
  std::vector<std::string> reasons;
  const auto need = [&]( u64 have, u64 required, std::string_view what )
  {
    if ( have < required )
      reasons.push_back( std::format( "{} is {} (budget needs {})", what, have, required ) );
  };
  need( l.maxBoundDescriptorSets, Limits::MaxBindGroups, "maxBoundDescriptorSets" );
  need( l.maxPerStageDescriptorSamplers, Limits::MaxSamplersPerStage, "maxPerStageDescriptorSamplers" );
  need( l.maxPerStageDescriptorSampledImages, Limits::MaxSampledTexturesPerStage,
        "maxPerStageDescriptorSampledImages" );
  need( l.maxPerStageDescriptorStorageBuffers, Limits::MaxStorageBuffersPerStage,
        "maxPerStageDescriptorStorageBuffers" );
  need( l.maxPerStageDescriptorStorageImages, Limits::MaxStorageTexturesPerStage,
        "maxPerStageDescriptorStorageImages" );
  need( l.maxPerStageDescriptorUniformBuffers, Limits::MaxUniformBuffersPerStage,
        "maxPerStageDescriptorUniformBuffers" );
  need( l.maxPushConstantsSize, Limits::MaxPushConstantSize, "maxPushConstantsSize" );
  need( l.maxVertexInputBindings, Limits::MaxVertexBuffers, "maxVertexInputBindings" );
  need( l.maxVertexInputAttributes, Limits::MaxVertexAttributes, "maxVertexInputAttributes" );
  need( l.maxColorAttachments, Limits::MaxColorAttachments, "maxColorAttachments" );
  need( l.maxImageDimension2D, Limits::MaxTextureDimension2D, "maxImageDimension2D" );
  need( l.maxImageDimension3D, Limits::MaxTextureDimension3D, "maxImageDimension3D" );
  need( l.maxImageArrayLayers, Limits::MaxTextureArrayLayers, "maxImageArrayLayers" );
  return reasons;
}

int DeviceTypeRank( VkPhysicalDeviceType type ) noexcept
{
  switch ( type )
  {
  case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 0;
  case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 1;
  case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
  case VK_PHYSICAL_DEVICE_TYPE_CPU: return 3;
  default: return 4;
  }
}

std::optional<u32> GpuIndexOverride()
{
  std::string text;
#if defined( _MSC_VER )
  char *buffer = nullptr;
  std::size_t length = 0;
  if ( _dupenv_s( &buffer, &length, "XV_GPU_INDEX" ) != 0 || buffer == nullptr )
    return std::nullopt;
  text = buffer;
  std::free( buffer );
#else
  const char *value = std::getenv( "XV_GPU_INDEX" ); // NOLINT(concurrency-mt-unsafe): read once at startup
  if ( value == nullptr )
    return std::nullopt;
  text = value;
#endif
  if ( text.empty() )
    return std::nullopt;
  u32 index = 0;
  const auto [ptr, ec] = std::from_chars( text.data(), text.data() + text.size(), index );
  if ( ec != std::errc{} || ptr != text.data() + text.size() )
    return std::nullopt;
  return index;
}

} // namespace

// ---------------------------------------------------------------------------
// Factory
// ---------------------------------------------------------------------------

std::expected<std::unique_ptr<Device>, Error> CreateVulkanDevice( const DeviceDesc &desc )
{
  if ( desc.framesInFlight == 0 || desc.framesInFlight > Limits::MaxFramesInFlight )
    return std::unexpected( Error::InvalidArgument );
  auto device = std::make_unique<VulkanDevice>( desc );
  if ( auto ready = device->Initialize(); !ready )
    return std::unexpected( ready.error() );
  return std::unique_ptr<Device>( std::move( device ) );
}

std::expected<void, Error> VulkanDevice::Initialize()
{
  if ( auto loader = InitializeLoader(); !loader )
  {
    Report( MessageSeverity::Error, "Vulkan loader not found (install a Vulkan driver or the Vulkan SDK)" );
    return loader;
  }
  if ( auto r = CreateInstance(); !r )
    return r;
  if ( auto r = SelectPhysicalDeviceAndCreateDevice(); !r )
    return r;
  if ( auto r = CreateAllocatorAndSync(); !r )
    return r;
  FillCapabilities();
  return {};
}

// ---------------------------------------------------------------------------
// Instance
// ---------------------------------------------------------------------------

std::expected<void, Error> VulkanDevice::CreateInstance()
{
  auto system = vkb::SystemInfo::get_system_info( vkGetInstanceProcAddr );
  if ( !system )
  {
    Report( MessageSeverity::Error,
            std::format( "Vulkan: cannot query instance support: {}", system.error().message() ) );
    return std::unexpected( Error::BackendUnavailable );
  }

  vkb::InstanceBuilder builder( vkGetInstanceProcAddr );
  builder.set_app_name( "XVRenderer" )
      .set_engine_name( "XV" )
      .set_engine_version( 0, 1, 0 )
      .require_api_version( 1, 3, 0 )
      .set_headless( true ); // surface extensions are added below, as available

  // Surface extensions: everything this loader offers, so any window type can
  // present later. VK_EXT_headless_surface backs window-less swapchains.
  static constexpr std::array surfaceExtensions{
    "VK_KHR_surface",         "VK_KHR_win32_surface", "VK_KHR_xlib_surface",
    "VK_KHR_wayland_surface", "VK_EXT_metal_surface", "VK_EXT_headless_surface",
  };
  bool anySurface = false;
  for ( const char *extension : surfaceExtensions )
  {
    if ( system->is_extension_available( extension ) )
    {
      builder.enable_extension( extension );
      anySurface = anySurface || std::strcmp( extension, "VK_KHR_surface" ) != 0;
      if ( std::strcmp( extension, "VK_EXT_headless_surface" ) == 0 )
        m_headlessSurface = true;
    }
  }
  m_swapchainSupported = anySurface && system->is_extension_available( "VK_KHR_surface" );

  const bool wantDebugUtils = m_desc.enableValidation || m_desc.enableGpuMarkers;
  m_debugUtils = wantDebugUtils && system->debug_utils_available;
  bool messenger = false;
  if ( m_desc.enableValidation )
  {
    if ( system->is_layer_available( ValidationLayer ) )
    {
      messenger = true; // vk-bootstrap enables VK_EXT_debug_utils for the messenger
      builder.enable_layer( ValidationLayer )
          .set_debug_callback( DebugMessengerCallback )
          .set_debug_callback_user_data_pointer( this )
          .set_debug_messenger_severity( VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                         VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT )
          .set_debug_messenger_type( VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                     VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                     VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT );
      // Synchronization validation is part of the M2 exit gate.
      if ( system->is_extension_available( VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME ) )
      {
        builder.enable_extension( VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME )
            .add_validation_feature_enable( VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT );
      }
    }
    else
    {
      Report( MessageSeverity::Warning,
              "Vulkan: validation requested but VK_LAYER_KHRONOS_validation is not installed; continuing without it" );
    }
  }

  if ( m_debugUtils && !messenger && !system->debug_utils_available )
    m_debugUtils = false;
  else if ( m_debugUtils && !messenger )
    builder.enable_extension( VK_EXT_DEBUG_UTILS_EXTENSION_NAME ); // markers and object names only

  auto instance = builder.build();
  if ( !instance )
  {
    Report( MessageSeverity::Error, std::format( "Vulkan: instance creation failed: {} ({})",
                                                 instance.error().message(), ToString( instance.vk_result() ) ) );
    return std::unexpected( Error::BackendUnavailable );
  }
  m_instance = instance->instance;
  m_messenger = instance->debug_messenger;
  volkLoadInstance( m_instance );
  m_vkbInstance = std::make_unique<vkb::Instance>( *instance );
  return {};
}

// ---------------------------------------------------------------------------
// Physical device & logical device
// ---------------------------------------------------------------------------

std::expected<void, Error> VulkanDevice::SelectPhysicalDeviceAndCreateDevice()
{
  VkPhysicalDeviceVulkan13Features features13{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
  features13.dynamicRendering = VK_TRUE;
  features13.synchronization2 = VK_TRUE;
  features13.maintenance4 = VK_TRUE;
  VkPhysicalDeviceVulkan12Features features12{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
  features12.timelineSemaphore = VK_TRUE;
  VkPhysicalDeviceVulkan11Features features11{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
  features11.shaderDrawParameters = VK_TRUE;

  vkb::PhysicalDeviceSelector selector( *m_vkbInstance );
  selector.set_minimum_version( 1, 3 )
      .require_present( false )
      .allow_any_gpu_device_type( true )
      .set_required_features_13( features13 )
      .set_required_features_12( features12 )
      .set_required_features_11( features11 );

  auto candidates = selector.select_devices( vkb::DeviceSelectionMode::partially_and_fully_suitable );
  if ( !candidates || candidates->empty() )
  {
    Report( MessageSeverity::Error,
            std::format( "Vulkan: no adapter supports Vulkan 1.3 with dynamicRendering, synchronization2, "
                         "maintenance4, timelineSemaphore and shaderDrawParameters ({})",
                         candidates ? std::string( "none found" ) : candidates.error().message() ) );
    return std::unexpected( Error::BackendUnavailable );
  }

  // Budget filter (ADR-003), with reasons logged for every rejected adapter.
  std::vector<vkb::PhysicalDevice> eligible;
  for ( vkb::PhysicalDevice &candidate : *candidates )
  {
    const std::vector<std::string> reasons = CheckBudget( candidate.properties.limits );
    if ( reasons.empty() )
    {
      eligible.push_back( candidate );
      continue;
    }
    std::string joined;
    for ( const std::string &reason : reasons )
      joined += ( joined.empty() ? "" : "; " ) + reason;
    Report( MessageSeverity::Info, std::format( "Vulkan: rejected '{}': {}", candidate.name, joined ) );
  }
  if ( eligible.empty() )
  {
    Report( MessageSeverity::Error, "Vulkan: no adapter meets the portable binding budget (ADR-003)" );
    return std::unexpected( Error::BackendUnavailable );
  }

  std::ranges::stable_sort( eligible, {},
                            []( const vkb::PhysicalDevice &d ) { return DeviceTypeRank( d.properties.deviceType ); } );
  std::size_t chosen = 0;
  if ( const std::optional<u32> index = GpuIndexOverride() )
  {
    if ( *index < eligible.size() )
      chosen = *index;
    else
      Report( MessageSeverity::Warning,
              std::format( "Vulkan: XV_GPU_INDEX={} out of range ({} eligible adapters)", *index, eligible.size() ) );
  }
  vkb::PhysicalDevice physical = eligible[chosen];
  for ( std::size_t i = 0; i < eligible.size(); ++i )
    Report( MessageSeverity::Info,
            std::format( "Vulkan: adapter {}{}: {}", i, i == chosen ? " (selected)" : "", eligible[i].name ) );

  // Optional extensions and features: enabled when present, reported through Capabilities.
  if ( m_swapchainSupported )
    m_swapchainSupported = physical.enable_extension_if_present( VK_KHR_SWAPCHAIN_EXTENSION_NAME );
  m_memoryBudget = physical.enable_extension_if_present( VK_EXT_MEMORY_BUDGET_EXTENSION_NAME );
  VkPhysicalDeviceFeatures optional{};
  optional.samplerAnisotropy = VK_TRUE;
  m_samplerAnisotropy = physical.enable_features_if_present( optional );
  optional = {};
  optional.textureCompressionBC = VK_TRUE;
  m_caps.features.textureCompressionBC = physical.enable_features_if_present( optional );
  optional = {};
  optional.textureCompressionASTC_LDR = VK_TRUE;
  m_caps.features.textureCompressionASTC = physical.enable_features_if_present( optional );
  m_caps.features.portabilitySubset = physical.is_extension_present( "VK_KHR_portability_subset" );

  vkb::DeviceBuilder deviceBuilder( physical );
  auto device = deviceBuilder.build();
  if ( !device )
  {
    Report( MessageSeverity::Error, std::format( "Vulkan: device creation failed: {} ({})", device.error().message(),
                                                 ToString( device.vk_result() ) ) );
    return std::unexpected( ToError( device.vk_result() ) );
  }
  m_device = device->device;
  m_physicalDevice = physical.physical_device;
  m_properties = physical.properties;

  auto queue = device->get_queue( vkb::QueueType::graphics );
  auto family = device->get_queue_index( vkb::QueueType::graphics );
  if ( !queue || !family )
  {
    Report( MessageSeverity::Error, "Vulkan: adapter has no graphics queue" );
    return std::unexpected( Error::BackendUnavailable );
  }
  m_graphicsQueue = *queue;
  m_graphicsFamily = *family;
  m_caps.features.dedicatedTransferQueue =
      static_cast<bool>( device->get_dedicated_queue_index( vkb::QueueType::transfer ) );
  m_caps.deviceName = physical.name;

  SetObjectName( VK_OBJECT_TYPE_DEVICE, reinterpret_cast<u64>( m_device ), "XV Device" );
  SetObjectName( VK_OBJECT_TYPE_QUEUE, reinterpret_cast<u64>( m_graphicsQueue ), "XV Graphics Queue" );
  return {};
}

// ---------------------------------------------------------------------------
// Allocator & synchronisation objects
// ---------------------------------------------------------------------------

std::expected<void, Error> VulkanDevice::CreateAllocatorAndSync()
{
  VmaVulkanFunctions functions{};
  functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
  functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

  VmaAllocatorCreateInfo info{};
  info.flags = m_memoryBudget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0;
  info.physicalDevice = m_physicalDevice;
  info.device = m_device;
  info.instance = m_instance;
  info.pVulkanFunctions = &functions;
  info.vulkanApiVersion = VK_API_VERSION_1_3;
  if ( const VkResult result = vmaCreateAllocator( &info, &m_allocator ); result != VK_SUCCESS )
  {
    Report( MessageSeverity::Error, std::format( "Vulkan: vmaCreateAllocator failed: {}", ToString( result ) ) );
    return std::unexpected( ToError( result ) );
  }

  VkSemaphoreTypeCreateInfo timelineType{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                          .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
                                          .initialValue = 0 };
  const VkSemaphoreCreateInfo timelineInfo{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &timelineType };
  if ( const VkResult result = vkCreateSemaphore( m_device, &timelineInfo, nullptr, &m_timeline );
       result != VK_SUCCESS )
    return std::unexpected( ToError( result ) );
  SetObjectName( VK_OBJECT_TYPE_SEMAPHORE, reinterpret_cast<u64>( m_timeline ), "XV Graphics Timeline" );

  const VkSemaphoreCreateInfo binaryInfo{ .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
  for ( u32 i = 0; i < m_desc.framesInFlight; ++i )
  {
    if ( const VkResult result = vkCreateSemaphore( m_device, &binaryInfo, nullptr, &m_frames[i].imageAvailable );
         result != VK_SUCCESS )
      return std::unexpected( ToError( result ) );
    SetObjectName( VK_OBJECT_TYPE_SEMAPHORE, reinterpret_cast<u64>( m_frames[i].imageAvailable ),
                   std::format( "XV ImageAvailable[{}]", i ) );
  }
  return {};
}

void VulkanDevice::FillCapabilities()
{
  const VkPhysicalDeviceLimits &l = m_properties.limits;
  m_caps.backend = Backend::Vulkan;
  m_caps.framesInFlight = m_desc.framesInFlight;

  VkPhysicalDeviceVulkan12Properties props12{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES };
  VkPhysicalDeviceProperties2 props2{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &props12 };
  vkGetPhysicalDeviceProperties2( m_physicalDevice, &props2 );
  m_caps.driverInfo =
      std::format( "{} {} (Vulkan {}.{}.{})", props12.driverName, props12.driverInfo,
                   VK_API_VERSION_MAJOR( m_properties.apiVersion ), VK_API_VERSION_MINOR( m_properties.apiVersion ),
                   VK_API_VERSION_PATCH( m_properties.apiVersion ) );

  DeviceLimits &limits = m_caps.limits;
  limits.maxBindGroups = l.maxBoundDescriptorSets;
  limits.maxSamplersPerStage = l.maxPerStageDescriptorSamplers;
  limits.maxSampledTexturesPerStage = l.maxPerStageDescriptorSampledImages;
  limits.maxStorageBuffersPerStage = l.maxPerStageDescriptorStorageBuffers;
  limits.maxStorageTexturesPerStage = l.maxPerStageDescriptorStorageImages;
  limits.maxUniformBuffersPerStage = l.maxPerStageDescriptorUniformBuffers;
  limits.maxPushConstantSize = l.maxPushConstantsSize;
  limits.maxVertexBuffers = l.maxVertexInputBindings;
  limits.maxVertexAttributes = l.maxVertexInputAttributes;
  limits.maxColorAttachments = l.maxColorAttachments;
  limits.maxTextureDimension2D = l.maxImageDimension2D;
  limits.maxTextureDimension3D = l.maxImageDimension3D;
  limits.maxTextureArrayLayers = l.maxImageArrayLayers;
  limits.minUniformBufferOffsetAlignment = l.minUniformBufferOffsetAlignment;
  limits.minStorageBufferOffsetAlignment = l.minStorageBufferOffsetAlignment;

  DeviceFeatures &features = m_caps.features;
  features.memoryBudget = m_memoryBudget;
  features.timestampQueries = l.timestampComputeAndGraphics == VK_TRUE;
  // bindless, bufferDeviceAddress and drawIndirectCount are not enabled before M4+.
}

// ---------------------------------------------------------------------------
// Teardown
// ---------------------------------------------------------------------------

void VulkanDevice::DestroyAll() noexcept
{
  if ( m_device != VK_NULL_HANDLE )
  {
    vkDeviceWaitIdle( m_device );
    for ( auto &list : m_commandLists )
      list->Destroy( m_device );
    m_commandLists.clear();
    for ( FrameSlot &slot : m_frames )
    {
      if ( slot.imageAvailable != VK_NULL_HANDLE )
        vkDestroySemaphore( m_device, slot.imageAvailable, nullptr );
      slot.imageAvailable = VK_NULL_HANDLE;
    }
    if ( m_timeline != VK_NULL_HANDLE )
      vkDestroySemaphore( m_device, m_timeline, nullptr );
    m_timeline = VK_NULL_HANDLE;
    if ( m_allocator != nullptr )
      vmaDestroyAllocator( m_allocator );
    m_allocator = nullptr;
    vkDestroyDevice( m_device, nullptr );
    m_device = VK_NULL_HANDLE;
  }
  if ( m_vkbInstance )
  {
    vkb::destroy_instance( *m_vkbInstance ); // also destroys the debug messenger
    m_vkbInstance.reset();
  }
  m_instance = VK_NULL_HANDLE;
  m_messenger = VK_NULL_HANDLE;
}

} // namespace XV::RHI::Vulkan
