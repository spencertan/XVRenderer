#pragma once

#include <XVUtilities/Types.h>

#include <variant>

namespace XV::Platform
{

// OS-level window handles, free of any windowing-library or OS headers.
// RHI backends use these to create surfaces (Vulkan surfaces, CAMetalLayer,
// IDXGISwapChain) without depending on GLFW (audit C7).

struct Win32WindowHandle
{
  void *hwnd = nullptr;      // HWND
  void *hinstance = nullptr; // HINSTANCE
};

struct XlibWindowHandle
{
  void *display = nullptr; // Display*
  u64 window = 0;          // ::Window (XID)
};

struct WaylandWindowHandle
{
  void *display = nullptr; // wl_display*
  void *surface = nullptr; // wl_surface*
};

struct CocoaWindowHandle
{
  void *nsWindow = nullptr;   // NSWindow*
  void *metalLayer = nullptr; // CAMetalLayer* backing the content view (for Vulkan via MoltenVK/KosmicKrisp, and Metal)
};

using NativeWindowHandle = std::variant<Win32WindowHandle, XlibWindowHandle, WaylandWindowHandle, CocoaWindowHandle>;

} // namespace XV::Platform
