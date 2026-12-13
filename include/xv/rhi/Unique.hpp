#pragma once

#include <xv/rhi/Device.hpp>

#include <utility>

namespace XV::RHI
{

// Optional move-only RAII owner for an RHI handle: calls Device::Destroy on
// destruction. Destruction is still deferred by the device (ADR-004).
// The device must outlive every Unique that refers to it.
template <typename H>
class Unique
{
  Device *m_device = nullptr;
  H m_handle{};

public:
  Unique() noexcept = default;
  Unique( Device &device, H handle ) noexcept : m_device( &device ), m_handle( handle ) {}

  ~Unique() { Reset(); }

  Unique( const Unique & ) = delete;
  Unique &operator=( const Unique & ) = delete;

  Unique( Unique &&other ) noexcept
    : m_device( std::exchange( other.m_device, nullptr ) ), m_handle( std::exchange( other.m_handle, H{} ) )
  {
  }

  Unique &operator=( Unique &&other ) noexcept
  {
    if ( this != &other )
    {
      Reset();
      m_device = std::exchange( other.m_device, nullptr );
      m_handle = std::exchange( other.m_handle, H{} );
    }
    return *this;
  }

  [[nodiscard]] H Get() const noexcept { return m_handle; }
  [[nodiscard]] bool IsValid() const noexcept { return m_handle.IsValid(); }
  explicit operator bool() const noexcept { return IsValid(); }

  // Gives up ownership without destroying.
  [[nodiscard]] H Release() noexcept
  {
    m_device = nullptr;
    return std::exchange( m_handle, H{} );
  }

  void Reset() noexcept
  {
    if ( m_device && m_handle.IsValid() )
      m_device->Destroy( m_handle );
    m_device = nullptr;
    m_handle = H{};
  }
};

// Convenience: wrap the result of a Create* call.
template <typename H>
[[nodiscard]] Unique<H> MakeUnique( Device &device, H handle ) noexcept
{
  return Unique<H>( device, handle );
}

} // namespace XV::RHI
