#include "NullTestFixture.hpp"

#include <array>
#include <cstring>

using namespace XV;
using namespace XV::RHI;
using XV::Test::NullFixture;

TEST_CASE( "Factory creates a Null device and reports compiled backends", "[device]" )
{
  auto null = CreateDevice( { .backend = Backend::Null } );
  REQUIRE( null.has_value() );
  CHECK( ( *null )->GetBackend() == Backend::Null );
  CHECK( ( *null )->GetCapabilities().limits.maxBindGroups == Limits::MaxBindGroups );
  CHECK( IsBackendCompiled( Backend::Null ) );

#if XV_TEST_HAS_VULKAN
  CHECK( IsBackendCompiled( Backend::Vulkan ) );
#else
  CHECK_FALSE( IsBackendCompiled( Backend::Vulkan ) );
  auto vulkan = CreateDevice( { .backend = Backend::Vulkan } );
  REQUIRE_FALSE( vulkan.has_value() );
  CHECK( vulkan.error() == Error::BackendUnavailable );
#endif

  CHECK( CreateDevice( { .backend = Backend::Null, .framesInFlight = 0 } ).error() == Error::InvalidArgument );
  CHECK( CreateDevice( { .backend = Backend::Null, .framesInFlight = 4 } ).error() == Error::InvalidArgument );
}

TEST_CASE( "Buffers: creation, initial data and mapping", "[device][buffer]" )
{
  NullFixture f;
  const std::array<std::byte, 4> data{ std::byte{ 1 }, std::byte{ 2 }, std::byte{ 3 }, std::byte{ 4 } };
  auto buffer = f.Dev().CreateBuffer(
      { .size = 16, .usage = BufferUsage::Uniform, .memory = MemoryUsage::Upload, .debugName = "ubo" }, data );
  REQUIRE( buffer.has_value() );

  auto mapped = f.Dev().MapBuffer( *buffer );
  REQUIRE( mapped.has_value() );
  CHECK( mapped->size() == 16 );
  CHECK( std::memcmp( mapped->data(), data.data(), data.size() ) == 0 );

  f.Dev().Destroy( *buffer );
  CHECK( f.errors.empty() );
}

TEST_CASE( "Buffers: invalid descriptors are rejected", "[device][buffer]" )
{
  NullFixture f;
  CHECK( f.Dev().CreateBuffer( { .size = 0, .usage = BufferUsage::Vertex }, {} ).error() == Error::InvalidArgument );
  CHECK( f.Dev().CreateBuffer( { .size = 16, .usage = BufferUsage::None }, {} ).error() == Error::InvalidArgument );
  const std::array<std::byte, 32> tooBig{};
  CHECK( f.Dev().CreateBuffer( { .size = 16, .usage = BufferUsage::Vertex }, tooBig ).error() ==
         Error::InvalidArgument );
  CHECK( f.errors.size() == 3 );
}

TEST_CASE( "Buffers: GpuOnly memory cannot be mapped", "[device][buffer]" )
{
  NullFixture f;
  auto buffer =
      f.Dev().CreateBuffer( { .size = 64, .usage = BufferUsage::Vertex, .memory = MemoryUsage::GpuOnly }, {} );
  REQUIRE( buffer.has_value() );
  CHECK( f.Dev().MapBuffer( *buffer ).error() == Error::InvalidUsage );
  f.Dev().Destroy( *buffer );
}

TEST_CASE( "Destroy invalidates handles immediately; double destroy is reported", "[device][lifetime]" )
{
  NullFixture f;
  auto buffer =
      f.Dev().CreateBuffer( { .size = 64, .usage = BufferUsage::Uniform, .memory = MemoryUsage::Upload }, {} );
  REQUIRE( buffer.has_value() );
  f.Dev().Destroy( *buffer );
  CHECK( f.Dev().MapBuffer( *buffer ).error() == Error::InvalidHandle );

  f.errors.clear();
  f.Dev().Destroy( *buffer );
  CHECK( f.HasError( "stale" ) );
  CHECK( f.Dev().GetStats().validationErrors >= 1 );

  f.Dev().Destroy( BufferHandle{} ); // null handle: no-op, no error
  CHECK( f.errors.size() == 1 );
}

