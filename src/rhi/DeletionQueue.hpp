#pragma once

#include <XVUtilities/Types.h>

#include <deque>
#include <mutex>
#include <utility>

namespace XV::RHI::Detail
{

// Deferred-destruction queue keyed by timeline value (ADR-004).
//
// Entries are pushed with the timeline value that must be reached before the
// payload may be destroyed. Retire values are pushed in non-decreasing order
// (they derive from a monotonic submit counter), so Drain can stop at the
// first entry that is not yet complete. Thread-safe.
template <typename Payload>
class DeletionQueue
{
  struct Entry
  {
    u64 retireValue = 0;
    Payload payload;
  };

  mutable std::mutex m_mutex{};
  std::deque<Entry> m_entries{};

public:
  void Push( u64 retireValue, Payload &&payload )
  {
    std::scoped_lock lock( m_mutex );
    // Keep FIFO order even if a caller passes an older value.
    if ( !m_entries.empty() && retireValue < m_entries.back().retireValue )
      retireValue = m_entries.back().retireValue;
    m_entries.push_back( Entry{ retireValue, std::move( payload ) } );
  }

  // Destroys (via `destroy(Payload&)`) every entry whose retire value is
  // <= completedValue. Returns the number of entries destroyed.
  template <typename Fn>
  u32 Drain( u64 completedValue, Fn &&destroy )
  {
    std::deque<Entry> ready;
    {
      std::scoped_lock lock( m_mutex );
      while ( !m_entries.empty() && m_entries.front().retireValue <= completedValue )
      {
        ready.push_back( std::move( m_entries.front() ) );
        m_entries.pop_front();
      }
    }
    for ( Entry &entry : ready )
      destroy( entry.payload );
    return static_cast<u32>( ready.size() );
  }

  [[nodiscard]] u32 Size() const
  {
    std::scoped_lock lock( m_mutex );
    return static_cast<u32>( m_entries.size() );
  }
};

} // namespace XV::RHI::Detail
