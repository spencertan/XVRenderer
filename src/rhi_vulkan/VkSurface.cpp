// VkSurfaceKHR creation from OS window handles (playbook M2 "Surface").
//
// Platform surface entry points are fetched with vkGetInstanceProcAddr, so
// volk is built without any VK_USE_PLATFORM_* define and no window-system
// header leaks into the rest of the backend. X11 types are declared by hand
// to avoid Xlib.h and its macros (None, Bool, Status, ...).
#include "VkDevice.hpp"

#if defined( _WIN32 )
// <windows.h> must precede vulkan_win32.h (HWND, HANDLE, ...). It is included
// last so its macros cannot rename anything declared by the backend headers.
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>

#  include <vulkan/vulkan_win32.h>
#elif defined( __APPLE__ )
#  include <vulkan/vulkan_metal.h>
#else
struct _XDisplay;
using Display = _XDisplay;
using Window = unsigned long;   // XID
using VisualID = unsigned long; // XID
#  include <vulkan/vulkan_wayland.h>
#  include <vulkan/vulkan_xlib.h>
#endif

#include <format>
#include <type_traits>
#include <variant>

namespace XV::RHI::Vulkan
{

namespace
{

template <typename Fn>
Fn LoadInstanceFunction( VkInstance instance, const char *name )
{
  return reinterpret_cast<Fn>( vkGetInstanceProcAddr( instance, name ) );
}

} // namespace

std::expected<VkSurfaceKHR, Error> VulkanDevice::CreateSurface( const SwapchainDesc &desc )
{
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkResult result = VK_ERROR_EXTENSION_NOT_PRESENT;

  if ( !desc.window )
  {
    // Window-less swapchain (CI, offscreen tools): VK_EXT_headless_surface.
    if ( m_headlessSurface && vkCreateHeadlessSurfaceEXT != nullptr )
    {
      const VkHeadlessSurfaceCreateInfoEXT info{ .sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT };
      result = vkCreateHeadlessSurfaceEXT( m_instance, &info, nullptr, &surface );
    }
    else
    {
      Report( MessageSeverity::Warning,
              "CreateSwapchain: no window given and VK_EXT_headless_surface is unavailable; render offscreen instead" );
      return std::unexpected( Error::Unsupported );
    }
  }
  else
  {
    result = std::visit(
        [&]( const auto &handle ) -> VkResult
        {
          using T = std::decay_t<decltype( handle )>;
#if defined( _WIN32 )
          if constexpr ( std::is_same_v<T, Platform::Win32WindowHandle> )
          {
            auto create = LoadInstanceFunction<PFN_vkCreateWin32SurfaceKHR>( m_instance, "vkCreateWin32SurfaceKHR" );
            if ( create == nullptr )
              return VK_ERROR_EXTENSION_NOT_PRESENT;
            const VkWin32SurfaceCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                                    .hinstance = static_cast<HINSTANCE>( handle.hinstance ),
                                                    .hwnd = static_cast<HWND>( handle.hwnd ) };
            return create( m_instance, &info, nullptr, &surface );
          }
          else
            return VK_ERROR_EXTENSION_NOT_PRESENT; // window type of another platform
#elif defined( __APPLE__ )
          if constexpr ( std::is_same_v<T, Platform::CocoaWindowHandle> )
          {
            auto create = LoadInstanceFunction<PFN_vkCreateMetalSurfaceEXT>( m_instance, "vkCreateMetalSurfaceEXT" );
            if ( create == nullptr || handle.metalLayer == nullptr )
              return VK_ERROR_EXTENSION_NOT_PRESENT;
            const VkMetalSurfaceCreateInfoEXT info{ .sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,
                                                    .pLayer = static_cast<const CAMetalLayer *>( handle.metalLayer ) };
            return create( m_instance, &info, nullptr, &surface );
          }
          else
            return VK_ERROR_EXTENSION_NOT_PRESENT; // window type of another platform
#else
          if constexpr ( std::is_same_v<T, Platform::XlibWindowHandle> )
          {
            auto create = LoadInstanceFunction<PFN_vkCreateXlibSurfaceKHR>( m_instance, "vkCreateXlibSurfaceKHR" );
            if ( create == nullptr )
              return VK_ERROR_EXTENSION_NOT_PRESENT;
            const VkXlibSurfaceCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
                                                   .dpy = static_cast<Display *>( handle.display ),
                                                   .window = static_cast<Window>( handle.window ) };
            return create( m_instance, &info, nullptr, &surface );
          }
          else if constexpr ( std::is_same_v<T, Platform::WaylandWindowHandle> )
          {
            auto create =
                LoadInstanceFunction<PFN_vkCreateWaylandSurfaceKHR>( m_instance, "vkCreateWaylandSurfaceKHR" );
            if ( create == nullptr )
              return VK_ERROR_EXTENSION_NOT_PRESENT;
            const VkWaylandSurfaceCreateInfoKHR info{ .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
                                                      .display = static_cast<wl_display *>( handle.display ),
                                                      .surface = static_cast<wl_surface *>( handle.surface ) };
            return create( m_instance, &info, nullptr, &surface );
          }
          else
            return VK_ERROR_EXTENSION_NOT_PRESENT; // window type of another platform
#endif
          // One branch per instantiation returns; a trailing return here would
          // be unreachable code (MSVC C4702 under /WX).
        },
        *desc.window );
  }

  if ( result != VK_SUCCESS )
  {
    Report( MessageSeverity::Error,
            std::format( "CreateSwapchain '{}': surface creation failed: {}", desc.debugName, ToString( result ) ) );
    return std::unexpected( result == VK_ERROR_EXTENSION_NOT_PRESENT ? Error::Unsupported : ToError( result ) );
  }
  return surface;
}

} // namespace XV::RHI::Vulkan
