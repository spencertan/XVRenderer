#pragma once

#include <XVUtilities/Types.h>

#include <compare>
#include <cstddef>
#include <functional>

namespace XV::RHI
{

// Typed generational handle (ADR-001).
//
// A handle is an index into a backend resource pool plus the generation of
// the slot at creation time. Destroying a resource bumps the slot generation,
// so every copy of the old handle becomes stale and is rejected by the
// backend. Handles are POD, trivially copyable and safe to pass between threads.
template <typename Tag>
struct Handle
{
  static constexpr u32 InvalidIndex = u32_max;

  u32 index = InvalidIndex;
  u32 generation = 0;

  [[nodiscard]] constexpr bool IsValid() const noexcept { return index != InvalidIndex; }
  constexpr explicit operator bool() const noexcept { return IsValid(); }

  [[nodiscard]] constexpr u64 Pack() const noexcept
  {
    return ( static_cast<u64>( generation ) << 32u ) | static_cast<u64>( index );
  }

  [[nodiscard]] static constexpr Handle Unpack( u64 packed ) noexcept
  {
    return Handle{ static_cast<u32>( packed & 0xFFFF'FFFFull ), static_cast<u32>( packed >> 32u ) };
  }

  constexpr auto operator<=>( const Handle & ) const noexcept = default;
};

using BufferHandle = Handle<struct BufferTag>;
using TextureHandle = Handle<struct TextureTag>;
using SamplerHandle = Handle<struct SamplerTag>;
using ShaderHandle = Handle<struct ShaderTag>;
using BindGroupLayoutHandle = Handle<struct BindGroupLayoutTag>;
using BindGroupHandle = Handle<struct BindGroupTag>;
using PipelineHandle = Handle<struct PipelineTag>;
using SwapchainHandle = Handle<struct SwapchainTag>;

} // namespace XV::RHI

template <typename Tag>
struct std::hash<XV::RHI::Handle<Tag>>
{
  [[nodiscard]] std::size_t operator()( const XV::RHI::Handle<Tag> &handle ) const noexcept
  {
    return std::hash<XV::u64>{}( handle.Pack() );
  }
};
