#include "NullTestFixture.hpp"

#include <array>
#include <cstring>

using namespace XV;
using namespace XV::RHI;
using XV::Test::CountCommands;
using XV::Test::NullFixture;
using XV::Test::ToRenderTarget;
namespace Cmd = XV::RHI::Null::Cmd;

namespace
{
RenderPassDesc ColorPass( std::span<const ColorAttachment> colors )
{
  return RenderPassDesc{ .colorAttachments = colors, .debugName = "pass" };
}
} // namespace

TEST_CASE( "A valid pass records the expected commands", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  const PipelineHandle pipeline = f.MakePipeline();
  ToRenderTarget( f.Dev(), rt );
  (void)f.Null().TakeSubmittedCommands();

  CommandList &cmd = f.Dev().BeginCommandList();
  {
    ScopedDebugLabel label( cmd, "Frame" );
    const ColorAttachment color[] = { { .texture = rt, .clearColor = { 0.1f, 0.2f, 0.3f, 1.0f } } };
    ScopedRenderPass pass( cmd, ColorPass( color ) );
    cmd.SetPipeline( pipeline );
    cmd.Draw( { .vertexCount = 3 } );
  }
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  CHECK( f.errors.empty() );

  const auto log = f.Null().TakeSubmittedCommands();
  CHECK( CountCommands<Cmd::BeginRenderPass>( log ) == 1 );
  CHECK( CountCommands<Cmd::Draw>( log ) == 1 );
  CHECK( CountCommands<Cmd::SetViewport>( log ) == 1 ); // default full-extent viewport
  CHECK( CountCommands<Cmd::BeginDebugLabel>( log ) == 1 );
  const auto &begin = std::get<Cmd::BeginRenderPass>( log[1] );
  CHECK( begin.extent == Extent2D{ 64, 64 } );
}

TEST_CASE( "Draw outside a render pass fails submission", "[cmd]" )
{
  NullFixture f;
  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Draw( { .vertexCount = 3 } );
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "only valid inside a render pass" ) );
  CHECK( f.Dev().GetStats().submittedTicket == 0 ); // failed submissions do not execute
}

TEST_CASE( "Draw without a pipeline bound in the pass fails", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  const PipelineHandle pipeline = f.MakePipeline();
  ToRenderTarget( f.Dev(), rt );

  CommandList &cmd = f.Dev().BeginCommandList();
  const ColorAttachment color[] = { { .texture = rt } };
  cmd.BeginRenderPass( ColorPass( color ) );
  cmd.SetPipeline( pipeline );
  cmd.EndRenderPass();
  cmd.BeginRenderPass( ColorPass( color ) ); // graphics state resets per pass
  cmd.Draw( { .vertexCount = 3 } );
  cmd.EndRenderPass();
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "no graphics pipeline bound" ) );
}

TEST_CASE( "Barriers inside a render pass are rejected", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  ToRenderTarget( f.Dev(), rt );
  CommandList &cmd = f.Dev().BeginCommandList();
  const ColorAttachment color[] = { { .texture = rt } };
  cmd.BeginRenderPass( ColorPass( color ) );
  cmd.Barrier( TextureBarrier{ rt, ResourceState::RenderTarget, ResourceState::ShaderResource } );
  cmd.EndRenderPass();
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "not allowed inside a render pass" ) );
}

TEST_CASE( "Render pass attachments must be in the right state", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  CommandList &cmd = f.Dev().BeginCommandList();
  const ColorAttachment color[] = { { .texture = rt } };
  cmd.BeginRenderPass( ColorPass( color ) ); // still Undefined
  cmd.EndRenderPass();
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "must be in RenderTarget state" ) );
}

TEST_CASE( "Nested and unterminated render passes are rejected", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  ToRenderTarget( f.Dev(), rt );
  const ColorAttachment color[] = { { .texture = rt } };

  CommandList &nested = f.Dev().BeginCommandList();
  nested.BeginRenderPass( ColorPass( color ) );
  nested.BeginRenderPass( ColorPass( color ) );
  nested.EndRenderPass();
  CHECK( f.Dev().Submit( nested ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "cannot be nested" ) );

  f.errors.clear();
  CommandList &open = f.Dev().BeginCommandList();
  open.BeginRenderPass( ColorPass( color ) );
  CHECK( f.Dev().Submit( open ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "unterminated render pass" ) );

  f.errors.clear();
  CommandList &extraEnd = f.Dev().BeginCommandList();
  extraEnd.EndRenderPass();
  CHECK( f.Dev().Submit( extraEnd ).error() == Error::InvalidUsage );
}

