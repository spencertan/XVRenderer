#include "NullTestFixture.hpp"

using namespace XV;
using namespace XV::RHI;
using XV::Test::NullFixture;

namespace
{

// Records clear + present transition for one frame.
void RecordClear( Device &device, TextureHandle backbuffer )
{
  CommandList &cmd = device.BeginCommandList();
  cmd.Barrier( TextureBarrier{ backbuffer, ResourceState::Undefined, ResourceState::RenderTarget } );
  const ColorAttachment color[] = { { .texture = backbuffer } };
  cmd.BeginRenderPass( { .colorAttachments = color } );
  cmd.EndRenderPass();
  cmd.Barrier( TextureBarrier{ backbuffer, ResourceState::RenderTarget, ResourceState::Present } );
  REQUIRE( device.Submit( cmd ).has_value() );
}

} // namespace

TEST_CASE( "Headless swapchain frames cycle backbuffers", "[frame]" )
{
  NullFixture f;
  auto swapchain = f.Dev().CreateSwapchain( { .extent = { 320, 240 }, .imageCount = 3, .debugName = "main" } );
  REQUIRE( swapchain.has_value() );
  CHECK( f.Dev().GetStats().liveTextures == 0 ); // backbuffers are swapchain-owned

  std::vector<TextureHandle> seen;
  for ( u64 i = 0; i < 6; ++i )
  {
    auto frame = f.Dev().BeginFrame( *swapchain );
    REQUIRE( frame.has_value() );
    CHECK( frame->frameNumber == i );
    CHECK( frame->frameSlot == i % 2 );
    CHECK( frame->extent == Extent2D{ 320, 240 } );
    seen.push_back( frame->backbuffer );
    RecordClear( f.Dev(), frame->backbuffer );
    REQUIRE( f.Dev().EndFrame( *swapchain ).has_value() );
  }
  CHECK( seen[0] != seen[1] );
  CHECK( seen[0] == seen[3] ); // 3 images, round robin
  CHECK( f.errors.empty() );

  f.Dev().Destroy( *swapchain );
}

TEST_CASE( "EndFrame requires the backbuffer in Present state", "[frame]" )
{
  NullFixture f;
  auto swapchain = f.Dev().CreateSwapchain( { .extent = { 64, 64 } } );
  REQUIRE( swapchain.has_value() );
  auto frame = f.Dev().BeginFrame( *swapchain );
  REQUIRE( frame.has_value() );
  CHECK( f.Dev().EndFrame( *swapchain ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "must be Present" ) );
  f.Dev().Destroy( *swapchain );
}

TEST_CASE( "Frame pairing is validated", "[frame]" )
{
  NullFixture f;
  CHECK( f.Dev().EndFrame().error() == Error::InvalidUsage );
  REQUIRE( f.Dev().BeginFrame().has_value() );
  CHECK( f.Dev().BeginFrame().error() == Error::InvalidUsage );
  REQUIRE( f.Dev().EndFrame().has_value() );
}

TEST_CASE( "Deferred deletion waits for frames in flight", "[frame][lifetime]" )
{
  NullFixture f( 2 );
  auto buffer = f.Dev().CreateBuffer( { .size = 16, .usage = BufferUsage::Vertex }, {} );
  REQUIRE( buffer.has_value() );

  // Frame 0: use the buffer, then destroy it.
  REQUIRE( f.Dev().BeginFrame().has_value() );
  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Barrier( BufferBarrier{ *buffer, ResourceState::Undefined, ResourceState::VertexBuffer } );
  auto ticket = f.Dev().Submit( cmd );
  REQUIRE( ticket.has_value() );
  f.Dev().Destroy( *buffer );
  REQUIRE( f.Dev().EndFrame().has_value() );

  CHECK( f.Dev().GetStats().liveBuffers == 0 );      // handle dead immediately
  CHECK( f.Dev().GetStats().pendingDeletions == 1 ); // payload retained
  CHECK_FALSE( f.Dev().IsComplete( *ticket ) );

  // Frame 1 uses the other slot: the GPU may still be executing frame 0.
  REQUIRE( f.Dev().BeginFrame().has_value() );
  CHECK( f.Dev().GetStats().pendingDeletions == 1 );
  REQUIRE( f.Dev().EndFrame().has_value() );

  // Frame 2 reuses slot 0: waits for frame 0, so the buffer is released.
  REQUIRE( f.Dev().BeginFrame().has_value() );
  CHECK( f.Dev().IsComplete( *ticket ) );
  CHECK( f.Dev().GetStats().pendingDeletions == 0 );
  REQUIRE( f.Dev().EndFrame().has_value() );
}

TEST_CASE( "WaitIdle completes all work and drains deletions", "[frame][lifetime]" )
{
  NullFixture f( 3 );
  const TextureHandle rt = f.MakeRenderTarget();
  XV::Test::ToRenderTarget( f.Dev(), rt );
  f.Dev().Destroy( rt );
  CHECK( f.Dev().GetStats().pendingDeletions == 1 );
  f.Dev().WaitIdle();
  const DeviceStats stats = f.Dev().GetStats();
  CHECK( stats.pendingDeletions == 0 );
  CHECK( stats.completedTicket == stats.submittedTicket );
}

TEST_CASE( "Swapchain resize replaces backbuffers", "[frame]" )
{
  NullFixture f;
  auto swapchain = f.Dev().CreateSwapchain( { .extent = { 64, 64 } } );
  REQUIRE( swapchain.has_value() );

  auto first = f.Dev().BeginFrame( *swapchain );
  REQUIRE( first.has_value() );
  CHECK( f.Dev().ResizeSwapchain( *swapchain, { 128, 32 } ).error() == Error::InvalidUsage ); // mid-frame
  RecordClear( f.Dev(), first->backbuffer );
  REQUIRE( f.Dev().EndFrame( *swapchain ).has_value() );

  REQUIRE( f.Dev().ResizeSwapchain( *swapchain, { 128, 32 } ).has_value() );
  CHECK( f.Dev().GetTextureDesc( first->backbuffer ).error() == Error::InvalidHandle ); // old image stale
  CHECK( f.Dev().ResizeSwapchain( *swapchain, { 0, 32 } ).error() == Error::InvalidArgument );

  auto second = f.Dev().BeginFrame( *swapchain );
  REQUIRE( second.has_value() );
  CHECK( second->extent == Extent2D{ 128, 32 } );
  RecordClear( f.Dev(), second->backbuffer );
  REQUIRE( f.Dev().EndFrame( *swapchain ).has_value() );

  f.Dev().Destroy( *swapchain );
  f.Dev().WaitIdle();
  CHECK( f.Dev().GetStats().LiveObjects() == 0 );
  CHECK( f.Dev().GetStats().pendingDeletions == 0 );
}

TEST_CASE( "Swapchain images cannot be destroyed directly", "[frame][lifetime]" )
{
  NullFixture f;
  auto swapchain = f.Dev().CreateSwapchain( { .extent = { 64, 64 } } );
  REQUIRE( swapchain.has_value() );
  auto frame = f.Dev().BeginFrame( *swapchain );
  REQUIRE( frame.has_value() );
  f.Dev().Destroy( frame->backbuffer );
  CHECK( f.HasError( "owned by their swapchain" ) );
  RecordClear( f.Dev(), frame->backbuffer );
  REQUIRE( f.Dev().EndFrame( *swapchain ).has_value() );
  f.Dev().Destroy( *swapchain );
}
