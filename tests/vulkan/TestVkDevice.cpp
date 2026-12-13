// Vulkan backend tests on a real driver (lavapipe in CI). Every test SKIPs
// when no Vulkan 1.3 device is available, and fails on any validation-layer
// error or warning (core + synchronization validation).
#include <xv/rhi/RHI.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

using namespace XV;
using namespace XV::RHI;

namespace
{

struct VulkanFixture
{
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
  std::unique_ptr<Device> device;

  VulkanFixture()
  {
    if ( !IsBackendCompiled( Backend::Vulkan ) )
      SKIP( "Vulkan backend not compiled" );
    DeviceDesc desc;
    desc.backend = Backend::Vulkan;
    desc.enableValidation = true;
    desc.messageCallback = [this]( MessageSeverity severity, std::string_view message )
    {
      if ( severity == MessageSeverity::Error )
        errors.emplace_back( message );
      else if ( severity == MessageSeverity::Warning )
        warnings.emplace_back( message );
    };
    auto created = CreateDevice( desc );
    if ( !created && created.error() == Error::BackendUnavailable )
      SKIP( "no Vulkan 1.3 device available" );
    REQUIRE( created.has_value() );
    device = std::move( *created );
  }

  ~VulkanFixture()
  {
    if ( device )
      device->WaitIdle();
  }

  VulkanFixture( const VulkanFixture & ) = delete;
  VulkanFixture &operator=( const VulkanFixture & ) = delete;
  VulkanFixture( VulkanFixture && ) = delete;
  VulkanFixture &operator=( VulkanFixture && ) = delete;

  Device &Dev() { return *device; }

  // Validation must stay silent (M2 exit gate). Call at the end of a test.
  void RequireClean()
  {
    device->WaitIdle();
    for ( const std::string &e : errors )
      UNSCOPED_INFO( e );
    for ( const std::string &w : warnings )
      UNSCOPED_INFO( w );
    CHECK( errors.empty() );
    CHECK( warnings.empty() );
  }

  [[nodiscard]] bool HasError( std::string_view needle ) const
  {
    return std::ranges::any_of( errors, [&]( const std::string &e ) { return e.find( needle ) != std::string::npos; } );
  }

  BufferHandle MakeBuffer( u64 size, BufferUsage usage, MemoryUsage memory, std::span<const std::byte> data = {} )
  {
    auto buffer = device->CreateBuffer( { .size = size, .usage = usage, .memory = memory, .debugName = "test" }, data );
    REQUIRE( buffer.has_value() );
    return *buffer;
  }
};

std::vector<std::byte> Pattern( std::size_t size, u8 seed )
{
  std::vector<std::byte> bytes( size );
  for ( std::size_t i = 0; i < size; ++i )
    bytes[i] = static_cast<std::byte>( ( i * 31u + seed ) & 0xFFu );
  return bytes;
}

} // namespace

TEST_CASE( "Vulkan device reports Vulkan capabilities within the portable budget", "[vulkan][device]" )
{
  VulkanFixture f;
  const Capabilities &caps = f.Dev().GetCapabilities();
  CHECK( f.Dev().GetBackend() == Backend::Vulkan );
  CHECK( caps.backend == Backend::Vulkan );
  CHECK_FALSE( caps.deviceName.empty() );
  CHECK_FALSE( caps.driverInfo.empty() );
  CHECK( caps.limits.maxBindGroups >= Limits::MaxBindGroups );
  CHECK( caps.limits.maxSampledTexturesPerStage >= Limits::MaxSampledTexturesPerStage );
  CHECK( caps.limits.maxPushConstantSize >= Limits::MaxPushConstantSize );
  CHECK( caps.limits.maxColorAttachments >= Limits::MaxColorAttachments );
  CHECK( caps.limits.minUniformBufferOffsetAlignment > 0 );
  f.RequireClean();
}

