// XVRenderer sandbox.
//
//   xv_sandbox [--backend=null|vulkan] [--headless] [--frames=N]
//
// M1: only the Null backend exists. Headless mode renders N frames into a
// swapchain with no window; windowed mode opens a GLFW window and runs until
// it is closed (or N frames if --frames is given). Exits non-zero on any
// validation error or leaked RHI object.

#include <xv/rhi/RHI.hpp>

#if defined( XV_SANDBOX_HAS_PLATFORM )
#  include <xv/platform/Window.hpp>
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>
#include <variant>

using namespace XV;

namespace
{

struct Options
{
  RHI::Backend backend = RHI::Backend::Null;
  bool headless = false;
  std::optional<u64> frames{};
};

std::optional<Options> ParseOptions( int argc, char **argv )
{
  Options options;
  for ( int i = 1; i < argc; ++i )
  {
    const std::string_view arg = argv[i];
    if ( arg == "--headless" )
      options.headless = true;
    else if ( arg == "--backend=null" )
      options.backend = RHI::Backend::Null;
    else if ( arg == "--backend=vulkan" )
      options.backend = RHI::Backend::Vulkan;
    else if ( arg.starts_with( "--frames=" ) )
    {
      const std::string_view value = arg.substr( 9 );
      u64 frames = 0;
      const auto [ptr, ec] = std::from_chars( value.data(), value.data() + value.size(), frames );
      if ( ec != std::errc{} || ptr != value.data() + value.size() )
        return std::nullopt;
      options.frames = frames;
    }
    else
    {
      std::fprintf( stderr, "unknown argument: %.*s\n", static_cast<int>( arg.size() ), arg.data() );
      return std::nullopt;
    }
  }
  return options;
}

void RecordFrame( RHI::Device &device, const RHI::FrameContext &frame )
{
  RHI::CommandList &cmd = device.BeginCommandList();
  {
    RHI::ScopedDebugLabel label( cmd, "Frame" ); // labels must close before Submit

    cmd.Barrier(
        RHI::TextureBarrier{ frame.backbuffer, RHI::ResourceState::Undefined, RHI::ResourceState::RenderTarget } );
    {
      const f32 t = static_cast<f32>( frame.frameNumber ) * 0.05f;
      const RHI::ColorAttachment color[] = { { .texture = frame.backbuffer,
                                               .loadOp = RHI::LoadOp::Clear,
                                               .clearColor = { 0.5f + 0.5f * std::sin( t ), 0.3f,
                                                               0.5f + 0.5f * std::cos( t ), 1.0f } } };
      RHI::ScopedRenderPass pass( cmd, { .colorAttachments = color, .debugName = "Clear" } );
    }
    cmd.Barrier(
        RHI::TextureBarrier{ frame.backbuffer, RHI::ResourceState::RenderTarget, RHI::ResourceState::Present } );
  }
  (void)device.Submit( cmd );
}

} // namespace

int main( int argc, char **argv )
{
  const std::optional<Options> options = ParseOptions( argc, argv );
  if ( !options )
  {
    std::fprintf( stderr, "usage: xv_sandbox [--backend=null|vulkan] [--headless] [--frames=N]\n" );
    return 2;
  }

  auto created = RHI::CreateDevice( { .backend = options->backend } );
  if ( !created )
  {
    const std::string_view backend = RHI::ToString( options->backend );
    const std::string_view error = RHI::ToString( created.error() );
    std::fprintf( stderr, "failed to create %.*s device: %.*s\n", static_cast<int>( backend.size() ), backend.data(),
                  static_cast<int>( error.size() ), error.data() );
    return 1;
  }
  RHI::Device &device = **created;
  std::printf( "XVRenderer sandbox: %s\n", device.GetCapabilities().deviceName.c_str() );

  RHI::SwapchainDesc swapchainDesc{ .extent = { 1280, 720 }, .debugName = "Sandbox" };

#if defined( XV_SANDBOX_HAS_PLATFORM )
  std::optional<Platform::Window> window;
  if ( !options->headless )
  {
    auto opened = Platform::Window::Create( { .title = "XVRenderer Sandbox" } );
    if ( !opened )
    {
      std::fprintf( stderr, "%s\n(run with --headless on machines without a display)\n", opened.error().c_str() );
      return 1;
    }
    window.emplace( std::move( *opened ) );
    const Platform::WindowExtent fb = window->GetFramebufferSize();
    swapchainDesc.window = window->GetNativeHandle();
    swapchainDesc.extent = { std::max( fb.width, 1u ), std::max( fb.height, 1u ) };
  }
#else
  if ( !options->headless )
  {
    std::fprintf( stderr, "built without xv_platform: only --headless is available\n" );
    return 1;
  }
#endif

  auto swapchain = device.CreateSwapchain( swapchainDesc );
  if ( !swapchain )
    return 1;

  u64 frames = 0;
  const u64 maxFrames = options->frames.value_or( options->headless ? 60 : u64_max );
  while ( frames < maxFrames )
  {
#if defined( XV_SANDBOX_HAS_PLATFORM )
    if ( window )
    {
      bool resized = false;
      for ( const Platform::Event &event : window->PollEvents() )
      {
        if ( std::holds_alternative<Platform::Events::FramebufferResized>( event ) )
          resized = true;
      }
      if ( window->ShouldClose() )
        break;
      if ( window->IsMinimized() )
        continue;
      if ( resized )
      {
        const Platform::WindowExtent fb = window->GetFramebufferSize();
        if ( fb.width > 0 && fb.height > 0 )
          (void)device.ResizeSwapchain( *swapchain, { fb.width, fb.height } );
      }
    }
#endif
    auto frame = device.BeginFrame( *swapchain );
    if ( !frame )
      break;
    if ( frame->status == RHI::FrameStatus::Ready )
    {
      RecordFrame( device, *frame );
      (void)device.EndFrame( *swapchain );
    }
    ++frames;
  }

  device.Destroy( *swapchain );
  device.WaitIdle();

  const RHI::DeviceStats stats = device.GetStats();
  std::printf( "frames: %llu, submissions: %llu, validation errors: %llu, live objects: %u\n",
               static_cast<unsigned long long>( frames ), static_cast<unsigned long long>( stats.submittedTicket ),
               static_cast<unsigned long long>( stats.validationErrors ), stats.LiveObjects() );
  return ( stats.validationErrors == 0 && stats.LiveObjects() == 0 ) ? 0 : 1;
}
