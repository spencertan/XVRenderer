#include <xv/platform/Window.hpp>

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

using namespace XV::Platform;

static_assert( std::is_nothrow_move_constructible_v<Window> );
static_assert( !std::is_copy_constructible_v<Window> );

TEST_CASE( "WindowConfig defaults are sane (audit D3)", "[window]" )
{
  const WindowConfig config{};
  CHECK( config.width == 1280 );
  CHECK( config.height == 720 );
  CHECK( config.mode == WindowMode::Windowed );
  CHECK( config.visible );
  CHECK( config.resizable );
}

TEST_CASE( "Zero-sized windows are rejected without touching the OS", "[window]" )
{
  auto window = Window::Create( { .width = 0 } );
  REQUIRE_FALSE( window.has_value() );
  CHECK( window.error().find( "non-zero" ) != std::string::npos );
}

TEST_CASE( "Window creation, events and native handle", "[window][display]" )
{
  auto window = Window::Create( { .title = "xv test", .width = 320, .height = 200, .visible = false } );
  if ( !window )
    SKIP( "No display available: " << window.error() );

  CHECK_FALSE( window->ShouldClose() );
  CHECK( window->GetMode() == WindowMode::Windowed );
  const WindowExtent framebuffer = window->GetFramebufferSize();
  CHECK( framebuffer.width > 0 );
  CHECK( framebuffer.height > 0 );
  CHECK( window->GetNativeHandle().has_value() );
  CHECK( window->GetLibraryHandle() != nullptr );
  (void)window->PollEvents();

  Window moved = std::move( *window );
  moved.RequestClose();
  CHECK( moved.ShouldClose() );

  // A second window shares the library instance (refcounted init, audit D1).
  auto second = Window::Create( { .width = 64, .height = 64, .visible = false } );
  CHECK( second.has_value() );
}
