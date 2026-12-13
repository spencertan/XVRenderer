#include <xv/rhi/Handle.hpp>

#include <catch2/catch_test_macros.hpp>

#include <type_traits>
#include <unordered_set>

using namespace XV;
using namespace XV::RHI;

static_assert( std::is_trivially_copyable_v<BufferHandle> );
static_assert( sizeof( BufferHandle ) == 8 );
static_assert( !std::is_same_v<BufferHandle, TextureHandle>, "handles must be distinct types" );
static_assert( !std::is_convertible_v<BufferHandle, TextureHandle> );

TEST_CASE( "Default-constructed handle is invalid", "[handle]" )
{
  BufferHandle h;
  CHECK_FALSE( h.IsValid() );
  CHECK_FALSE( static_cast<bool>( h ) );
  CHECK( BufferHandle{ 0, 1 }.IsValid() );
}

TEST_CASE( "Handles compare by index and generation", "[handle]" )
{
  CHECK( BufferHandle{ 3, 1 } == BufferHandle{ 3, 1 } );
  CHECK( BufferHandle{ 3, 1 } != BufferHandle{ 3, 2 } );
  CHECK( BufferHandle{ 3, 1 } != BufferHandle{ 4, 1 } );
}

TEST_CASE( "Handle pack/unpack round-trips and hashes", "[handle]" )
{
  const TextureHandle h{ 0xABCDu, 0x1234u };
  CHECK( TextureHandle::Unpack( h.Pack() ) == h );

  std::unordered_set<TextureHandle> set{ h, TextureHandle{ 1, 1 }, h };
  CHECK( set.size() == 2 );
}
