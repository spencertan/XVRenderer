#pragma once

#include <xv/platform/Event.hpp>
#include <xv/platform/NativeWindowHandle.hpp>

#include <XVUtilities/Types.h>

#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace XV::Platform
{

enum class WindowMode : u8
{
  Windowed,
  Fullscreen,           // exclusive fullscreen on the primary monitor
  BorderlessFullscreen, // undecorated window covering the primary monitor
};

struct WindowConfig
{
  std::string title = "XVRenderer";
  u32 width = 1280;
  u32 height = 720;
  WindowMode mode = WindowMode::Windowed;
  bool visible = true;
  bool resizable = true;
};

struct WindowExtent
{
  u32 width = 0;
  u32 height = 0;
  constexpr bool operator==( const WindowExtent & ) const noexcept = default;
};

// Native OS window. No windowing-library or graphics-API headers leak through
// this interface: input arrives as engine Events, and RHI backends obtain the
// surface through GetNativeHandle().
//
// Threading: like the underlying OS APIs, every call must be made on the main
// thread.
class Window
{
public:
  [[nodiscard]] static std::expected<Window, std::string> Create( const WindowConfig &config = {} );

  ~Window();
  Window( Window &&other ) noexcept;
  Window &operator=( Window &&other ) noexcept;
  Window( const Window & ) = delete;
  Window &operator=( const Window & ) = delete;

  void SetTitle( std::string_view title );
  // Requests a new client-area size in screen coordinates (windowed mode).
  // Takes effect asynchronously; a FramebufferResized event follows.
  void SetSize( WindowExtent size );
  void Show();
  void Hide();
  void RequestClose();
  [[nodiscard]] bool ShouldClose() const;

  // Pumps the OS event queue and returns the events received by this window
  // since the last call.
  [[nodiscard]] std::vector<Event> PollEvents();

  [[nodiscard]] WindowExtent GetWindowSize() const;
  [[nodiscard]] WindowExtent GetFramebufferSize() const; // pixels; use for swapchains
  [[nodiscard]] bool IsMinimized() const;
  [[nodiscard]] WindowMode GetMode() const noexcept;

  // OS handle for surface creation. nullopt if the platform is unsupported.
  [[nodiscard]] std::optional<NativeWindowHandle> GetNativeHandle() const;

  // Escape hatch for code that must talk to the windowing library directly
  // (e.g. ImGui's GLFW platform backend). Returns a GLFWwindow*.
  [[nodiscard]] void *GetLibraryHandle() const noexcept;

  struct Impl;

private:
  explicit Window( std::unique_ptr<Impl> impl ) noexcept;
  std::unique_ptr<Impl> m_impl;
};

} // namespace XV::Platform
