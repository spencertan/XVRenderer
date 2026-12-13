#pragma once

#include <xv/rhi/Handle.hpp>

#include <optional>
#include <utility>
#include <vector>

namespace XV::RHI::Detail
{

// Generational slot map shared by all backends (ADR-001).
//
//  * Insert returns {index, generation}.
//  * Remove moves the payload out (into a deletion-queue entry), bumps the slot
//    generation so every outstanding copy of the handle becomes stale, and
//    puts the slot on the free list for immediate reuse.
//  * Get returns nullptr for null, stale or out-of-range handles.
//
// Not thread-safe; backends guard pools with their own lock.
template <typename H, typename T>
class ResourcePool
{
  struct Slot
  {
    std::optional<T> value{};
    u32 generation = 1;
  };

  std::vector<Slot> m_slots{};
  std::vector<u32> m_freeList{};
  u32 m_liveCount = 0;

public:
  [[nodiscard]] H Insert( T &&value )
  {
    u32 index = 0;
    if ( !m_freeList.empty() )
    {
      index = m_freeList.back();
      m_freeList.pop_back();
    }
    else
    {
      index = static_cast<u32>( m_slots.size() );
      m_slots.emplace_back();
    }

    Slot &slot = m_slots[index];
    slot.value.emplace( std::move( value ) );
    ++m_liveCount;
    return H{ index, slot.generation };
  }

  [[nodiscard]] T *Get( H handle ) noexcept
  {
    Slot *slot = Find( handle );
    return slot ? &*slot->value : nullptr;
  }

  [[nodiscard]] const T *Get( H handle ) const noexcept
  {
    const Slot *slot = Find( handle );
    return slot ? &*slot->value : nullptr;
  }

  [[nodiscard]] bool IsAlive( H handle ) const noexcept { return Find( handle ) != nullptr; }

  [[nodiscard]] std::optional<T> Remove( H handle )
  {
    Slot *slot = Find( handle );
    if ( !slot )
      return std::nullopt;

    std::optional<T> out{ std::move( *slot->value ) };
    slot->value.reset();
    // Generation 0 is never handed out, so wrap-around skips it.
    if ( ++slot->generation == 0 )
      slot->generation = 1;
    m_freeList.push_back( handle.index );
    --m_liveCount;
    return out;
  }

  [[nodiscard]] u32 LiveCount() const noexcept { return m_liveCount; }
  [[nodiscard]] u32 Capacity() const noexcept { return static_cast<u32>( m_slots.size() ); }

  // Visits every live object: fn(H, T&).
  template <typename Fn>
  void ForEach( Fn &&fn )
  {
    for ( u32 i = 0; i < m_slots.size(); ++i )
    {
      if ( m_slots[i].value )
        fn( H{ i, m_slots[i].generation }, *m_slots[i].value );
    }
  }

private:
  [[nodiscard]] Slot *Find( H handle ) noexcept { return const_cast<Slot *>( std::as_const( *this ).Find( handle ) ); }

  [[nodiscard]] const Slot *Find( H handle ) const noexcept
  {
    if ( !handle.IsValid() || handle.index >= m_slots.size() )
      return nullptr;
    const Slot &slot = m_slots[handle.index];
    if ( slot.generation != handle.generation || !slot.value )
      return nullptr;
    return &slot;
  }
};

} // namespace XV::RHI::Detail
