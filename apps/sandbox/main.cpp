// XVRenderer sandbox.
//
//   xv_sandbox [--backend=null|vulkan] [--headless] [--frames=N] [--strict] [--resize-storm=N]
//
// Clears the backbuffer to an animated colour (M2). Headless mode renders N
// frames with no window (into a headless swapchain where the backend has one);
// windowed mode opens a GLFW window and runs until it is closed (or N frames).
// Every frame also clears an offscreen target and reads it back; the last
// frame's pixels are checked on GPU backends. Exits 1 on any validation error
// (or warning with --strict), leaked RHI object or readback mismatch, and 4
// when the backend is unavailable (no driver; CTest reports a skip).

#include <xv/rhi/RHI.hpp>

#if defined( XV_SANDBOX_HAS_PLATFORM )
#  include <xv/platform/Window.hpp>
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <optional>
#include <span>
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
  bool strict = false; // also fail on validation warnings (CI)
  u32 resizeStorm = 0; // windowed: resize the window every frame, N times
};

std::optional<Options> ParseOptions( int argc, char **argv )
{
  Options options;
  for ( int i = 1; i < argc; ++i )
  {
    const std::string_view arg = argv[i];
    if ( arg == "--headless" )
      options.headless = true;
    else if ( arg == "--strict" )
      options.strict = true;
    else if ( arg.starts_with( "--resize-storm=" ) )
    {
      const std::string_view value = arg.substr( 15 );
      const auto [ptr, ec] = std::from_chars( value.data(), value.data() + value.size(), options.resizeStorm );
      if ( ec != std::errc{} || ptr != value.data() + value.size() )
        return std::nullopt;
    }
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

RHI::ClearColor FrameColor( u64 frameNumber )
{
  const f32 t = static_cast<f32>( frameNumber ) * 0.05f;
  return { 0.5f + 0.5f * std::sin( t ), 0.3f, 0.5f + 0.5f * std::cos( t ), 1.0f };
}

// Offscreen target cleared every frame and copied into a readback buffer, so
// headless runs verify real GPU output (playbook M2 CI gate).
struct Offscreen
{
  static constexpr u32 Size = 16;
  RHI::TextureHandle target{};
  RHI::BufferHandle readback{};
};

std::expected<Offscreen, RHI::Error> CreateOffscreen( RHI::Device &device )
{
  Offscreen offscreen;
  auto target = device.CreateTexture( { .format = RHI::Format::RGBA8Unorm,
                                        .extent = { Offscreen::Size, Offscreen::Size, 1 },
                                        .usage = RHI::TextureUsage::RenderTarget | RHI::TextureUsage::CopySrc,
                                        .debugName = "Offscreen" } );
  if ( !target )
    return std::unexpected( target.error() );
  auto readback = device.CreateBuffer( { .size = u64{ Offscreen::Size } * Offscreen::Size * 4,
                                         .usage = RHI::BufferUsage::CopyDst,
                                         .memory = RHI::MemoryUsage::Readback,
                                         .debugName = "Offscreen readback" } );
  if ( !readback )
  {
    device.Destroy( *target );
    return std::unexpected( readback.error() );
  }
  offscreen.target = *target;
  offscreen.readback = *readback;
  return offscreen;
}

void RecordFrame( RHI::Device &device, const RHI::FrameContext &frame, const Offscreen &offscreen )
{
  using RHI::ResourceState;
  const RHI::ClearColor color = FrameColor( frame.frameNumber );
  RHI::CommandList &cmd = device.BeginCommandList();
  {
    RHI::ScopedDebugLabel label( cmd, "Frame" ); // labels must close before Submit

    // Offscreen clear + readback.
    cmd.Barrier( RHI::TextureBarrier{ offscreen.target, ResourceState::Undefined, ResourceState::RenderTarget } );
    {
      const RHI::ColorAttachment target[] = { { .texture = offscreen.target, .clearColor = color } };
      RHI::ScopedRenderPass pass( cmd, { .colorAttachments = target, .debugName = "Offscreen clear" } );
    }
    cmd.Barrier( RHI::TextureBarrier{ offscreen.target, ResourceState::RenderTarget, ResourceState::CopySrc } );
    // Orders this frame's copy after the previous frame's (write-after-write).
    cmd.Barrier( RHI::BufferBarrier{ offscreen.readback, ResourceState::CopyDst, ResourceState::CopyDst } );
    const RHI::BufferTextureCopyRegion region{ .extent = { Offscreen::Size, Offscreen::Size, 1 } };
    cmd.CopyTextureToBuffer( offscreen.target, offscreen.readback, std::span{ &region, 1 } );

    // Backbuffer clear + present.
    if ( frame.backbuffer.IsValid() )
    {
      cmd.Barrier( RHI::TextureBarrier{ frame.backbuffer, ResourceState::Undefined, ResourceState::RenderTarget } );
      {
        const RHI::ColorAttachment backbuffer[] = { { .texture = frame.backbuffer, .clearColor = color } };
        RHI::ScopedRenderPass pass( cmd, { .colorAttachments = backbuffer, .debugName = "Clear" } );
      }
      cmd.Barrier( RHI::TextureBarrier{ frame.backbuffer, ResourceState::RenderTarget, ResourceState::Present } );
    }
  }
  (void)device.Submit( cmd );
}

// Compares the readback of the last frame with its clear colour (unorm8, +-1).
bool VerifyReadback( RHI::Device &device, const Offscreen &offscreen, u64 lastFrame )
{
  auto mapped = device.MapBuffer( offscreen.readback );
  if ( !mapped )
    return false;
  const RHI::ClearColor color = FrameColor( lastFrame );
  bool ok = true;
  for ( u32 pixel = 0; pixel < Offscreen::Size * Offscreen::Size && ok; ++pixel )
  {
    for ( u32 c = 0; c < 4; ++c )
    {
      const int expected = static_cast<int>( std::lround( color[c] * 255.0f ) );
      const int actual = std::to_integer<int>( ( *mapped )[pixel * 4 + c] );
      if ( std::abs( expected - actual ) > 1 )
      {
        std::fprintf( stderr, "readback mismatch at pixel %u channel %u: expected %d, got %d\n", pixel, c, expected,
                      actual );
        ok = false;
        break;
      }
    }
  }
  return ok;
}

} // namespace

int main( int argc, char **argv )
{
  const std::optional<Options> options = ParseOptions( argc, argv );
  if ( !options )
  {
    std::fprintf(
        stderr, "usage: xv_sandbox [--backend=null|vulkan] [--headless] [--frames=N] [--strict] [--resize-storm=N]\n" );
    return 2;
  }

  auto created = RHI::CreateDevice( { .backend = options->backend } );
  if ( !created )
  {
    const std::string_view backend = RHI::ToString( options->backend );
    const std::string_view error = RHI::ToString( created.error() );
    std::fprintf( stderr, "failed to create %.*s device: %.*s\n", static_cast<int>( backend.size() ), backend.data(),
                  static_cast<int>( error.size() ), error.data() );
    return created.error() == RHI::Error::BackendUnavailable ? 4 : 1; // 4: skipped (no driver)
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

  // Headless runs still exercise a swapchain where the backend offers one
  // (Null always; Vulkan via VK_EXT_headless_surface), else render offscreen only.
  std::optional<RHI::SwapchainHandle> swapchain;
  if ( auto chain = device.CreateSwapchain( swapchainDesc ) )
    swapchain = *chain;
  else if ( !options->headless || chain.error() != RHI::Error::Unsupported )
    return 1;
  else
    std::printf( "no headless swapchain on this device: rendering offscreen only\n" );

  auto offscreen = CreateOffscreen( device );
  if ( !offscreen )
    return 1;

  u64 frames = 0;
  u64 rendered = 0;
  u64 lastFrame = 0;
  [[maybe_unused]] u32 resizes = 0;
  [[maybe_unused]] u32 swapchainResizes = 0;
  const u64 maxFrames = options->frames.value_or( options->headless ? 60 : u64_max );
  while ( frames < maxFrames )
  {
#if defined( XV_SANDBOX_HAS_PLATFORM )
    if ( window )
    {
      if ( resizes < options->resizeStorm )
      {
        // Playbook M2 exit check: many resizes in a row, no validation errors.
        const u32 step = resizes++ % 7;
        window->SetSize( { 320 + step * 97, 240 + ( step * 53 ) % 300 } );
      }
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
        if ( fb.width > 0 && fb.height > 0 && swapchain )
        {
          if ( device.ResizeSwapchain( *swapchain, { fb.width, fb.height } ) )
            ++swapchainResizes;
        }
      }
    }
#endif
    const RHI::SwapchainHandle target = swapchain.value_or( RHI::SwapchainHandle{} );
    auto frame = device.BeginFrame( target );
    if ( !frame )
      break;
    if ( frame->status == RHI::FrameStatus::Ready )
    {
      RecordFrame( device, *frame, *offscreen );
      (void)device.EndFrame( target );
      lastFrame = frame->frameNumber;
      ++rendered;
    }
    ++frames;
  }

  if ( swapchain )
    device.Destroy( *swapchain );
  device.WaitIdle();

  // The Null backend validates but does not execute texture copies.
  bool readbackOk = true;
  if ( rendered > 0 && device.GetBackend() != RHI::Backend::Null )
  {
    readbackOk = VerifyReadback( device, *offscreen, lastFrame );
    std::printf( "readback: %s\n", readbackOk ? "ok" : "MISMATCH" );
  }
  device.Destroy( offscreen->target );
  device.Destroy( offscreen->readback );
  device.WaitIdle();

  const RHI::DeviceStats stats = device.GetStats();
  if ( options->resizeStorm > 0 )
    std::printf( "resizes requested: %u, swapchain resizes: %u\n", resizes, swapchainResizes );
  std::printf( "frames: %llu, submissions: %llu, validation errors: %llu, warnings: %llu, live objects: %u\n",
               static_cast<unsigned long long>( frames ), static_cast<unsigned long long>( stats.submittedTicket ),
               static_cast<unsigned long long>( stats.validationErrors ),
               static_cast<unsigned long long>( stats.validationWarnings ), stats.LiveObjects() );
  const bool warningsOk = !options->strict || stats.validationWarnings == 0;
  return ( stats.validationErrors == 0 && warningsOk && stats.LiveObjects() == 0 && readbackOk ) ? 0 : 1;
}