TEST_CASE( "Stats count live objects (leak gate basis)", "[device][lifetime]" )
{
  NullFixture f;
  CHECK( f.Dev().GetStats().LiveObjects() == 0 );
  const TextureHandle rt = f.MakeRenderTarget();
  const PipelineHandle pipeline = f.MakePipeline(); // + 2 shaders
  auto stats = f.Dev().GetStats();
  CHECK( stats.liveTextures == 1 );
  CHECK( stats.liveShaders == 2 );
  CHECK( stats.livePipelines == 1 );
  CHECK( stats.LiveObjects() == 4 );

  f.Dev().Destroy( rt );
  f.Dev().Destroy( pipeline );
  CHECK( f.Dev().GetStats().LiveObjects() == 2 );
}

TEST_CASE( "Unique<H> destroys on scope exit and supports move/release", "[device][lifetime]" )
{
  NullFixture f;
  {
    Unique<TextureHandle> owned( f.Dev(), f.MakeRenderTarget() );
    CHECK( owned.IsValid() );
    CHECK( f.Dev().GetStats().liveTextures == 1 );

    Unique<TextureHandle> moved = std::move( owned );
    CHECK_FALSE( owned.IsValid() ); // NOLINT(bugprone-use-after-move): testing moved-from state
    CHECK( moved.IsValid() );
  }
  CHECK( f.Dev().GetStats().liveTextures == 0 );

  auto released = MakeUnique( f.Dev(), f.MakeRenderTarget() ).Release();
  CHECK( f.Dev().GetStats().liveTextures == 1 );
  f.Dev().Destroy( released );
  CHECK( f.errors.empty() );
}

TEST_CASE( "Textures: usage must match format", "[device][texture]" )
{
  NullFixture f;
  CHECK(
      f.Dev()
          .CreateTexture( { .format = Format::RGBA8Unorm, .extent = { 4, 4, 1 }, .usage = TextureUsage::DepthStencil } )
          .error() == Error::InvalidArgument );
  CHECK(
      f.Dev()
          .CreateTexture( { .format = Format::D32Float, .extent = { 4, 4, 1 }, .usage = TextureUsage::RenderTarget } )
          .error() == Error::InvalidArgument );
  auto ok = f.Dev().CreateTexture(
      { .format = Format::RGBA8Srgb, .extent = { 256, 256, 1 }, .mipLevels = 9, .usage = TextureUsage::Sampled } );
  REQUIRE( ok.has_value() );
  CHECK( f.Dev().GetTextureDesc( *ok )->mipLevels == 9 );
  f.Dev().Destroy( *ok );
}

TEST_CASE( "Bind group layouts and bind groups are validated", "[device][binding]" )
{
  NullFixture f;
  const BindGroupLayoutEntry duplicate[] = { { .binding = 0 }, { .binding = 0 } };
  CHECK( f.Dev().CreateBindGroupLayout( { .entries = duplicate } ).error() == Error::InvalidArgument );

  const BindGroupLayoutEntry entries[] = {
    { .binding = 0, .type = BindingType::UniformBuffer, .visibility = ShaderStage::Vertex },
    { .binding = 1, .type = BindingType::SampledTexture, .visibility = ShaderStage::Fragment },
  };
  auto layout = f.Dev().CreateBindGroupLayout( { .entries = entries, .debugName = "frame" } );
  REQUIRE( layout.has_value() );

  auto ubo = f.Dev().CreateBuffer( { .size = 256, .usage = BufferUsage::Uniform, .memory = MemoryUsage::Upload }, {} );
  REQUIRE( ubo.has_value() );
  const TextureHandle texture = f.MakeRenderTarget(); // has Sampled usage

  const BindGroupEntry good[] = { { .binding = 0, .buffer = *ubo }, { .binding = 1, .texture = texture } };
  auto group = f.Dev().CreateBindGroup( { .layout = *layout, .entries = good } );
  REQUIRE( group.has_value() );

  const BindGroupEntry swapped[] = { { .binding = 0, .texture = texture } };
  CHECK( f.Dev().CreateBindGroup( { .layout = *layout, .entries = swapped } ).error() == Error::InvalidArgument );
  const BindGroupEntry unknown[] = { { .binding = 7, .buffer = *ubo } };
  CHECK( f.Dev().CreateBindGroup( { .layout = *layout, .entries = unknown } ).error() == Error::InvalidArgument );

  f.Dev().Destroy( *group );
  f.Dev().Destroy( *layout );
  f.Dev().Destroy( *ubo );
  f.Dev().Destroy( texture );
}

