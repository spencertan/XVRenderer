#include <xv/rhi/Device.hpp>

#include "rhi_null/NullDevice.hpp"

#if defined( XV_RHI_HAS_VULKAN )
#  include "rhi_vulkan/VulkanFactory.hpp"
#endif

namespace XV::RHI
{

bool IsBackendCompiled( Backend backend ) noexcept
{
  switch ( backend )
  {
  case Backend::Null: return true;
  case Backend::Vulkan:
#if defined( XV_RHI_HAS_VULKAN )
    return true;
#else
    return false;
#endif
  case Backend::Metal: return false;
  case Backend::D3D12: return false;
  }
  return false;
}

std::expected<std::unique_ptr<Device>, Error> CreateDevice( const DeviceDesc &desc )
{
  switch ( desc.backend )
  {
  case Backend::Null:
  {
    auto device = Null::CreateNullDevice( desc );
    if ( !device )
      return std::unexpected( device.error() );
    return std::unique_ptr<Device>( std::move( *device ) );
  }
  case Backend::Vulkan:
#if defined( XV_RHI_HAS_VULKAN )
    return Vulkan::CreateVulkanDevice( desc );
#else
    break;
#endif
  case Backend::Metal:
  case Backend::D3D12: break;
  }
  return std::unexpected( Error::BackendUnavailable );
}

} // namespace XV::RHI
