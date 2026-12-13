#pragma once

#include <XVUtilities/Types.h>

namespace XV::RHI::Limits
{

// Portable resource-binding budget (ADR-003 / research §3.3).
//
// These values sit at or below the minimum of every Tier-1 target, including
// macOS via MoltenVK/KosmicKrisp (Metal argument buffers). Every backend
// rejects descriptors that exceed them, so content authored against one
// backend is guaranteed to fit on all of them.
inline constexpr u32 MaxBindGroups = 4;
inline constexpr u32 MaxSamplersPerStage = 16;
inline constexpr u32 MaxSampledTexturesPerStage = 128;
inline constexpr u32 MaxStorageBuffersPerStage = 31;
inline constexpr u32 MaxStorageTexturesPerStage = 8;
inline constexpr u32 MaxUniformBuffersPerStage = 12;
inline constexpr u32 MaxPushConstantSize = 128;
inline constexpr u32 MaxVertexBuffers = 8;
inline constexpr u32 MaxVertexAttributes = 16;
inline constexpr u32 MaxColorAttachments = 8;
inline constexpr u32 MaxTextureDimension2D = 8192;
inline constexpr u32 MaxTextureDimension3D = 2048;
inline constexpr u32 MaxTextureArrayLayers = 2048;
inline constexpr u32 MaxFramesInFlight = 3;

} // namespace XV::RHI::Limits
