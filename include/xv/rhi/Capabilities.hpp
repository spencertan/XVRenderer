#pragma once

#include <xv/rhi/Limits.hpp>
#include <xv/rhi/Types.hpp>

#include <string>

namespace XV::RHI
{

// Device limits as reported by the backend. Backends refuse to create a
// device whose limits are below the portable budget in Limits.hpp, so these
// values are always >= the budget; content should still target the budget.
struct DeviceLimits
{
  u32 maxBindGroups = Limits::MaxBindGroups;
  u32 maxSamplersPerStage = Limits::MaxSamplersPerStage;
  u32 maxSampledTexturesPerStage = Limits::MaxSampledTexturesPerStage;
  u32 maxStorageBuffersPerStage = Limits::MaxStorageBuffersPerStage;
  u32 maxStorageTexturesPerStage = Limits::MaxStorageTexturesPerStage;
  u32 maxUniformBuffersPerStage = Limits::MaxUniformBuffersPerStage;
  u32 maxPushConstantSize = Limits::MaxPushConstantSize;
  u32 maxVertexBuffers = Limits::MaxVertexBuffers;
  u32 maxVertexAttributes = Limits::MaxVertexAttributes;
  u32 maxColorAttachments = Limits::MaxColorAttachments;
  u32 maxTextureDimension2D = Limits::MaxTextureDimension2D;
  u32 maxTextureDimension3D = Limits::MaxTextureDimension3D;
  u32 maxTextureArrayLayers = Limits::MaxTextureArrayLayers;
  u64 minUniformBufferOffsetAlignment = 256;
  u64 minStorageBufferOffsetAlignment = 256;
};

// Optional feature tiers (ADR-003). Never assumed: always query.
struct DeviceFeatures
{
  bool bindless = false; // Tier::Bindless (descriptor indexing)
  bool bufferDeviceAddress = false;
  bool drawIndirectCount = false;
  bool textureCompressionBC = false;
  bool textureCompressionASTC = false;
  bool memoryBudget = false;
  bool timestampQueries = false;
  bool dedicatedTransferQueue = false;
  bool portabilitySubset = false; // device is a Vulkan portability implementation (e.g. MoltenVK)
};

struct Capabilities
{
  Backend backend = Backend::Null;
  std::string deviceName{};
  std::string driverInfo{};
  u32 framesInFlight = 2;
  DeviceLimits limits{};
  DeviceFeatures features{};
};

} // namespace XV::RHI