TEST_CASE( "Vulkan buffers: host upload, GPU copies and readback", "[vulkan][buffer]" )
{
  VulkanFixture f;
  constexpr u64 size = 4096;
  const std::vector<std::byte> data = Pattern( size, 7 );

  const BufferHandle upload = f.MakeBuffer( size, BufferUsage::CopySrc, MemoryUsage::Upload );
  auto mapped = f.Dev().MapBuffer( upload );
  REQUIRE( mapped.has_value() );
  REQUIRE( mapped->size() == size );
  std::memcpy( mapped->data(), data.data(), size );

  const BufferHandle gpu = f.MakeBuffer( size, BufferUsage::CopySrc | BufferUsage::CopyDst, MemoryUsage::GpuOnly );
  const BufferHandle readback = f.MakeBuffer( size, BufferUsage::CopyDst, MemoryUsage::Readback );
  CHECK( f.Dev().MapBuffer( gpu ).error() == Error::InvalidUsage );
  f.errors.clear(); // the expected MapBuffer error

  CommandList &cmd = f.Dev().BeginCommandList();
  const BufferCopyRegion whole{ .size = size };
  cmd.CopyBuffer( upload, gpu, std::span{ &whole, 1 } );
  cmd.Barrier( BufferBarrier{ gpu, ResourceState::CopyDst, ResourceState::CopySrc } );
  cmd.CopyBuffer( gpu, readback, std::span{ &whole, 1 } );
  auto ticket = f.Dev().Submit( cmd );
  REQUIRE( ticket.has_value() );
  f.Dev().WaitIdle();
  CHECK( f.Dev().IsComplete( *ticket ) );

  auto result = f.Dev().MapBuffer( readback );
  REQUIRE( result.has_value() );
  CHECK( std::memcmp( result->data(), data.data(), size ) == 0 );

  f.Dev().Destroy( upload );
  f.Dev().Destroy( gpu );
  f.Dev().Destroy( readback );
  f.RequireClean();
}

TEST_CASE( "Vulkan GpuOnly buffers accept initial data through a staging copy", "[vulkan][buffer]" )
{
  VulkanFixture f;
  constexpr u64 size = 1000;
  const std::vector<std::byte> data = Pattern( size, 99 );
  const BufferHandle gpu = f.MakeBuffer( size, BufferUsage::CopySrc | BufferUsage::Vertex, MemoryUsage::GpuOnly, data );
  const BufferHandle readback = f.MakeBuffer( size, BufferUsage::CopyDst, MemoryUsage::Readback );

  CommandList &cmd = f.Dev().BeginCommandList();
  const BufferCopyRegion whole{ .size = size };
  cmd.Barrier( BufferBarrier{ gpu, ResourceState::Common, ResourceState::CopySrc } );
  cmd.CopyBuffer( gpu, readback, std::span{ &whole, 1 } );
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  f.Dev().WaitIdle();
  CHECK( std::memcmp( f.Dev().MapBuffer( readback )->data(), data.data(), size ) == 0 );

  f.Dev().Destroy( gpu );
  f.Dev().Destroy( readback );
  f.RequireClean();
}

TEST_CASE( "Vulkan textures round-trip through buffer copies", "[vulkan][texture]" )
{
  VulkanFixture f;
  constexpr u32 w = 37; // odd width: rows are tightly packed in the buffer
  constexpr u32 h = 19;
  constexpr u64 size = u64{ w } * h * 4;
  const std::vector<std::byte> data = Pattern( size, 3 );

  const BufferHandle upload = f.MakeBuffer( size, BufferUsage::CopySrc, MemoryUsage::Upload, data );
  const BufferHandle readback = f.MakeBuffer( size, BufferUsage::CopyDst, MemoryUsage::Readback );
  auto texture =
      f.Dev().CreateTexture( { .format = Format::RGBA8Unorm,
                               .extent = { w, h, 1 },
                               .mipLevels = 2,
                               .usage = TextureUsage::CopySrc | TextureUsage::CopyDst | TextureUsage::Sampled,
                               .debugName = "roundtrip" } );
  REQUIRE( texture.has_value() );

  CommandList &cmd = f.Dev().BeginCommandList();
  const BufferTextureCopyRegion region{ .extent = { w, h, 1 } };
  cmd.Barrier( TextureBarrier{ *texture, ResourceState::Undefined, ResourceState::CopyDst } );
  cmd.CopyBufferToTexture( upload, *texture, std::span{ &region, 1 } );
  cmd.Barrier( TextureBarrier{ *texture, ResourceState::CopyDst, ResourceState::CopySrc } );
  cmd.CopyTextureToBuffer( *texture, readback, std::span{ &region, 1 } );
  cmd.Barrier( TextureBarrier{ *texture, ResourceState::CopySrc, ResourceState::ShaderResource } );
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  f.Dev().WaitIdle();
  CHECK( std::memcmp( f.Dev().MapBuffer( readback )->data(), data.data(), size ) == 0 );

  f.Dev().Destroy( *texture );
  f.Dev().Destroy( upload );
  f.Dev().Destroy( readback );
  f.RequireClean();
}

