#include "rhi/Validation.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace XV;
using namespace XV::RHI;
namespace D = XV::RHI::Detail;

TEST_CASE( "MaxMipLevels", "[validation]" )
{
  CHECK( D::MaxMipLevels( { 1, 1, 1 } ) == 1 );
  CHECK( D::MaxMipLevels( { 256, 256, 1 } ) == 9 );
  CHECK( D::MaxMipLevels( { 300, 17, 1 } ) == 9 );
}

TEST_CASE( "Texture descriptor validation", "[validation]" )
{
  const DeviceLimits limits{};
  const TextureDesc good{ .format = Format::RGBA8Unorm, .extent = { 64, 64, 1 }, .usage = TextureUsage::Sampled };
  CHECK( D::ValidateTextureDesc( good, limits ).has_value() );

  auto with = [&]( auto mutate )
  {
    TextureDesc d = good;
    mutate( d );
    return D::ValidateTextureDesc( d, limits ).has_value();
  };
  CHECK_FALSE( with( []( TextureDesc &d ) { d.extent.width = 0; } ) );
  CHECK_FALSE( with( []( TextureDesc &d ) { d.format = Format::Undefined; } ) );
  CHECK_FALSE( with( []( TextureDesc &d ) { d.mipLevels = 8; } ) ); // 64x64 has 7
  CHECK_FALSE( with( []( TextureDesc &d ) { d.usage = TextureUsage::DepthStencil; } ) );
  CHECK_FALSE( with( []( TextureDesc &d ) { d.usage = TextureUsage::Present; } ) );
  CHECK_FALSE( with( []( TextureDesc &d ) { d.sampleCount = 3; } ) );
  CHECK_FALSE( with( []( TextureDesc &d ) { d.arrayLayers = 2; } ) ); // needs Texture2DArray
  CHECK_FALSE( with(
      []( TextureDesc &d )
      {
        d.dimension = TextureDimension::TextureCube;
        d.arrayLayers = 5;
      } ) );
  CHECK( with(
      []( TextureDesc &d )
      {
        d.dimension = TextureDimension::TextureCube;
        d.arrayLayers = 6;
      } ) );
  CHECK_FALSE( with(
      []( TextureDesc &d )
      {
        d.format = Format::BC1RgbaUnorm;
        d.extent = { 30, 30, 1 };
      } ) );
}

TEST_CASE( "Binding budget is enforced per stage across bind groups", "[validation]" )
{
  const DeviceLimits limits{};
  const std::vector<BindGroupLayoutEntry> tenSamplers{
    { .binding = 0, .type = BindingType::Sampler, .visibility = ShaderStage::Fragment, .count = 10 }
  };
  const std::vector<BindGroupLayoutEntry> sixVertexSamplers{
    { .binding = 0, .type = BindingType::Sampler, .visibility = ShaderStage::Vertex, .count = 6 }
  };

  // 10 fragment + 6 vertex: each stage within 16
  std::vector<std::span<const BindGroupLayoutEntry>> sets{ tenSamplers, sixVertexSamplers };
  CHECK( D::ValidateBindingBudget( sets, 0, limits ).has_value() );

  // 10 + 10 fragment samplers = 20 > 16
  sets = { tenSamplers, tenSamplers };
  const auto result = D::ValidateBindingBudget( sets, 0, limits );
  REQUIRE_FALSE( result.has_value() );
  CHECK( result.error().find( "fragment stage uses 20 samplers" ) != std::string::npos );

  // 5 bind groups > 4
  sets = { tenSamplers, {}, {}, {}, {} };
  CHECK_FALSE( D::ValidateBindingBudget( sets, 0, limits ).has_value() );

  // push constants > 128 B
  CHECK_FALSE( D::ValidateBindingBudget( {}, 132, limits ).has_value() );
}

TEST_CASE( "Resource states are restricted by usage", "[validation]" )
{
  CHECK( D::IsStateAllowed( ResourceState::RenderTarget, TextureUsage::RenderTarget ) );
  CHECK_FALSE( D::IsStateAllowed( ResourceState::RenderTarget, TextureUsage::Sampled ) );
  CHECK_FALSE( D::IsStateAllowed( ResourceState::VertexBuffer, TextureUsage::Sampled ) );
  CHECK( D::IsStateAllowed( ResourceState::VertexBuffer, BufferUsage::Vertex ) );
  CHECK_FALSE( D::IsStateAllowed( ResourceState::IndexBuffer, BufferUsage::Vertex ) );
  CHECK_FALSE( D::IsStateAllowed( ResourceState::Present, BufferUsage::CopySrc ) );
  CHECK( D::ToString( ResourceState::CopyDst | ResourceState::ShaderResource ) == "ShaderResource|CopyDst" );
}

TEST_CASE( "Write states are exclusive, read states combine", "[validation][state]" )
{
  CHECK( D::IsValidStateCombination( ResourceState::Undefined ) );
  CHECK( D::IsValidStateCombination( ResourceState::RenderTarget ) );
  CHECK(
      D::IsValidStateCombination( ResourceState::ShaderResource | ResourceState::CopySrc | ResourceState::DepthRead ) );
  CHECK_FALSE( D::IsValidStateCombination( ResourceState::RenderTarget | ResourceState::ShaderResource ) );
  CHECK_FALSE( D::IsValidStateCombination( ResourceState::CopyDst | ResourceState::CopySrc ) );
  CHECK_FALSE( D::IsValidStateCombination( ResourceState::Present | ResourceState::CopySrc ) );
  CHECK_FALSE( D::IsValidStateCombination( ResourceState::Common | ResourceState::VertexBuffer ) );
}

TEST_CASE( "Buffer/texture copy regions are measured in texel blocks", "[validation][copy]" )
{
  const BufferTextureCopyRegion rgba{ .extent = { 3, 2, 1 } };
  CHECK( D::BufferTextureCopySpan( Format::RGBA8Unorm, rgba ) == 3 * 2 * 4 );
  const BufferTextureCopyRegion padded{ .bufferRowLength = 8, .extent = { 3, 2, 1 } };
  CHECK( D::BufferTextureCopySpan( Format::RGBA8Unorm, padded ) == 8 * 2 * 4 );
  const BufferTextureCopyRegion bc{ .layerCount = 1, .extent = { 5, 5, 1 } };
  CHECK( D::BufferTextureCopySpan( Format::BC1RgbaUnorm, bc ) == 2 * 2 * 8 ); // 2x2 blocks of 8 bytes

  const BufferDesc buffer{ .size = 64 };
  const TextureDesc texture{ .format = Format::RGBA8Unorm, .extent = { 4, 4, 1 }, .mipLevels = 2 };
  CHECK( D::ValidateBufferTextureCopy( buffer, texture, { .extent = { 4, 4, 1 } } ).has_value() );
  CHECK( D::ValidateBufferTextureCopy( buffer, texture, { .mipLevel = 1, .extent = { 2, 2, 1 } } ).has_value() );
  CHECK_FALSE( D::ValidateBufferTextureCopy( buffer, texture, { .mipLevel = 1, .extent = { 4, 4, 1 } } ) );
  CHECK_FALSE( D::ValidateBufferTextureCopy( buffer, texture, { .bufferOffset = 4, .extent = { 4, 4, 1 } } ) );
  CHECK_FALSE( D::ValidateBufferTextureCopy( buffer, texture, { .bufferOffset = 2, .extent = { 1, 1, 1 } } ) );
  CHECK_FALSE( D::ValidateBufferTextureCopy( buffer, texture, { .mipLevel = 2, .extent = { 1, 1, 1 } } ) );
}
