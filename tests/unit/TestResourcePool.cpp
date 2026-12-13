#include "rhi/ResourcePool.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace XV;
using namespace XV::RHI;
using Pool = RHI::Detail::ResourcePool<BufferHandle, std::string>;

TEST_CASE( "ResourcePool insert and get", "[pool]" )
{
  Pool pool;
  const BufferHandle a = pool.Insert( "a" );
  const BufferHandle b = pool.Insert( "b" );
  REQUIRE( pool.Get( a ) != nullptr );
  CHECK( *pool.Get( a ) == "a" );
  CHECK( *pool.Get( b ) == "b" );
  CHECK( pool.LiveCount() == 2 );
}

TEST_CASE( "ResourcePool remove makes the handle stale", "[pool]" )
{
  Pool pool;
  const BufferHandle a = pool.Insert( "a" );
  auto removed = pool.Remove( a );
  REQUIRE( removed.has_value() );
  CHECK( *removed == "a" );
  CHECK( pool.Get( a ) == nullptr );
  CHECK_FALSE( pool.IsAlive( a ) );
  CHECK( pool.LiveCount() == 0 );
  CHECK_FALSE( pool.Remove( a ).has_value() ); // double remove
}

TEST_CASE( "ResourcePool reuses slots with a new generation", "[pool]" )
{
  Pool pool;
  const BufferHandle a = pool.Insert( "a" );
  (void)pool.Remove( a );
  const BufferHandle b = pool.Insert( "b" );
  CHECK( b.index == a.index );
  CHECK( b.generation != a.generation );
  CHECK( pool.Get( a ) == nullptr ); // old handle does not alias the new object
  CHECK( *pool.Get( b ) == "b" );
  CHECK( pool.Capacity() == 1 );
}

TEST_CASE( "ResourcePool rejects null and out-of-range handles", "[pool]" )
{
  Pool pool;
  (void)pool.Insert( "a" );
  CHECK( pool.Get( BufferHandle{} ) == nullptr );
  CHECK( pool.Get( BufferHandle{ 42, 1 } ) == nullptr );
  CHECK( pool.Get( BufferHandle{ 0, 99 } ) == nullptr );
}