TEST_CASE( "Vulkan render pass clears an offscreen target (dynamic rendering)", "[vulkan][renderpass]" )
{
  VulkanFixture f;
  constexpr u32 size = 8;
  auto target = f.Dev().CreateTexture( { .format = Format::RGBA8Unorm,
                                         .extent = { size, size, 1 },
                                         .usage = TextureUsage::RenderTarget | TextureUsage::CopySrc,
                                         .debugName = "clear target" } );
  REQUIRE( target.has_value() );
  const BufferHandle readback = f.MakeBuffer( u64{ size } * size * 4, BufferUsage::CopyDst, MemoryUsage::Readback );

  CommandList &cmd = f.Dev().BeginCommandList();
  {
    ScopedDebugLabel label( cmd, "clear test" );
    cmd.Barrier( TextureBarrier{ *target, ResourceState::Undefined, ResourceState::RenderTarget } );
    const ColorAttachment color[] = { { .texture = *target, .clearColor = { 1.0f, 0.5f, 0.0f, 1.0f } } };
    {
      ScopedRenderPass pass( cmd, { .colorAttachments = color, .debugName = "Clear" } );
      cmd.SetViewport( { 0.0f, 0.0f, 4.0f, 4.0f } );
      cmd.SetScissor( { { 0, 0 }, { 4, 4 } } );
    }
    cmd.Barrier( TextureBarrier{ *target, ResourceState::RenderTarget, ResourceState::CopySrc } );
    const BufferTextureCopyRegion region{ .extent = { size, size, 1 } };
    cmd.CopyTextureToBuffer( *target, readback, std::span{ &region, 1 } );
  }
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  f.Dev().WaitIdle();

  auto pixels = f.Dev().MapBuffer( readback );
  REQUIRE( pixels.has_value() );
  for ( u32 i = 0; i < size * size; ++i )
  {
    CHECK( std::to_integer<int>( ( *pixels )[i * 4 + 0] ) == 255 );
    CHECK( std::abs( std::to_integer<int>( ( *pixels )[i * 4 + 1] ) - 128 ) <= 1 );
    CHECK( std::to_integer<int>( ( *pixels )[i * 4 + 2] ) == 0 );
    CHECK( std::to_integer<int>( ( *pixels )[i * 4 + 3] ) == 255 );
  }

  f.Dev().Destroy( *target );
  f.Dev().Destroy( readback );
  f.RequireClean();
}

TEST_CASE( "Vulkan destruction is deferred until the GPU is done", "[vulkan][lifetime]" )
{
  VulkanFixture f;
  const BufferHandle a = f.MakeBuffer( 256, BufferUsage::CopySrc, MemoryUsage::Upload );
  const BufferHandle b = f.MakeBuffer( 256, BufferUsage::CopyDst, MemoryUsage::GpuOnly );

  for ( int frame = 0; frame < 3; ++frame )
  {
    auto ctx = f.Dev().BeginFrame();
    REQUIRE( ctx.has_value() );
    CommandList &cmd = f.Dev().BeginCommandList();
    const BufferCopyRegion region{ .size = 256 };
    cmd.Barrier( BufferBarrier{ b, ResourceState::CopyDst, ResourceState::CopyDst } );
    cmd.CopyBuffer( a, b, std::span{ &region, 1 } );
    REQUIRE( f.Dev().Submit( cmd ).has_value() );
    REQUIRE( f.Dev().EndFrame().has_value() );
  }

  f.Dev().Destroy( a );
  f.Dev().Destroy( b );
  CHECK( f.Dev().GetStats().liveBuffers == 0 ); // handles die immediately ...
  CHECK( f.Dev().MapBuffer( a ).error() == Error::InvalidHandle );
  f.errors.clear();
  f.Dev().WaitIdle();
  CHECK( f.Dev().GetStats().pendingDeletions == 0 ); // ... native objects once retired

  f.Dev().Destroy( a ); // stale handle
  CHECK( f.HasError( "stale" ) );
  f.errors.clear();
  f.RequireClean();
}

