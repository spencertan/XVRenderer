#pragma once

#include <XVUtilities/Types.h>

#include <string_view>

namespace XV::RHI
{

// Error codes returned through std::expected at RHI creation/submission
// boundaries. No exceptions cross the RHI (ADR-001).
enum class Error : u8
{
  InvalidArgument,    // A descriptor is malformed or exceeds the portable budget (ADR-003)
  InvalidHandle,      // Handle is null, stale (destroyed) or of the wrong device
  InvalidUsage,       // API used in a state that is not allowed (e.g. draw outside a render pass)
  OutOfMemory,        // Host or device allocation failed
  Unsupported,        // Valid request the device cannot satisfy (capability not present)
  BackendUnavailable, // Backend not compiled in, or no driver/device found
  DeviceLost,         // GPU device lost; the device must be recreated
  SurfaceLost,        // Window surface/swapchain no longer usable
  Internal,           // Backend bug or unexpected native API failure
};

[[nodiscard]] constexpr std::string_view ToString( Error error ) noexcept
{
  switch ( error )
  {
  case Error::InvalidArgument: return "InvalidArgument";
  case Error::InvalidHandle: return "InvalidHandle";
  case Error::InvalidUsage: return "InvalidUsage";
  case Error::OutOfMemory: return "OutOfMemory";
  case Error::Unsupported: return "Unsupported";
  case Error::BackendUnavailable: return "BackendUnavailable";
  case Error::DeviceLost: return "DeviceLost";
  case Error::SurfaceLost: return "SurfaceLost";
  case Error::Internal: return "Internal";
  }
  return "Unknown";
}

} // namespace XV::RHI