TEST_CASE( "Pipeline formats must match the render pass", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget( Format::RGBA8Unorm );
  const PipelineHandle wrongFormat = f.MakePipeline( Format::BGRA8Srgb );
  const PipelineHandle wantsDepth = f.MakePipeline( Format::RGBA8Unorm, Format::D32Float );
  ToRenderTarget( f.Dev(), rt );
  const ColorAttachment color[] = { { .texture = rt } };

  for ( PipelineHandle pipeline : { wrongFormat, wantsDepth } )
  {
    f.errors.clear();
    CommandList &cmd = f.Dev().BeginCommandList();
    cmd.BeginRenderPass( ColorPass( color ) );
    cmd.SetPipeline( pipeline );
    cmd.EndRenderPass();
    CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
    CHECK( f.HasError( "do not match the render pass" ) );
  }
}

TEST_CASE( "Depth attachments and depth pipelines work together", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  const TextureHandle depth = f.MakeDepth();
  const PipelineHandle pipeline = f.MakePipeline( Format::RGBA8Unorm, Format::D32Float );

  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Barrier( {}, std::array{ TextureBarrier{ rt, ResourceState::Undefined, ResourceState::RenderTarget },
                               TextureBarrier{ depth, ResourceState::Undefined, ResourceState::DepthWrite } } );
  const ColorAttachment color[] = { { .texture = rt } };
  cmd.BeginRenderPass( { .colorAttachments = color, .depthStencil = DepthStencilAttachment{ .texture = depth } } );
  cmd.SetPipeline( pipeline );
  cmd.Draw( { .vertexCount = 3 } );
  cmd.EndRenderPass();
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  CHECK( f.errors.empty() );
}

TEST_CASE( "Barrier 'before' must match the tracked state", "[cmd][state]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  ToRenderTarget( f.Dev(), rt );
  CHECK( f.Null().GetResourceState( rt ).value() == ResourceState::RenderTarget ); // persisted across submits

  CommandList &wrong = f.Dev().BeginCommandList();
  wrong.Barrier( TextureBarrier{ rt, ResourceState::CopyDst, ResourceState::ShaderResource } );
  CHECK( f.Dev().Submit( wrong ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "tracked state is RenderTarget" ) );

  f.errors.clear();
  CommandList &discard = f.Dev().BeginCommandList(); // Undefined = discard: always allowed
  discard.Barrier( TextureBarrier{ rt, ResourceState::Undefined, ResourceState::ShaderResource } );
  REQUIRE( f.Dev().Submit( discard ).has_value() );
  CHECK( f.Null().GetResourceState( rt ).value() == ResourceState::ShaderResource );
}

TEST_CASE( "Barriers into states the usage does not allow are rejected", "[cmd][state]" )
{
  NullFixture f;
  auto sampledOnly =
      f.Dev().CreateTexture( { .format = Format::RGBA8Unorm, .extent = { 8, 8, 1 }, .usage = TextureUsage::Sampled } );
  REQUIRE( sampledOnly.has_value() );
  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Barrier( TextureBarrier{ *sampledOnly, ResourceState::Undefined, ResourceState::RenderTarget } );
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "cannot enter state RenderTarget" ) );
}

TEST_CASE( "Push constants are limited to 128 bytes and the pipeline range", "[cmd]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  const PipelineHandle pipeline = f.MakePipeline( Format::RGBA8Unorm, Format::Undefined, {}, 64 );
  ToRenderTarget( f.Dev(), rt );
  const ColorAttachment color[] = { { .texture = rt } };

  std::array<std::byte, 64> ok{};
  std::array<std::byte, 132> tooBig{};

  CommandList &good = f.Dev().BeginCommandList();
  good.BeginRenderPass( ColorPass( color ) );
  good.SetPipeline( pipeline );
  good.PushConstants( ok );
  good.EndRenderPass();
  REQUIRE( f.Dev().Submit( good ).has_value() );

  CommandList &bad = f.Dev().BeginCommandList();
  bad.BeginRenderPass( ColorPass( color ) );
  bad.SetPipeline( pipeline );
  bad.PushConstants( tooBig );
  bad.PushConstants( ok, 4 ); // 4 + 64 > pipeline's 64
  bad.EndRenderPass();
  CHECK( f.Dev().Submit( bad ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "exceeds 128 bytes" ) );
  CHECK( f.HasError( "push constant size 64" ) );
}