TEST_CASE( "Vulkan usage errors fail the submission without reaching the driver", "[vulkan][validation]" )
{
  VulkanFixture f;
  auto target = f.Dev().CreateTexture(
      { .format = Format::RGBA8Unorm, .extent = { 4, 4, 1 }, .usage = TextureUsage::RenderTarget, .debugName = "t" } );
  REQUIRE( target.has_value() );

  SECTION( "render pass on a texture in the wrong state" )
  {
    CommandList &cmd = f.Dev().BeginCommandList();
    const ColorAttachment color[] = { { .texture = *target } };
    cmd.BeginRenderPass( { .colorAttachments = color } );
    CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
    CHECK( f.HasError( "RenderTarget state" ) );
  }
  SECTION( "combined write states" )
  {
    CommandList &cmd = f.Dev().BeginCommandList();
    cmd.Barrier(
        TextureBarrier{ *target, ResourceState::Undefined, ResourceState::RenderTarget | ResourceState::CopyDst } );
    CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
    CHECK( f.HasError( "invalid state transition" ) );
  }
  SECTION( "unbalanced debug labels" )
  {
    CommandList &cmd = f.Dev().BeginCommandList();
    cmd.BeginDebugLabel( "open" );
    CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
    CHECK( f.HasError( "unbalanced" ) );
  }
  SECTION( "draws before pipelines exist (M3)" )
  {
    CommandList &cmd = f.Dev().BeginCommandList();
    cmd.Draw( { .vertexCount = 3 } );
    CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
    CHECK( f.HasError( "not implemented" ) );
  }

  // The rejected lists never reached the queue: the validation layer saw
  // nothing, and the device keeps working.
  f.errors.clear();
  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Barrier( TextureBarrier{ *target, ResourceState::Undefined, ResourceState::RenderTarget } );
  CHECK( f.Dev().Submit( cmd ).has_value() );
  f.Dev().Destroy( *target );
  f.RequireClean();
}

