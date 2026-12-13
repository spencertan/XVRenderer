#pragma once

#include "VkCommon.hpp"

#include <xv/rhi/Types.hpp>

namespace XV::RHI::Vulkan
{

// RHI Format <-> VkFormat. Undefined maps to VK_FORMAT_UNDEFINED both ways,
// and so does any VkFormat the RHI does not expose.
[[nodiscard]] VkFormat ToVkFormat( Format format ) noexcept;
[[nodiscard]] Format FromVkFormat( VkFormat format ) noexcept;

// Image aspect(s) addressed by views and barriers of this format.
[[nodiscard]] VkImageAspectFlags AspectMask( Format format ) noexcept;

} // namespace XV::RHI::Vulkan
