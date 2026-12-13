#include <xv/rhi/Error.hpp>
#include <xv/rhi/Types.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace XV;
using namespace XV::RHI;

TEST_CASE( "Bitmask operators", "[types]" )
{
  constexpr BufferUsage usage = BufferUsage::Vertex | BufferUsage::CopyDst;
  STATIC_CHECK( HasAll( usage, BufferUsage::Vertex ) );
  STATIC_CHECK( HasAny( usage, BufferUsage::Index | BufferUsage::CopyDst ) );
  STATIC_CHECK_FALSE( HasAll( usage, BufferUsage::Vertex | BufferUsage::Index ) );
  STATIC_CHECK( ( usage & ~BufferUsage::Vertex ) == BufferUsage::CopyDst );

  ResourceState state = ResourceState::DepthRead;
  state |= ResourceState::ShaderResource;
  CHECK( HasAll( state, ResourceState::DepthRead | ResourceState::ShaderResource ) );
}

TEST_CASE( "Format info", "[types]" )
{
  STATIC_CHECK( GetFormatInfo( Format::RGBA8Unorm ).bytesPerBlock == 4 );
  STATIC_CHECK( GetFormatInfo( Format::RGBA8Srgb ).isSrgb );
  STATIC_CHECK( GetFormatInfo( Format::RGB32Float ).bytesPerBlock == 12 );
  STATIC_CHECK( IsDepthFormat( Format::D32Float ) );
  STATIC_CHECK( GetFormatInfo( Format::D24UnormS8Uint ).hasStencil );
  STATIC_CHECK_FALSE( IsDepthFormat( Format::BGRA8Srgb ) );
  STATIC_CHECK( GetFormatInfo( Format::BC7RgbaSrgb ).isCompressed );
  STATIC_CHECK( GetFormatInfo( Format::BC1RgbaUnorm ).blockWidth == 4 );

  // Every enumerator has an entry.
  for ( u16 f = 1; f < static_cast<u16>( Format::Count ); ++f )
    CHECK( GetFormatInfo( static_cast<Format>( f ) ).bytesPerBlock > 0 );
}

TEST_CASE( "Error and backend names", "[types]" )
{
  STATIC_CHECK( ToString( Error::InvalidUsage ) == "InvalidUsage" );
  STATIC_CHECK( ToString( Error::DeviceLost ) == "DeviceLost" );
}