TEST_CASE( "Pipelines enforce the portable budget (ADR-003)", "[device][pipeline]" )
{
  NullFixture f;
  const ShaderHandle vs = f.MakeShader( ShaderStage::Vertex );
  const ShaderHandle fs = f.MakeShader( ShaderStage::Fragment );
  const ColorTargetState target[] = { { .format = Format::RGBA8Unorm } };

  auto emptyLayout = f.Dev().CreateBindGroupLayout( {} );
  REQUIRE( emptyLayout.has_value() );
  const BindGroupLayoutHandle five[] = { *emptyLayout, *emptyLayout, *emptyLayout, *emptyLayout, *emptyLayout };
  CHECK( f.Dev()
             .CreateGraphicsPipeline(
                 { .vertexShader = vs, .fragmentShader = fs, .bindGroupLayouts = five, .colorTargets = target } )
             .error() == Error::InvalidArgument );

  CHECK( f.Dev()
             .CreateGraphicsPipeline(
                 { .vertexShader = vs, .fragmentShader = fs, .pushConstantSize = 132, .colorTargets = target } )
             .error() == Error::InvalidArgument );

  const std::array<ColorTargetState, 9> nine{};
  CHECK( f.Dev().CreateGraphicsPipeline( { .vertexShader = vs, .fragmentShader = fs, .colorTargets = nine } ).error() ==
         Error::InvalidArgument );

  // Samplers summed across sets: 2 x 10 fragment samplers > 16
  const BindGroupLayoutEntry samplers[] = {
    { .binding = 0, .type = BindingType::Sampler, .visibility = ShaderStage::Fragment, .count = 10 }
  };
  auto samplerLayout = f.Dev().CreateBindGroupLayout( { .entries = samplers } );
  REQUIRE( samplerLayout.has_value() );
  const BindGroupLayoutHandle twice[] = { *samplerLayout, *samplerLayout };
  CHECK( f.Dev()
             .CreateGraphicsPipeline(
                 { .vertexShader = vs, .fragmentShader = fs, .bindGroupLayouts = twice, .colorTargets = target } )
             .error() == Error::InvalidArgument );

  f.Dev().Destroy( *emptyLayout );
  f.Dev().Destroy( *samplerLayout );
  f.Dev().Destroy( vs );
  f.Dev().Destroy( fs );
}

TEST_CASE( "Pipelines check shader stages", "[device][pipeline]" )
{
  NullFixture f;
  const ShaderHandle vs = f.MakeShader( ShaderStage::Vertex );
  const ShaderHandle fs = f.MakeShader( ShaderStage::Fragment );
  const ColorTargetState target[] = { { .format = Format::RGBA8Unorm } };

  CHECK( f.Dev().CreateGraphicsPipeline( { .fragmentShader = fs, .colorTargets = target } ).error() ==
         Error::InvalidArgument );
  CHECK(
      f.Dev().CreateGraphicsPipeline( { .vertexShader = fs, .fragmentShader = vs, .colorTargets = target } ).error() ==
      Error::InvalidArgument );
  CHECK( f.Dev().CreateComputePipeline( { .computeShader = vs } ).error() == Error::InvalidArgument );

  const ShaderHandle cs = f.MakeShader( ShaderStage::Compute );
  auto compute = f.Dev().CreateComputePipeline( { .computeShader = cs } );
  CHECK( compute.has_value() );
  CHECK( f.Dev().CreateShader( { .stage = ShaderStage::Vertex | ShaderStage::Fragment } ).error() ==
         Error::InvalidArgument );

  f.Dev().Destroy( *compute );
  f.Dev().Destroy( cs );
  f.Dev().Destroy( vs );
  f.Dev().Destroy( fs );
}