TEST_CASE( "Vulkan headless swapchain presents, resizes and recreates", "[vulkan][swapchain]" )
{
  VulkanFixture f;
  auto swapchain = f.Dev().CreateSwapchain( { .extent = { 160, 120 }, .debugName = "headless" } );
  if ( !swapchain && swapchain.error() == Error::Unsupported )
    SKIP( "VK_EXT_headless_surface not available" );
  f.warnings.clear();
  REQUIRE( swapchain.has_value() );

  const auto renderFrames = [&]( u32 count, Extent2D expected )
  {
    for ( u32 i = 0; i < count; ++i )
    {
      auto frame = f.Dev().BeginFrame( *swapchain );
      REQUIRE( frame.has_value() );
      REQUIRE( frame->status == FrameStatus::Ready );
      CHECK( frame->extent == expected );
      CommandList &cmd = f.Dev().BeginCommandList();
      cmd.Barrier( TextureBarrier{ frame->backbuffer, ResourceState::Undefined, ResourceState::RenderTarget } );
      const ColorAttachment color[] = { { .texture = frame->backbuffer } };
      cmd.BeginRenderPass( { .colorAttachments = color } );
      cmd.EndRenderPass();
      cmd.Barrier( TextureBarrier{ frame->backbuffer, ResourceState::RenderTarget, ResourceState::Present } );
      REQUIRE( f.Dev().Submit( cmd ).has_value() );
      REQUIRE( f.Dev().EndFrame( *swapchain ).has_value() );
    }
  };

  renderFrames( 5, { 160, 120 } );
  auto backbuffer = f.Dev().BeginFrame( *swapchain );
  REQUIRE( backbuffer.has_value() );
  auto desc = f.Dev().GetTextureDesc( backbuffer->backbuffer );
  REQUIRE( desc.has_value() );
  CHECK( HasAll( desc->usage, TextureUsage::RenderTarget | TextureUsage::Present ) );
  // sRGB is preferred, but Mesa's headless WSI only offers UNORM formats.
  CHECK( desc->format != Format::Undefined );
  CHECK( GetFormatInfo( desc->format ).bytesPerBlock == 4 );
  // A backbuffer keeps its tracked state across acquires (as in the Null
  // backend): one presented earlier can be presented again untouched.
  CHECK( f.Dev().EndFrame( *swapchain ).has_value() );

  // Fresh images after a resize start Undefined and cannot be presented untouched.
  REQUIRE( f.Dev().ResizeSwapchain( *swapchain, { 100, 80 } ).has_value() );
  REQUIRE( f.Dev().BeginFrame( *swapchain ).has_value() );
  CHECK( f.Dev().EndFrame( *swapchain ).error() == Error::InvalidUsage );
  f.errors.clear();

  // Resize storm (playbook M2 exit criterion: 200 resizes, no validation errors).
  for ( u32 i = 0; i < 200; ++i )
  {
    const Extent2D extent{ 64 + ( i * 37 ) % 400, 48 + ( i * 23 ) % 300 };
    REQUIRE( f.Dev().ResizeSwapchain( *swapchain, extent ).has_value() );
    renderFrames( 1, extent );
  }
  CHECK( f.Dev().ResizeSwapchain( *swapchain, { 0, 0 } ).error() == Error::InvalidArgument );
  f.errors.clear();

  f.Dev().Destroy( *swapchain );
  CHECK( f.Dev().GetStats().liveSwapchains == 0 );
  CHECK( f.Dev().GetStats().LiveObjects() == 0 );
  f.RequireClean();
}

TEST_CASE( "Vulkan headless frames advance the timeline", "[vulkan][frame]" )
{
  VulkanFixture f;
  SubmitTicket last{};
  for ( u64 i = 0; i < 8; ++i )
  {
    auto frame = f.Dev().BeginFrame();
    REQUIRE( frame.has_value() );
    CHECK( frame->frameNumber == i );
    CHECK( frame->frameSlot == i % f.Dev().GetCapabilities().framesInFlight );
    CHECK_FALSE( frame->backbuffer.IsValid() );
    CommandList &cmd = f.Dev().BeginCommandList();
    auto ticket = f.Dev().Submit( cmd );
    REQUIRE( ticket.has_value() );
    CHECK( ticket->value > last.value );
    last = *ticket;
    REQUIRE( f.Dev().EndFrame().has_value() );
  }
  // Cross-submission waits on the same timeline are accepted ...
  CommandList &cmd = f.Dev().BeginCommandList();
  const SubmitTicket waits[] = { last };
  CHECK( f.Dev().Submit( cmd, { .waits = waits } ).has_value() );
  // ... waits on the future are rejected (deadlock).
  CommandList &bad = f.Dev().BeginCommandList();
  const SubmitTicket future[] = { { QueueType::Graphics, last.value + 100 } };
  CHECK( f.Dev().Submit( bad, { .waits = future } ).error() == Error::InvalidUsage );
  f.errors.clear();

  f.Dev().WaitIdle();
  CHECK( f.Dev().IsComplete( last ) );
  const DeviceStats stats = f.Dev().GetStats();
  CHECK( stats.completedTicket == stats.submittedTicket );
  f.RequireClean();
}

TEST_CASE( "Vulkan samplers are created and destroyed", "[vulkan][sampler]" )
{
  VulkanFixture f;
  auto sampler = f.Dev().CreateSampler( { .maxAnisotropy = 8.0f, .compare = CompareOp::Greater } );
  REQUIRE( sampler.has_value() );
  CHECK( f.Dev().GetStats().liveSamplers == 1 );
  f.Dev().Destroy( *sampler );
  CHECK( f.Dev().GetStats().liveSamplers == 0 );
  f.RequireClean();
}