TEST_CASE( "Bind groups: set budget, layout match and completeness", "[cmd][binding]" )
{
  NullFixture f;
  const BindGroupLayoutEntry entries[] = {
    { .binding = 0, .type = BindingType::DynamicUniformBuffer, .visibility = ShaderStage::Vertex }
  };
  auto layout = f.Dev().CreateBindGroupLayout( { .entries = entries } );
  auto otherLayout = f.Dev().CreateBindGroupLayout( {} );
  REQUIRE( ( layout && otherLayout ) );
  auto ubo = f.Dev().CreateBuffer( { .size = 1024, .usage = BufferUsage::Uniform, .memory = MemoryUsage::Upload }, {} );
  REQUIRE( ubo.has_value() );
  const BindGroupEntry groupEntries[] = { { .binding = 0, .buffer = *ubo, .size = 256 } };
  auto group = f.Dev().CreateBindGroup( { .layout = *layout, .entries = groupEntries } );
  auto otherGroup = f.Dev().CreateBindGroup( { .layout = *otherLayout } );
  REQUIRE( ( group && otherGroup ) );

  const TextureHandle rt = f.MakeRenderTarget();
  const BindGroupLayoutHandle layouts[] = { *layout };
  const PipelineHandle pipeline = f.MakePipeline( Format::RGBA8Unorm, Format::Undefined, layouts );
  ToRenderTarget( f.Dev(), rt );
  const ColorAttachment color[] = { { .texture = rt } };
  const u32 offset[] = { 256 };

  CommandList &good = f.Dev().BeginCommandList();
  good.BeginRenderPass( ColorPass( color ) );
  good.SetPipeline( pipeline );
  good.SetBindGroup( 0, *group, offset );
  good.Draw( { .vertexCount = 3 } );
  good.EndRenderPass();
  REQUIRE( f.Dev().Submit( good ).has_value() );
  CHECK( f.errors.empty() );

  CommandList &bad = f.Dev().BeginCommandList();
  bad.BeginRenderPass( ColorPass( color ) );
  bad.SetPipeline( pipeline );
  bad.SetBindGroup( 4, *group, offset ); // set >= 4
  bad.SetBindGroup( 0, *otherGroup );    // wrong layout
  bad.SetBindGroup( 0, *group );         // missing dynamic offset
  bad.EndRenderPass();
  bad.BeginRenderPass( ColorPass( color ) );
  bad.SetPipeline( pipeline );
  bad.Draw( { .vertexCount = 3 } ); // set 0 not bound in this pass
  bad.EndRenderPass();
  CHECK( f.Dev().Submit( bad ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "exceeds the budget of 4" ) );
  CHECK( f.HasError( "layout does not match" ) );
  CHECK( f.HasError( "needs 1 dynamic offsets, got 0" ) );
  CHECK( f.HasError( "requires a bind group at set 0" ) );
}

TEST_CASE( "Copies execute on the Null backend and are validated", "[cmd][transfer]" )
{
  NullFixture f;
  const std::array<std::byte, 8> data{ std::byte{ 9 }, std::byte{ 8 }, std::byte{ 7 }, std::byte{ 6 },
                                       std::byte{ 5 }, std::byte{ 4 }, std::byte{ 3 }, std::byte{ 2 } };
  auto staging =
      f.Dev().CreateBuffer( { .size = 8, .usage = BufferUsage::CopySrc, .memory = MemoryUsage::Upload }, data );
  auto readback =
      f.Dev().CreateBuffer( { .size = 8, .usage = BufferUsage::CopyDst, .memory = MemoryUsage::Readback }, {} );
  REQUIRE( ( staging && readback ) );

  CommandList &cmd = f.Dev().BeginCommandList();
  const BufferCopyRegion region[] = { { .size = 8 } };
  cmd.CopyBuffer( *staging, *readback, region );
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  CHECK( std::memcmp( f.Dev().MapBuffer( *readback )->data(), data.data(), 8 ) == 0 );

  CommandList &bad = f.Dev().BeginCommandList();
  const BufferCopyRegion outOfBounds[] = { { .dstOffset = 4, .size = 8 } };
  bad.CopyBuffer( *staging, *readback, outOfBounds );
  bad.CopyBuffer( *readback, *staging, region ); // usage flags swapped
  CHECK( f.Dev().Submit( bad ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "out of bounds" ) );
  CHECK( f.HasError( "lacks CopySrc usage" ) );
}

TEST_CASE( "Destroying a resource referenced by an unsubmitted list is caught", "[cmd][lifetime]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Barrier( TextureBarrier{ rt, ResourceState::Undefined, ResourceState::RenderTarget } );
  f.Dev().Destroy( rt );
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "destroyed before submission" ) );
}

TEST_CASE( "Using a command list after submission is reported", "[cmd][lifetime]" )
{
  NullFixture f;
  CommandList &cmd = f.Dev().BeginCommandList();
  REQUIRE( f.Dev().Submit( cmd ).has_value() );
  cmd.Dispatch( 1, 1, 1 );
  CHECK( f.HasError( "not recording" ) );
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
}

