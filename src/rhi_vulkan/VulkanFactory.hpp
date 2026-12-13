#pragma once

// Entry point of the Vulkan backend, free of Vulkan headers so the RHI
// factory (src/rhi/Device.cpp) does not depend on them.
#include <xv/rhi/Device.hpp>

#include <expected>
#include <memory>

namespace XV::RHI::Vulkan
{

[[nodiscard]] std::expected<std::unique_ptr<Device>, Error> CreateVulkanDevice( const DeviceDesc &desc );

} // namespace XV::RHI::Vulkan
