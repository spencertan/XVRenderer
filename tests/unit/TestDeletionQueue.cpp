#include "rhi/DeletionQueue.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace XV;
using Queue = RHI::Detail::DeletionQueue<int>;

TEST_CASE( "DeletionQueue drains only completed entries in FIFO order", "[deletion]" )
{
  Queue queue;
  queue.Push( 1, 10 );
  queue.Push( 2, 20 );
  queue.Push( 3, 30 );

  std::vector<int> destroyed;
  auto collect = [&]( int &v ) { destroyed.push_back( v ); };

  CHECK( queue.Drain( 0, collect ) == 0 );
  CHECK( queue.Drain( 2, collect ) == 2 );
  CHECK( destroyed == std::vector<int>{ 10, 20 } );
  CHECK( queue.Size() == 1 );
  CHECK( queue.Drain( 100, collect ) == 1 );
  CHECK( destroyed == std::vector<int>{ 10, 20, 30 } );
}

TEST_CASE( "DeletionQueue keeps FIFO order for out-of-order retire values", "[deletion]" )
{
  Queue queue;
  queue.Push( 5, 1 );
  queue.Push( 3, 2 ); // clamped to 5: never freed before an older entry
  std::vector<int> destroyed;
  CHECK( queue.Drain( 4, [&]( int &v ) { destroyed.push_back( v ); } ) == 0 );
  CHECK( queue.Drain( 5, [&]( int &v ) { destroyed.push_back( v ); } ) == 2 );
  CHECK( destroyed == std::vector<int>{ 1, 2 } );
}