TEST_CASE( "Debug labels must be balanced", "[cmd]" )
{
  NullFixture f;
  CommandList &open = f.Dev().BeginCommandList();
  open.BeginDebugLabel( "dangling" );
  CHECK( f.Dev().Submit( open ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "unbalanced debug labels" ) );

  CommandList &extra = f.Dev().BeginCommandList();
  extra.EndDebugLabel();
  CHECK( f.Dev().Submit( extra ).error() == Error::InvalidUsage );
}

TEST_CASE( "Compute dispatch rules", "[cmd][compute]" )
{
  NullFixture f;
  const ShaderHandle cs = f.MakeShader( ShaderStage::Compute );
  auto pipeline = f.Dev().CreateComputePipeline( { .computeShader = cs } );
  REQUIRE( pipeline.has_value() );

  CommandList &good = f.Dev().BeginCommandList();
  good.SetPipeline( *pipeline );
  good.Dispatch( 8, 8, 1 );
  REQUIRE( f.Dev().Submit( good ).has_value() );

  CommandList &bad = f.Dev().BeginCommandList();
  bad.Dispatch( 1, 1, 1 ); // no pipeline
  bad.SetPipeline( *pipeline );
  bad.Dispatch( 0, 1, 1 ); // zero groups
  CHECK( f.Dev().Submit( bad ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "no compute pipeline bound" ) );
  CHECK( f.HasError( "group counts must be > 0" ) );
}

TEST_CASE( "Write states cannot be combined in a barrier", "[cmd][barrier]" )
{
  NullFixture f;
  const TextureHandle rt = f.MakeRenderTarget();
  CommandList &cmd = f.Dev().BeginCommandList();
  cmd.Barrier(
      TextureBarrier{ rt, ResourceState::Undefined, ResourceState::RenderTarget | ResourceState::ShaderResource } );
  CHECK( f.Dev().Submit( cmd ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "cannot be combined" ) );

  // Read-only states combine freely.
  f.errors.clear();
  CommandList &ok = f.Dev().BeginCommandList();
  ok.Barrier( TextureBarrier{ rt, ResourceState::Undefined, ResourceState::ShaderResource } );
  CHECK( f.Dev().Submit( ok ).has_value() );
}

TEST_CASE( "Texture readback copies are validated", "[cmd][copy]" )
{
  NullFixture f;
  auto texture = f.Dev().CreateTexture( { .format = RHI::Format::RGBA8Unorm,
                                          .extent = { 16, 8, 1 },
                                          .usage = TextureUsage::CopySrc | TextureUsage::RenderTarget,
                                          .debugName = "src" } );
  REQUIRE( texture.has_value() );
  auto readback = f.Dev().CreateBuffer(
      { .size = 16 * 8 * 4, .usage = BufferUsage::CopyDst, .memory = MemoryUsage::Readback, .debugName = "rb" } );
  REQUIRE( readback.has_value() );
  const BufferTextureCopyRegion whole{ .extent = { 16, 8, 1 } };

  CommandList &good = f.Dev().BeginCommandList();
  good.Barrier( TextureBarrier{ *texture, ResourceState::Undefined, ResourceState::CopySrc } );
  good.CopyTextureToBuffer( *texture, *readback, std::span{ &whole, 1 } );
  REQUIRE( f.Dev().Submit( good ).has_value() );
  const auto log = f.Null().TakeSubmittedCommands();
  CHECK( XV::Test::CountCommands<RHI::Null::Cmd::CopyTextureToBuffer>( log ) == 1 );

  CommandList &wrongState = f.Dev().BeginCommandList();
  wrongState.Barrier( TextureBarrier{ *texture, ResourceState::CopySrc, ResourceState::RenderTarget } );
  wrongState.CopyTextureToBuffer( *texture, *readback, std::span{ &whole, 1 } );
  CHECK( f.Dev().Submit( wrongState ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "must be in CopySrc state" ) );

  CommandList &tooBig = f.Dev().BeginCommandList();
  const BufferTextureCopyRegion offset{ .bufferOffset = 4, .extent = { 16, 8, 1 } };
  tooBig.CopyTextureToBuffer( *texture, *readback, std::span{ &offset, 1 } );
  CHECK( f.Dev().Submit( tooBig ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "but the buffer holds" ) );

  CommandList &mip = f.Dev().BeginCommandList();
  const BufferTextureCopyRegion badMip{ .mipLevel = 1, .extent = { 8, 4, 1 } };
  mip.CopyTextureToBuffer( *texture, *readback, std::span{ &badMip, 1 } );
  CHECK( f.Dev().Submit( mip ).error() == Error::InvalidUsage );
  CHECK( f.HasError( "mip/layer out of range" ) );

  f.Dev().Destroy( *texture );
  f.Dev().Destroy( *readback );
}
